#include "transpiler/type/type_name_resolver.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "transpiler/type/type_cpp_facts_view.hpp"
#include "transpiler/type/type_include_collector.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type/ref_type.hpp"
#include "types/type_system.hpp"
#include "types/types.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <format>
#include <cstdint>
#include <memory>
#include <set>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace trust {

bool TypeNameResolver::isRecordTemplateAnnotation(const AstNodeBase* type_node) const {
    if (!type_node || !type_node->is<IdentType>()) {
        return false;
    }
    const auto* it = type_node->as<IdentType>();
    if (!it->isTemplate() || it->resolvedTypeId == INVALID_TYPE_ID) {
        return false;
    }
    // Аннотация с типовыми аргументами, разрешённая в record-тип, — конструкция record-шаблона.
    return m_ectx.m_services.readTypes().store().isRecordType(it->resolvedTypeId);
}

std::optional<std::string> TypeNameResolver::emitTypeName(TypeId type_id) {
    // МЕХАНИЗМ №1 - ПО ТИПУ: resolveCppTypeId только отмечает тип как использованный
    // (recordUsedType → m_ectx.m_accumulators.usedTypes); инклуды из типов формируются ПОСЛЕ обхода AST.
    return resolveCppTypeId(type_id).first;
}

std::string TypeNameResolver::anyTypeName() {
    // Единый источник C++-имени материализуемого Any: реализация из builtin/any.src (declaredCppName).
    // Без реализации anyCppName даёт FAULT: провайдер-гейт обязан отработать до кодогена.
    if (const std::optional<TypeId> anyId = m_ectx.m_services.readTypes().findType(type_generic::Any)) {
        return resolveCppTypeId(*anyId).first;
    }
    return std::string(m_ectx.cppFactsView().anyCppName());
}

std::optional<std::string> TypeNameResolver::emitTypeName(QualType state) {
    return resolveCppTypeId(state).first;
}

std::optional<std::string> TypeNameResolver::emitTypeNameForNode(const AstNodeBase* type_node) {
    if (!type_node || type_node->kind() != ParserToken::Kind::TypeName) {
        return std::nullopt; // нет типа-аннотации - caller решает (напр. параметр без типа → auto)
    }
    const auto* it = type_node->as<IdentType>();
    // Факт анализа материализован семантикой (`resolveTypeRef`): полная инстанциация шаблонов,
    // размерности, алиасы с учётом shadowing и активных типовых параметров. Кодоген НЕ резолвит
    // имя типа повторно (единственный источник решения - анализ): он применяет квалификаторы
    // узла и строит C++-представление.
    QualType applied = QualType::fromTypeId(it->resolvedTypeId);
    if (applied.getTypeId() == INVALID_TYPE_ID) {
        // Аннотация не разрешена семантикой — нарушение контракта ([codegen.not-validator]).
        FAULT("unable to generate C++ type '{}': the annotation is not resolved by semantic analysis", requiredText(*type_node));
    }
    // Квалификаторы аннотации (const/reftype/policy/impl) материализованы семантикой
    // (resolveTypeRef → IdentType::resolvedState); повторно не применяются.
    if (it->resolvedState.isValid()) {
        applied = it->resolvedState;
    } else if (const AstNodeAttr* attrNode = type_node->as_attr(); attrNode != nullptr) {
        const AttrPool& pool = m_ectx.m_services.attrs();
        const auto reftypeId = pool.lookup(attr::Reftype);
        if (attrNode->has_attr(pool, attr::Const) || (reftypeId.has_value() && attrNode->has_attr(*reftypeId))) {
            FAULT("type qualifiers of '{}' were not materialized by semantic analysis", requiredText(*type_node));
        }
    }
    // Многомерное определение массива `:Bool[3,4]` невыразимо в C++; пользовательскую позицию
    // диагностирует семантика (`representation_checks`), здесь — только ICE-контракт ([codegen.not-validator]).
    if (isMultiDimArray(applied.getTypeId(), m_ectx.m_services.readTypes())) {
        FAULT("multi-dimensional arrays are not implemented yet: they are translated as tensors (LibTorch)");
    }
    // Абстрактный `:Tensor`/`:SparseTensor` без формы и dtype: в позиции аннотации (параметр/
    // возврат/поле) конкретный элемент неизвестен - это ошибка аннотации, а не отсутствие провайдера.
    {
        const TypeReadModel reg = m_ectx.m_services.readTypes();
        const TypeId canon = reg.store().desugaredTypeId(applied.getTypeId());
        if (canon == reg.getType(type::Tensor) || canon == reg.getType(type::SparseTensor)) {
            FAULT("tensor element type is unknown; annotate the initializer or use ':Elem[dims]'");
        }
    }
    // resolveCppTypeId записывает все инклуды типа (on-use) и строит C++-имя.
    return resolveCppTypeId(applied).first;
}

// Рантайм-символ по типизированному идентификатору: заголовки из компайлтайм-таблицы
// (target/runtime_symbols.hpp). Enum вместо строки - опечатка в имени символа невозможна.
// ЕДИНСТВЕННЫЙ способ записи заголовков рантайм-символа.

TypeNameResolver::CppTypeName TypeNameResolver::resolveCppTypeId(TypeId type_id) {
    return resolveCppTypeId(QualType::fromTypeId(type_id));
}

namespace {
template <typename>
inline constexpr bool kUnhandledTypeData = false;
} // namespace

std::string TypeNameResolver::wrapRefKind(std::optional<RefType> refKind, std::string base, TypeId canonical) {
    if (!refKind.has_value()) {
        return base;
    }
    // Обёртку вида (deleter/guarded-оси + низкоуровневый const pointee) строит ЕДИНЫЙ владелец.
    auto rendered = renderCppRefWrapper(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), canonical, std::move(base));
    if (!rendered) {
        FAULT("{}", rendered.error());
    }
    return std::move(*rendered);
}

std::string TypeNameResolver::refWrapperName(RefType kind, std::string_view pointeeCpp) const {
    return refTypeCppName(kind, pointeeCpp, m_ectx.cppFactsView().refCppTemplateOf(kind));
}

std::string TypeNameResolver::applyValueConst(const QualType& state, std::string name) {
    return state.isConst() ? ("const " + name) : std::move(name);
}

TypeNameResolver::CppTypeName TypeNameResolver::resolveCppTypeId(QualType state) {
    const TypeId type_id = state.getTypeId();
    // ИНВАРИАНТ: UNKNOWN-тип не должен доходить до кодогенерации — анализатор разрешает каждый
    // тип; иначе ICE контракта ([codegen.not-validator], без тихого `auto`).
    if (type_id == INVALID_TYPE_ID) {
        FAULT("UNKNOWN type (INVALID_TYPE_ID) reached code generation");
    }
    // Низкоуровневый const типового аргумента (`const T`): рендер внутреннего типа + префикс
    // `const ` (рендереры шаблонов/номиналов получают identity без const-бита).
    if (isLowConstValueType(type_id)) {
        auto inner = resolveCppTypeId(QualType::fromTypeId(withoutLowConst(type_id)));
        return std::make_pair("const " + inner.first, inner.second);
    }
    const TypeId canonical = m_ectx.m_services.readTypes().store().desugaredTypeId(type_id);
    const std::optional<RefType> refKind = typeRefOf(canonical);
    const auto& data = m_ectx.m_services.readTypes().store().getTypeData(canonical);
    if (!data) {
        // Forward/incomplete: имя даёт единый принтер (descriptor-путь; отказ — ICE).
        return resolveViaPrinter(state, type_id, canonical, refKind);
    }
    // ЕДИНЫЙ дискриминатор: альтернатива TypeData. Новый вариант не компилируется без handler'а.
    CppTypeNameResult result = std::visit(
        [&](const auto& d) -> CppTypeNameResult {
            using D = std::decay_t<decltype(d)>;
            if constexpr (std::is_same_v<D, SimpleTypeData>) {
                return renderSimple(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, FunctionTypeData>) {
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, ClosureTypeData>) {
                // Тип замыкания представим только именованным closure-классом значения generic-лямбды;
                // в позиции типа-имени семантика его отвергает, сюда он попасть не может ([codegen.not-validator]).
                FAULT("a closure type has no C++ type name and cannot be used in this position");
            } else if constexpr (std::is_same_v<D, TensorTypeData>) {
                return renderTensor(state, canonical, refKind);
            } else if constexpr (std::is_same_v<D, MemberPointerTypeData>) {
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, RefTypeData>) {
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, PackExpansionTypeData>) {
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, TupleTypeData>) {
                return renderTuple(state, canonical, refKind);
            } else if constexpr (std::is_same_v<D, EnumTypeData>) {
                // C-представление с заданным тегом: имя типа = C-тег. Единственный владелец имени —
                // CppTypeRenderer (printCppName), поэтому идём через общий печатник (не собираем имя тут).
                if (isCRepresentationEnum(canonical, m_ectx.m_services.readTypes()) && !d.cppName.empty()) {
                    return resolveViaPrinter(state, type_id, canonical, refKind);
                }
                return renderNominal(state, canonical);
            } else if constexpr (std::is_same_v<D, VariantTypeData>) {
                return renderNominal(state, canonical);
            } else if constexpr (std::is_same_v<D, NativeTemplateTypeData>) {
                return renderNativeTemplate(state, canonical, refKind);
            } else if constexpr (std::is_same_v<D, NativeClassTypeData>) {
                // Имя нативного класса — у CppTypeRenderer (declaredCppName); у узла нет под-элементов.
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, RecordTypeData>) {
                return renderRecord(state, canonical);
            } else if constexpr (std::is_same_v<D, TemplateParamTypeData>) {
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, TypeSetTypeData>) {
                return renderTypeSet(state, canonical, refKind);
            } else if constexpr (std::is_same_v<D, TemplateValueTypeData>) {
                // Узел-значение аргумента шаблона: C++-написание — сам литерал (значение, не тип).
                return std::make_pair(std::string(d.literal), std::string_view{});
            } else if constexpr (std::is_same_v<D, RequirementTypeData>) {
                // Требование к членам — не тип значения, C++-представления нет: до кодогенерации
                // обязан дойти только constraint (генератор `requires(...)`), а не значение.
                FAULT("member requirement has no C++ representation; it is allowed only as a structural pattern",
                      m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
            } else {
                static_assert(kUnhandledTypeData<D>, "resolveCppTypeId: unhandled TypeData variant - add a C++ renderer");
            }
        },
        *data);
    return result;
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::resolveViaPrinter(QualType state, TypeId type_id, TypeId canonical, std::optional<RefType> refKind) {
    auto cpp_name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(canonical);
    if (!cpp_name) {
        FAULT("{}", cpp_name.error());
    }
    const std::string_view include = m_ectx.cppFactsView().preprocIncludeOf(canonical);
    m_includes.recordUsedType(canonical);
    // Пользовательский алиас сохраняет trust-имя; встроенные алиасы маппятся на каноническое
    // C++-имя. Структурный ref-узел, функция и типовой параметр алиасом не считаются.
    const bool ref_node = m_ectx.m_services.readTypes().store().isTypeDataKind(canonical, TypeDataKind::kRefType);
    const bool function_node = m_ectx.m_services.readTypes().store().isTypeDataKind(canonical, TypeDataKind::kFunction);
    const bool template_param = m_ectx.m_services.readTypes().store().isTemplateParamType(type_id);
    if (!ref_node && !function_node && !template_param && !refKind.has_value() && m_ectx.m_services.readTypes().store().isUserDefinedType(type_id)) {
        auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
        if (!name) {
            FAULT("{}", name.error());
        }
        return std::make_pair(std::move(*name), include);
    }
    if (state.isConst()) {
        return std::make_pair(std::string("const ") + *cpp_name, include);
    }
    return std::make_pair(std::move(*cpp_name), include);
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderSimple(QualType state, TypeId type_id, TypeId canonical, std::optional<RefType> refKind) {
    const TypeReadModel& types = m_ectx.m_services.readTypes();
    // Тензор (в т.ч. абстрактный `:Tensor`/`:SparseTensor`) — отдельная категория (LibTorch), не шаблон.
    if (canonical == types.getType(type::Tensor) || canonical == types.getType(type::SparseTensor)) {
        return renderTensor(state, canonical, refKind);
    }
    // Абстрактные НАТИВНЫЕ шаблоны (`:Vector`/`:Array`/`:Range`/`:std::basic_string`) обрабатывает `renderNativeTemplate`;
    // прочие абстрактные маркеры без представления — общий отказ `printCppName` (без по-имённых веток).
    return resolveViaPrinter(state, type_id, canonical, refKind);
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderNominal(QualType state, TypeId canonical) {
    auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
    if (!name) {
        FAULT("{}", name.error());
    }
    m_includes.recordUsedType(canonical);
    return std::make_pair(std::move(*name), std::string_view{});
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderRecord(QualType state, TypeId canonical) {
    auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
    if (!name) {
        FAULT("{}", name.error());
    }
    // Заголовки типовых аргументов записываются рекурсивно: CppTypeRenderer только рендерит.
    if (const auto instance = m_ectx.m_services.readTypes().store().instanceOf(canonical); instance.has_value()) {
        for (const TypeId a : instance->templateArgs) {
            (void)resolveCppTypeId(a);
        }
    }
    m_includes.recordUsedType(canonical);
    return std::make_pair(std::move(*name), std::string_view{});
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTuple(QualType state, TypeId canonical, std::optional<RefType> refKind) {
    const auto* tt = m_ectx.m_services.readTypes().store().getTypeDataAs<TupleTypeData>(canonical);
    EXPECT(tt != nullptr && "renderTuple: canonical type must be a tuple");
    std::string result = "std::tuple<";
    bool first = true;
    for (const auto& el : tt->elements) {
        if (!first) {
            result += ", ";
        }
        first = false;
        if (!el.type.isValid()) {
            FAULT("tuple element type is not resolved");
        }
        auto en = resolveCppTypeId(el.type.getTypeId());
        if (en.first.empty()) {
            FAULT("unable to generate C++ type for a tuple element");
        }
        result += en.first;
    }
    result += ">";
    m_includes.recordRequiredInclude("#include <tuple>");
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

// Набор типов в ПОЗИЦИИ ЗНАЧЕНИЯ → `std::variant<Head1, …, HeadN>` (sum, «один из»). Головные типы
// веток — альтернативы варианта; исключения `-` — анализаторная часть и на представление не влияют.
// Структурная ветка (`~~`/`<~`) выражает границу/интерфейс, а не тип-значение; пользовательскую
// позицию отвергает семантика (`representation_checks`), здесь — ICE ([codegen.not-validator]).
TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTypeSet(QualType state, TypeId canonical, std::optional<RefType> refKind) {
    const auto* set = m_ectx.m_services.readTypes().store().getTypeDataAs<TypeSetTypeData>(canonical);
    EXPECT(set != nullptr && "renderTypeSet: canonical type must be a type set");
    std::string result = "std::variant<";
    bool first = true;
    for (const TypeSetBranchData& branch : set->branches) {
        if (branch.relation != BoundRelation::kNominal) {
            FAULT("type set '{}' has a structural branch and no C++ value representation", m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
        }
        if (!first) {
            result += ", ";
        }
        first = false;
        auto en = resolveCppTypeId(branch.root);
        if (en.first.empty()) {
            FAULT("cannot resolve the C++ type of a member of type set '{}'", m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
        }
        result += en.first;
    }
    result += ">";
    m_includes.recordRequiredInclude("#include <variant>");
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderNativeTemplate(QualType state, TypeId canonical, std::optional<RefType> refKind) {
    const std::string_view cppTpl = m_ectx.cppFactsView().nativeTemplateCppName(canonical);
    const auto& args = m_ectx.m_services.readTypes().store().nativeTemplateArgs(canonical);
    std::string result(cppTpl);
    result += "<";
    bool first = true;
    for (const TypeId a : args) {
        if (!first) {
            result += ", ";
        }
        first = false;
        std::string ac;
        if (a == INVALID_TYPE_ID) {
            FAULT("native template argument type is not resolved");
        }
        if (m_ectx.m_services.readTypes().store().isPackExpansionType(a)) {
            const TypeId pattern = m_ectx.m_services.readTypes().store().packExpansionPattern(a);
            if (!m_ectx.m_services.readTypes().store().isTemplateParamType(pattern)) {
                FAULT("type parameter pack expansion requires a type parameter");
            }
            const std::string_view pname = m_ectx.m_services.readTypes().store().templateParamName(pattern);
            bool active = false;
            for (const auto& p : m_ectx.m_activeTemplateParams) {
                if (p == pname) {
                    active = true;
                    break;
                }
            }
            if (!active) {
                FAULT("pack expansion '{}...' is not allowed in this type position", pname);
            }
            ac = std::string(pname) + "...";
        } else if (m_ectx.m_services.readTypes().store().isTemplateValueType(a)) {
            // Value-аргумент нативного шаблона (`array<Int32, 4>`): аргумент-значение, не тип —
            // C++-написание есть сам литерал.
            ac = std::string(m_ectx.m_services.readTypes().store().templateValueLiteral(a));
        } else {
            ac = resolveCppTypeId(a).first;
        }
        if (ac.empty()) {
            FAULT("unable to generate C++ type for a native template argument");
        }
        result += ac;
    }
    result += ">";
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTensor(QualType state, TypeId canonical, std::optional<RefType> refKind) {
    const TypeId canonicalTensor = m_ectx.m_services.readTypes().store().desugaredTypeId(canonical);
    const TypeId abstractTensor = m_ectx.m_services.readTypes().store().abstractTensorOf(canonicalTensor);
    EXPECT(abstractTensor != INVALID_TYPE_ID && "renderTensor: canonical type must be a tensor");
    const bool isConcreteTensor = m_ectx.m_services.readTypes().store().isTensorType(canonicalTensor);
    const bool sparse = isConcreteTensor && abstractTensor == m_ectx.m_services.readTypes().getType(type::SparseTensor);
    // A sparse tensor shares the C++ representation (`trust::Tensor<Elem>`) with the dense tensor:
    // the implementation/include facts are owned by the dense abstract `:Tensor`.
    const TypeId baseTensor = sparse ? m_ectx.m_services.readTypes().getType(type::Tensor) : abstractTensor;
    if (!m_ectx.cppFactsView().isImplemented(baseTensor)) {
        FAULT("implementation of built-in type '{}' is not defined; load the standard library (`\\\\std();`)", sparse ? "SparseTensor" : "Tensor");
    }
    if (!isConcreteTensor) {
        FAULT("tensor type requires an element type and shape (use ':Tensor[dims](:Elem)')");
    }
    const TypeId elem = m_ectx.m_services.readTypes().store().tensorElementType(canonicalTensor);
    if (elem == INVALID_TYPE_ID || elem == m_ectx.m_services.readTypes().getType(type_generic::Auto)) {
        FAULT("tensor element type is unknown; annotate the initializer or use ':Elem[dims]'");
    }
    std::string elemCpp = resolveCppTypeId(elem).first;
    if (elemCpp.empty()) {
        FAULT("cannot resolve the C++ element type of the tensor");
    }
    // Спайс-тензор делит представление с dense: include/impl-факты берутся у dense-владельца.
    const TypeId factsTensor = sparse ? baseTensor : canonicalTensor;
    m_includes.recordUsedType(factsTensor);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, "trust::Tensor<" + elemCpp + ">", canonical)),
                          m_ectx.cppFactsView().preprocIncludeOf(factsTensor));
}

QualType TypeNameResolver::toRuntimeType(QualType state) const {
    const TypeId id = state.getTypeId();
    // Кодоген не запускается при ошибках семантики, поэтому невалидный тип здесь — нарушение
    // внутреннего инварианта, а не пользовательская ошибка (нельзя молча печатать тип 0).
    EXPECT(id.isValid() && "toRuntimeType: value type must be valid");
    if (m_ectx.m_services.readTypes().store().isUserDefinedType(id)) {
        return state; // номинальная identity: registry_index — часть идентичности
    }
    // Встроенный тип/прозрачный алиас: рантайм строит id как TypeId::fromKind (index 0).
    // Слот реестра компилятора не должен протекать в ABI-identity, иначе компиляторный и
    // рантаймный теги одного типа не совпадут. Квалификаторы сохраняются.
    return state.withIdentity(TypeId::fromKind(getTypeKind(id)));
}

} // namespace trust
