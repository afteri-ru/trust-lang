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
    auto resolved = resolveCppTypeId(type_id);
    if (!resolved) {
        return std::nullopt;
    }
    return std::move(resolved->first);
}

std::string TypeNameResolver::anyTypeName() {
    // Единый источник C++-имени материализуемого Any: реализация из builtin/any.src (declaredCppName).
    // Без реализации anyCppName даёт FAULT: провайдер-гейт обязан отработать до кодогена.
    const std::optional<TypeId> anyId = m_ectx.m_services.readTypes().findType(type_generic::Any);
    if (anyId) {
        if (auto name = emitTypeName(*anyId)) {
            return *name;
        }
        // Тип Any зарегистрирован, но C++-имя не рендерится: диагностика уже выдана, и подстановка
        // второго имени смешала бы диагностику с артефактом (тихий fallback запрещён, §5/R9).
        EXPECT(false && "Any is registered but its C++ name is not renderable: codegen must not substitute another name");
    }
    return std::string(m_ectx.cppFactsView().anyCppName());
}

std::optional<std::string> TypeNameResolver::emitTypeName(QualType state) {
    auto resolved = resolveCppTypeId(state);
    if (!resolved) {
        return std::nullopt;
    }
    return std::move(resolved->first);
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
        // Аннотацию отвергла семантика (диагностика уже выдана) либо факт не материализован.
        // Тихий fallback на резолв по имени запрещён: это второй источник истины.
        m_ectx.m_services.report(type_node->range(), trust::transpiler::DiagId::Codegen,
                                 "unable to generate C++ type '{}': the annotation is not resolved by semantic analysis", requiredText(*type_node));
        return std::nullopt;
    }
    // Квалификаторы аннотации (const/reftype/policy/impl) материализованы семантикой
    // (resolveTypeRef → IdentType::resolvedState); повторно не применяются.
    if (it->resolvedState.isValid()) {
        applied = it->resolvedState;
    } else if (const AstNodeAttr* attrNode = type_node->as_attr(); attrNode != nullptr) {
        const AttrPool& pool = m_ectx.m_services.attrs();
        const auto reftypeId = pool.lookup(attr::Reftype);
        if (attrNode->has_attr(pool, attr::ReadOnly) || (reftypeId.has_value() && attrNode->has_attr(*reftypeId))) {
            m_ectx.m_services.report(type_node->range(), trust::transpiler::DiagId::Codegen,
                                     "type qualifiers of '{}' were not materialized by semantic analysis", requiredText(*type_node));
            return std::nullopt;
        }
    }
    // Многомерное определение массива `:Bool[3,4]`: тип регистрируется (семантика), но генерация
    // C++ не реализована («не реализовано» - только на кодогенерации, как у вложенных литералов).
    if (isMultiDimArray(applied.getTypeId(), m_ectx.m_services.readTypes())) {
        m_ectx.m_services.report(type_node->range(), trust::transpiler::DiagId::Codegen,
                                 "multi-dimensional arrays are not implemented yet: they are translated as tensors (LibTorch)");
        return std::nullopt;
    }
    // Абстрактный `:Tensor`/`:SparseTensor` без формы и dtype: в позиции аннотации (параметр/
    // возврат/поле) конкретный элемент неизвестен - это ошибка аннотации, а не отсутствие провайдера.
    {
        const TypeReadModel reg = m_ectx.m_services.readTypes();
        const TypeId canon = reg.store().desugaredTypeId(applied.getTypeId());
        if (canon == reg.getType(type::Tensor) || canon == reg.getType(type::SparseTensor)) {
            m_ectx.m_services.report(type_node->range(), trust::transpiler::DiagId::Codegen,
                                     "tensor element type is unknown; annotate the initializer or use ':Elem[dims]'");
            return std::nullopt;
        }
    }
    // resolveCppTypeId записывает все инклуды типа (on-use) и строит C++-имя.
    if (auto resolved = resolveCppTypeId(applied)) {
        return std::move(resolved->first);
    }
    // resolveCppTypeId при отказе ВСЕГДА выдаёт диагностику - дублировать её здесь нельзя.
    return std::nullopt;
}

// Рантайм-символ по типизированному идентификатору: заголовки из компайлтайм-таблицы
// (target/runtime_symbols.hpp). Enum вместо строки - опечатка в имени символа невозможна.
// ЕДИНСТВЕННЫЙ способ записи заголовков рантайм-символа.

std::optional<std::pair<std::string, std::string_view>> TypeNameResolver::resolveCppTypeId(TypeId type_id) {
    return resolveCppTypeId(QualType::fromTypeId(type_id));
}

namespace {
template <typename>
inline constexpr bool kUnhandledTypeData = false;
} // namespace

std::string TypeNameResolver::wrapRefKind(RefType refKind, std::string base, TypeId canonical) {
    // Низкоуровневый const pointee (bit 26 TypeKind, `@[reftype] ... ^`): квалификатор ЦЕЛИ
    // кладётся на базу ДО обёртки вида — `const T&`/`const T*`/`Shared<const T>` (как в printCppName).
    if (hasPointeeConstFlag(getTypeKind(canonical))) {
        base = "const " + base;
    }
    return refTypeCppName(refKind, base);
}

std::string TypeNameResolver::applyValueConst(const QualType& state, std::string name) {
    return state.isConst() ? ("const " + name) : std::move(name);
}

std::optional<std::pair<std::string, std::string_view>> TypeNameResolver::resolveCppTypeId(QualType state) {
    const TypeId type_id = state.getTypeId();
    // ИНВАРИАНТ: UNKNOWN-тип не должен доходить до кодогенерации - анализатор обязан разрешить
    // каждый тип. Иначе - явная диагностика + FAULT (без тихого `auto`).
    if (type_id == INVALID_TYPE_ID) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "internal: UNKNOWN type reached code generation; the analyzer must resolve every type before transpilation");
        FAULT("UNKNOWN type (INVALID_TYPE_ID) reached code generation");
    }
    const TypeId canonical = m_ectx.m_services.readTypes().store().desugaredTypeId(type_id);
    const RefType refKind = typeRefOf(canonical);
    const auto& data = m_ectx.m_services.readTypes().store().getTypeData(canonical);
    if (!data) {
        // Forward/incomplete: имя и диагностику даёт единый принтер (descriptor-путь).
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
                // Тип замыкания не имеет C++-имени: он представим только кодогенерацией именованного closure-класса
                // для значения generic-лямбды; в позиции типа-имени — явная ошибка.
                m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                         "a closure type has no C++ type name and cannot be used in this position");
                return std::nullopt;
            } else if constexpr (std::is_same_v<D, TemplateTypeData>) {
                // `Str<Elem>` — единый builtin-шаблон строк (имя — у CppTypeRenderer); `Range<Elem>` —
                // прочие TemplateTypeData (структурное понижение — здесь, номинального имени нет).
                if (m_ectx.m_services.readTypes().store().isStringType(canonical)) {
                    // Имя строки строит ЕДИНЫЙ владелец (CppTypeRenderer, ветка printCppName). Здесь —
                    // только рекурсивная запись инклудов элемента (on-use), которую pure-рендерер не делает.
                    const TypeId elem = m_ectx.m_services.readTypes().store().stringElementType(canonical);
                    if (elem != INVALID_TYPE_ID) {
                        (void)resolveCppTypeId(elem);
                    }
                    return resolveViaPrinter(state, type_id, canonical, refKind);
                }
                if (m_ectx.m_services.readTypes().store().isRangeType(canonical)) {
                    return renderRange(state, canonical, refKind);
                }
                return resolveViaPrinter(state, type_id, canonical, refKind);
            } else if constexpr (std::is_same_v<D, ArrayTypeData>) {
                return renderArray(state, canonical, refKind);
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
                // C-ABI-перечисление с заданным тегом: имя типа = C-тег. Единственный владелец имени —
                // CppTypeRenderer (printCppName), поэтому идём через общий печатник (не собираем имя тут).
                if (d.cAbi && !d.cppName.empty()) {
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
            } else if constexpr (std::is_same_v<D, RequirementTypeData>) {
                // Требование к членам — не тип значения, C++-представления нет: до кодогенерации
                // обязан дойти только constraint (генератор `requires(...)`), а не значение.
                m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                         "member requirement has no C++ representation; it is allowed only as a structural pattern",
                                         m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
                return std::nullopt;
            } else {
                static_assert(kUnhandledTypeData<D>, "resolveCppTypeId: unhandled TypeData variant - add a C++ renderer");
            }
        },
        *data);
    return result;
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::resolveViaPrinter(QualType state, TypeId type_id, TypeId canonical, RefType refKind) {
    auto cpp_name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(canonical);
    if (!cpp_name) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "{}", cpp_name.error());
        return std::nullopt;
    }
    const std::string_view include = m_ectx.cppFactsView().preprocIncludeOf(canonical);
    m_includes.recordUsedType(canonical);
    // Пользовательский алиас сохраняет trust-имя; встроенные алиасы маппятся на каноническое
    // C++-имя. Структурный ref-узел, функция и типовой параметр алиасом не считаются.
    const bool ref_node = m_ectx.m_services.readTypes().store().isTypeDataKind(canonical, TypeDataKind::kRefType);
    const bool function_node = m_ectx.m_services.readTypes().store().isTypeDataKind(canonical, TypeDataKind::kFunction);
    const bool template_param = m_ectx.m_services.readTypes().store().isTemplateParamType(type_id);
    if (!ref_node && !function_node && !template_param && refKind == RefType::kValue && m_ectx.m_services.readTypes().store().isUserDefinedType(type_id)) {
        auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
        if (!name) {
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "{}", name.error());
            return std::nullopt;
        }
        return std::make_pair(std::move(*name), include);
    }
    if (state.isConst()) {
        return std::make_pair(std::string("const ") + *cpp_name, include);
    }
    return std::make_pair(std::move(*cpp_name), include);
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderSimple(QualType state, TypeId type_id, TypeId canonical, RefType refKind) {
    const TypeReadModel& types = m_ectx.m_services.readTypes();
    if (canonical == types.getType(type_category::Tuple)) {
        m_ectx.m_services.report(
            MapperRange{}, trust::transpiler::DiagId::Codegen,
            "abstract type ':Tuple' has no C++ representation; use a structural annotation ':Tuple(name:Type, ...)' or a typed initializer");
        return std::nullopt;
    }
    if (canonical == types.getType(type_category::Range)) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "abstract type ':Range' has no C++ representation; initialize it from a range literal or declare a concrete element type");
        return std::nullopt;
    }
    if (canonical == types.getType(type::Array)) {
        m_ectx.m_services.report(
            MapperRange{}, trust::transpiler::DiagId::Codegen,
            "abstract type ':Array' has no C++ representation; annotate the element type and dimension (e.g. ':Int32[4]') or use an initializer");
        return std::nullopt;
    }
    if (canonical == types.getType(type::Vector)) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "abstract type ':Vector' has no C++ representation; annotate the element type (e.g. ':Vector<Int32>') or use an initializer");
        return std::nullopt;
    }
    if (canonical == types.getType(type::Tensor) || canonical == types.getType(type::SparseTensor)) {
        return renderTensor(state, canonical, refKind);
    }
    return resolveViaPrinter(state, type_id, canonical, refKind);
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderNominal(QualType state, TypeId canonical) {
    auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
    if (!name) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "{}", name.error());
        return std::nullopt;
    }
    m_includes.recordUsedType(canonical);
    return std::make_pair(std::move(*name), std::string_view{});
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderRecord(QualType state, TypeId canonical) {
    auto name = CppTypeRenderer(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()).render(state);
    if (!name) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "{}", name.error());
        return std::nullopt;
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

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTuple(QualType state, TypeId canonical, RefType refKind) {
    const auto* tt = m_ectx.m_services.readTypes().store().getTypeDataAs<TupleTypeData>(canonical);
    EXPECT(tt != nullptr && "renderTuple: canonical type must be a tuple");
    std::string result = "trust::Tuple<";
    bool first = true;
    for (const auto& el : tt->elements) {
        if (!first) {
            result += ", ";
        }
        first = false;
        if (!el.type.isValid()) {
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "tuple element type is not resolved");
            return std::nullopt;
        }
        auto en = resolveCppTypeId(el.type.getTypeId());
        if (!en) {
            return std::nullopt;
        }
        if (en->first.empty()) {
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "unable to generate C++ type for a tuple element");
            return std::nullopt;
        }
        result += en->first;
    }
    result += ">";
    m_includes.recordRequiredInclude("@trust/tuple.hpp");
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

// Набор типов в ПОЗИЦИИ ЗНАЧЕНИЯ → `std::variant<Head1, …, HeadN>` (sum, «один из»). Головные типы
// веток — альтернативы варианта; исключения `-` — анализаторная часть и на представление не влияют.
// Структурная ветка (`~~`/`<~`) выражает границу/интерфейс, а не тип-значение → диагностика.
TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTypeSet(QualType state, TypeId canonical, RefType refKind) {
    const auto* set = m_ectx.m_services.readTypes().store().getTypeDataAs<TypeSetTypeData>(canonical);
    EXPECT(set != nullptr && "renderTypeSet: canonical type must be a type set");
    std::string result = "std::variant<";
    bool first = true;
    for (const TypeSetBranchData& branch : set->branches) {
        if (branch.relation != BoundRelation::kNominal) {
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "type set '{}' has a structural branch and no C++ value representation",
                                     m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
            return std::nullopt;
        }
        if (!first) {
            result += ", ";
        }
        first = false;
        auto en = resolveCppTypeId(branch.root);
        if (!en || en->first.empty()) {
            // Головной тип не представим (абстрактный групповой и т.п.): resolveCppTypeId уже выдал
            // причину, здесь — единая диагностика о неразрешимом члене набора-значения.
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "cannot resolve the C++ type of a member of type set '{}'",
                                     m_ectx.m_services.readTypes().printer().typeNameOf(canonical));
            return std::nullopt;
        }
        result += en->first;
    }
    result += ">";
    m_includes.recordRequiredInclude("#include <variant>");
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderRange(QualType state, TypeId canonical, RefType refKind) {
    const TypeId elem = m_ectx.m_services.readTypes().store().rangeElementType(canonical);
    std::string elemCpp;
    if (elem != INVALID_TYPE_ID) {
        if (auto en = resolveCppTypeId(elem)) {
            elemCpp = std::move(en->first);
        }
    }
    if (elemCpp.empty()) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "cannot resolve the C++ element type of the range");
        return std::nullopt;
    }
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, "trust::Range<" + elemCpp + ">", canonical)),
                          m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderNativeTemplate(QualType state, TypeId canonical, RefType refKind) {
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
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "native template argument type is not resolved");
            return std::nullopt;
        }
        if (m_ectx.m_services.readTypes().store().isPackExpansionType(a)) {
            const TypeId pattern = m_ectx.m_services.readTypes().store().packExpansionPattern(a);
            if (!m_ectx.m_services.readTypes().store().isTemplateParamType(pattern)) {
                m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "type parameter pack expansion requires a type parameter");
                return std::nullopt;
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
                m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "pack expansion '{}...' is not allowed in this type position",
                                         pname);
                return std::nullopt;
            }
            ac = std::string(pname) + "...";
        } else if (auto en = resolveCppTypeId(a)) {
            ac = std::move(en->first);
        }
        if (ac.empty()) {
            m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "unable to generate C++ type for a native template argument");
            return std::nullopt;
        }
        result += ac;
    }
    result += ">";
    m_includes.recordUsedType(canonical);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, std::move(result), canonical)), m_ectx.cppFactsView().preprocIncludeOf(canonical));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderTensor(QualType state, TypeId canonical, RefType refKind) {
    const TypeId canonicalTensor = m_ectx.m_services.readTypes().store().desugaredTypeId(canonical);
    const TypeId abstractTensor = m_ectx.m_services.readTypes().store().abstractTensorOf(canonicalTensor);
    EXPECT(abstractTensor != INVALID_TYPE_ID && "renderTensor: canonical type must be a tensor");
    const bool isConcreteTensor = m_ectx.m_services.readTypes().store().isTensorType(canonicalTensor);
    const bool sparse = isConcreteTensor && abstractTensor == m_ectx.m_services.readTypes().getType(type::SparseTensor);
    // A sparse tensor shares the C++ representation (`trust::Tensor<Elem>`) with the dense tensor:
    // the implementation/include facts are owned by the dense abstract `:Tensor`.
    const TypeId baseTensor = sparse ? m_ectx.m_services.readTypes().getType(type::Tensor) : abstractTensor;
    if (!m_ectx.cppFactsView().isImplemented(baseTensor)) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "implementation of built-in type '{}' is not defined; load the standard library (`\\std();`)",
                                 sparse ? "SparseTensor" : "Tensor");
        return std::nullopt;
    }
    if (!isConcreteTensor) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "tensor type requires an element type and shape (use ':Tensor[dims](:Elem)')");
        return std::nullopt;
    }
    const TypeId elem = m_ectx.m_services.readTypes().store().tensorElementType(canonicalTensor);
    if (elem == INVALID_TYPE_ID || elem == m_ectx.m_services.readTypes().getType(type_generic::Auto)) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "tensor element type is unknown; annotate the initializer or use ':Elem[dims]'");
        return std::nullopt;
    }
    std::string elemCpp;
    if (auto en = resolveCppTypeId(elem)) {
        elemCpp = std::move(en->first);
    }
    if (elemCpp.empty()) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "cannot resolve the C++ element type of the tensor");
        return std::nullopt;
    }
    // Спайс-тензор делит представление с dense: include/impl-факты берутся у dense-владельца.
    const TypeId factsTensor = sparse ? baseTensor : canonicalTensor;
    m_includes.recordUsedType(factsTensor);
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, "trust::Tensor<" + elemCpp + ">", canonical)),
                          m_ectx.cppFactsView().preprocIncludeOf(factsTensor));
}

TypeNameResolver::CppTypeNameResult TypeNameResolver::renderArray(QualType state, TypeId canonical, RefType refKind) {
    const TypeId elem = m_ectx.m_services.readTypes().store().arrayElementType(canonical);
    std::string elemCpp;
    if (elem != INVALID_TYPE_ID) {
        if (auto en = resolveCppTypeId(elem)) {
            elemCpp = std::move(en->first);
        }
    }
    if (elemCpp.empty()) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen, "cannot resolve the C++ element type of the array");
        return std::nullopt;
    }
    // C++-представление ОДНОЗНАЧНО следует виду контейнера из типа (R1/R37):
    //   Vector<Elem> → std::vector<Elem>   (динамический)
    //   Array<Elem,[N]> → std::array<Elem, N> (фиксированный; N обязателен)
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    if (store.isVectorType(canonical)) {
        m_includes.recordUsedType(canonical);
        m_includes.recordRequiredInclude("#include <vector>");
        return std::make_pair(applyValueConst(state, wrapRefKind(refKind, "std::vector<" + elemCpp + ">", canonical)), std::string_view{});
    }
    const auto& dims = store.arrayDimensions(canonical);
    if (dims.empty()) {
        m_ectx.m_services.report(MapperRange{}, trust::transpiler::DiagId::Codegen,
                                 "fixed Array requires a dimension ('Array<Elem, [N]>'); use Vector for a dynamic container");
        return std::nullopt;
    }
    m_includes.recordUsedType(canonical);
    m_includes.recordRequiredInclude("#include <array>");
    return std::make_pair(applyValueConst(state, wrapRefKind(refKind, "std::array<" + elemCpp + ", " + std::to_string(dims.front()) + ">", canonical)),
                          std::string_view{});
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
