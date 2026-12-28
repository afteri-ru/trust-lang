#include "transpiler/emit/decl_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_state.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/ident_name.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_data.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/reference_contract.hpp"
#include "types/type_system.hpp"
#include "types/types.hpp"
#include "types/call/function_type_match.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <string_view>

namespace trust {

namespace {

/// Абстрактный C++-декларатор указателя/ссылки на функцию (`Ret(*)(Args)`/`Ret(&)(Args)`) требует
/// имени ВНУТРИ декларатора (`Ret(*name)(Args)`), а не после типа. Возвращает итоговый текст и
/// смещение имени (для source-map).
struct DeclaratorPlacement {
    std::string text;
    uint32_t nameOffset{0};
};

[[nodiscard]] DeclaratorPlacement placeDeclaratorName(std::string_view type, std::string_view name, bool functionDeclarator) {
    // Нет структурного признака «указатель/ссылка на функцию на верхнем уровне» — имя идёт после
    // типа. Сканирование строки выполняется только для подтверждённого декларатора функции, чтобы
    // вложенный `(*` внутри шаблонного аргумента (`Array<Ret(*)(Args)>`) не был принят за свой.
    if (!functionDeclarator) {
        return DeclaratorPlacement{std::string(type) + " " + std::string(name), static_cast<uint32_t>(type.size() + 1)};
    }
    const size_t open = type.find('(');
    if (open != std::string_view::npos && open + 1 < type.size() && (type[open + 1] == '*' || type[open + 1] == '&')) {
        size_t opEnd = open + 1;
        if (type[opEnd] == '&' && opEnd + 1 < type.size() && type[opEnd + 1] == '&') {
            opEnd += 2;
        } else {
            opEnd += 1;
        }
        if (opEnd < type.size() && type[opEnd] == ')') {
            std::string text(type);
            text.insert(opEnd, name);
            return DeclaratorPlacement{std::move(text), static_cast<uint32_t>(opEnd)};
        }
    }
    return DeclaratorPlacement{std::string(type) + " " + std::string(name), static_cast<uint32_t>(type.size() + 1)};
}

/// Тип deleter'а объявления: у `unique` он входит в identity типа (`RefTypeData`), иначе (shared) —
/// факт объявления (`VarDecl::deleterType`). Резолва имени по тексту нет ([backend.no-reanalysis]).
[[nodiscard]] TypeId declarationDeleterType(const CodegenServices& services, const VarDecl& var) {
    const TypeId deleter = refDeleterOf(services.readTypes().store(), var.inferredType.getTypeId());
    if (deleter != INVALID_TYPE_ID) {
        return deleter;
    }
    return var.deleterType();
}

} // namespace

bool DeclEmitter::declaredRefCppType(const VarDecl& var_node, QualType declared, std::string& cpp_type) {
    if (!declared.isValid()) {
        FAULT("reference type of '{}' is not materialized by semantic analysis", var_node.text());
        return false;
    }
    // QualType (не identity-TypeId): top-level const ссылки (`const std::shared_ptr<T>`) — qualifier-факт,
    // который обязан доехать до C++-имени.
    auto nm = m_driver.m_names.emitTypeName(declared);
    if (!nm || nm->empty()) {
        FAULT("unable to generate C++ type for reference variable '{}'", var_node.text());
        return false;
    }
    cpp_type = std::move(*nm);
    return true;
}

bool DeclEmitter::resolveRefPointee(const VarDecl& var_node, QualType refType, std::optional<TypeId>& ref_base_id, std::string& ref_pointee_cpp) {
    const QualType pointee = m_ectx.m_services.readTypes().store().getPointeeType(refType);
    if (!pointee.isValid()) {
        FAULT("reference variable '{}' has no pointee type", var_node.text());
        return false;
    }
    ref_base_id = pointee.getTypeId();
    // Pointee C++-имя (для std::make_unique<PoT> у эксклюзивного владения).
    auto pn = m_driver.m_names.emitTypeName(*ref_base_id);
    if (!pn || pn->empty()) {
        FAULT("unable to generate C++ pointee type for reference variable '{}'", var_node.text());
        return false;
    }
    ref_pointee_cpp = std::move(*pn);
    return true;
}

void DeclEmitter::generateVarDeclToFile(const VarDecl& var_node, MapperFile output_idx) {
    // Флаг линковки нативной библиотеки из @[link("имя")@].
    m_driver.m_includes.collectLinkLib(var_node);
    // Зависимый C++-заголовок из @[include(\"header\")@] на нативной переменной/типе.
    m_driver.m_includes.collectInclude(var_node);
    // Нативный импорт переменной: trust-имя — алиас внешнего C/C++-символа; собственный
    // C++-код не эмитится (forward-декларация обязана прийти из @[include@]). Регистрируем
    // C++-имя для ссылок и выходим.
    if (var_node.isNativeImport()) {
        const std::string_view nativeName = m_ectx.m_services.declCppFacts().cppNameOf(var_node.declId());
        EXPECT(!nativeName.empty() && "native import requires a C/C++ name");
        // Нативный импорт не эмитит C++-декларацию; применимость стандартных атрибутов к такому
        // носителю отвергает семантика (единая матрица), поэтому кодоген не повторяет диагностику.
        return;
    }

    // C++-имя объявления: trust-имя в своей namespace-области (имя модуля в C++-символ не входит;
    // срез '%' у нативных имён).
    std::string var_name = utils::cppDeclName(var_node.text());
    if (var_node.isFilePrivate()) {
        // Внутренний символ модульного уровня: модуль-уникальный суффикс (см. decl_func_emit).
        var_name += m_ectx.internalNameSuffix(m_ectx.m_output.currentModule);
    } else if (var_node.visibility == AstNodeBase::Visibility::Protected) {
        var_name += m_ectx.internalProtectedNameSuffix(m_ectx.m_output.currentModule);
    }
    if (var_name.empty()) {
        return;
    }

    // Семантический тип переменной материализован анализатором (VarDecl::inferredType);
    // кодоген не переприменяет квалификаторы аннотации/узла.
    const QualType declared = var_node.inferredType;
    const std::optional<RefType> var_rt = declared.isValid() ? typeRefOf(declared.getTypeId()) : std::nullopt;
    const RefAxis var_axis = var_rt.has_value() ? refAxisOf(*var_rt) : RefAxis::Value;
    const bool ref_wrapper = var_axis == RefAxis::Shared;
    const bool ref_unique = var_axis == RefAxis::Unique;
    const AttrPool& attrs = m_ectx.m_services.attrs();

    // Deleter внешнего ресурса: C++-имя D для `trust::shared_adopt`/`trust::unique_adopt`. Тип D материализован
    // семантикой; кодоген имя НЕ резолвит.
    std::string deleter_cpp;
    const TypeId deleterType = declarationDeleterType(m_ectx.m_services, var_node);
    const AstNodeAttr* annotation = var_node.m_type ? var_node.m_type->as_attr() : nullptr;
    const bool hasDeleterAttr = var_node.has_attr(attrs, attr::Deleter) || (annotation != nullptr && annotation->has_attr(attrs, attr::Deleter));
    EXPECT((!hasDeleterAttr || deleterType.isValid()) && "deleter attribute must be materialized by semantic analysis ([backend.no-reanalysis])");
    if (deleterType.isValid()) {
        const auto nm = m_driver.m_names.emitTypeName(deleterType);
        EXPECT(nm.has_value() && !nm->empty() && "deleter type must have a C++ name (semantic validated the policy type)");
        deleter_cpp = *nm;
    }

    // Determine type: типизированное имя → тип аннотации; нетипизированное → выведенный
    // анализатором конкретный тип (inferred join по истории присвоений), иначе носитель Any.
    std::string cpp_type;
    // Базовый (pointee) TypeId и его C++-имя для ссылочных переменных (shared/weak/unique):
    // нужны для std::make_unique<PoT> у эксклюзивного владения и для уникальной эмиссии инициализатора.
    std::optional<TypeId> ref_base_id;
    std::string ref_pointee_cpp;
    const bool typed =
        var_node.m_type && (var_node.m_type->kind() == ParserToken::Kind::TypeName || var_node.m_type->kind() == ParserToken::Kind::RefMakeExpr ||
                            var_node.m_type->kind() == ParserToken::Kind::RefTakeExpr || var_node.m_type->kind() == ParserToken::Kind::TypeSet);
    if (typed) {
        if (ref_wrapper || ref_unique) {
            if (!declaredRefCppType(var_node, declared, cpp_type)) {
                return;
            }
            if (!resolveRefPointee(var_node, declared, ref_base_id, ref_pointee_cpp)) {
                return;
            }
        } else if (var_rt.has_value() && isViewRefKind(*var_rt)) {
            if (!declaredRefCppType(var_node, declared, cpp_type)) {
                return;
            }
        } else {
            // Для явной аннотации конкретный тип может быть вычислен семантикой: dtype тензора
            // (`:Tensor[dims]`) или сужение абстрактного `:Tuple`/`:Range`/`:Array` по
            // инициализатору. Если он есть - эмитим его; иначе - обычное имя аннотации.
            if (var_node.inferredType.getTypeId() != INVALID_TYPE_ID) {
                if (auto n = m_driver.m_names.emitTypeName(var_node.inferredType)) {
                    cpp_type = std::move(*n);
                }
            } else {
                const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(var_node.m_type.get());
                if (!resolved) {
                    return; // имени нет (диагностику выдал TypeResolver / аннотация невыразима)
                }
                cpp_type = *resolved;
            }
            if (cpp_type.empty()) {
                return; // выведенный тип не отрендерился (диагностика выдана TypeNameResolver)
            }
        }
    } else {
        // Нетипизированная переменная: выведенный семантикой конкретный тип, либо ЯВНО помеченный
        // носитель Any (семантика маркирует Any для тип-less инициализаторов - тип-имя, embed,
        // вызов с неизвестным результатом, отрицательный литерал - и для forward-объявлений без типа).
        // Any - обычный выводимый тип → эмитим единообразно emitTypeName(inferred). INVALID у
        // переменной - ошибка вывода: тихий fallback на носитель Any запрещён (AGENTS rule 5).
        QualType inferred = var_node.inferredType;
        // Fallback на таблицу символов запрещён: тип обязан быть материализован семантикой на
        // узле (включая forward-объявления, завершённые определением). Отсутствие - дефект
        // материализации; ниже выдаётся диагностика (тихий носитель Any недопустим, AGENTS п.5).
        if (!inferred.isValid()) {
            if (var_node.m_initializer) {
                FAULT("unable to infer type for variable '{}'", var_node.text());
            } else {
                FAULT("unable to generate C++ type '{}'", type_generic::Any);
            }
            return;
        }
        // Ссылочная переменная без явного типа (`&& x := 5`): inferred уже несёт полный ссылочный тип
        // (semantic обернул pointee видом из префиксного сигла). Базу (pointee) берём из типа;
        // отсутствие pointee — нарушение инварианта анализа, а не повод подставить сам тип.
        if (ref_wrapper || ref_unique) {
            if (!resolveRefPointee(var_node, inferred, ref_base_id, ref_pointee_cpp)) {
                return;
            }
        }
        const bool closureValue = m_ectx.m_services.readTypes().store().isClosureType(inferred.getTypeId());
        if (closureValue) {
            // Тип замыкания определён анализатором и имеет ИМЕНОВАННЫЙ C++-класс (`auto` запрещён):
            // имя строится из номинальной идентичности closure-типа (`DeclId`).
            cpp_type = "trust_lambda_" + std::to_string(m_ectx.m_services.readTypes().store().closureNominalOf(inferred.getTypeId()));
        } else if (std::optional<std::string> name = m_driver.m_names.emitTypeName(inferred); name && !name->empty()) {
            cpp_type = std::move(*name);
        } else {
            FAULT("unable to generate C++ type '{}'", type_generic::Any);
            return;
        }
    }

    // Инклуды типа не нужны здесь: emitTypeName отметил тип (m_ectx.m_accumulators.usedTypes), инклуды будут
    // сформированы из них ПОСЛЕ обхода AST (collectTypeIncludes).

    // Маркер `_` — «объявить без значения»; экспорт без реального инициализатора недопустим.
    const VarInitKind initKind = var_node.initKind();
    const bool noneInit = initKind == VarInitKind::Uninitialized || initKind == VarInitKind::DeferredInit;

    // Optional-цель с ссылочным внутренним типом (`Optional<Shared<T>>` и т.п.):
    // C++ `std::optional` не конвертирует значение в ссылочную обёртку неявно —
    // инициализатор оборачивается в C++-тип внутренней ссылки.
    TypeId optionalInnerRef = INVALID_TYPE_ID;
    TypeId declaredTypeId = declared.isValid() ? declared.getTypeId() : INVALID_TYPE_ID;
    if (declaredTypeId == INVALID_TYPE_ID && var_node.m_type && var_node.m_type->kind() == ParserToken::Kind::TypeName) {
        const auto& it = static_cast<const IdentType&>(*var_node.m_type);
        declaredTypeId = it.resolvedState.isValid() ? it.resolvedState.getTypeId() : it.resolvedTypeId;
    }
    if (declaredTypeId != INVALID_TYPE_ID) {
        const auto* opt = m_ectx.m_services.readTypes().store().getTypeDataAs<NativeTemplateTypeData>(declaredTypeId);
        const TypeId optionalBase = m_ectx.m_services.readTypes().findType(type::Optional).value_or(INVALID_TYPE_ID);
        if (opt != nullptr && opt->templateOf != INVALID_TYPE_ID && opt->args.size() == 1 && optionalBase != INVALID_TYPE_ID &&
            m_ectx.m_services.readTypes().store().desugaredTypeId(opt->templateOf) == m_ectx.m_services.readTypes().store().desugaredTypeId(optionalBase) &&
            typeRefOf(m_ectx.m_services.readTypes().store().desugaredTypeId(opt->args[0])).has_value()) {
            optionalInnerRef = opt->args[0];
        }
    }
    const bool optionalRefInit = optionalInnerRef != INVALID_TYPE_ID && var_node.m_initializer && !noneInit;

    // Экспорт (`@[export("...")@]`): точное C/C++-имя; trust-манглинг и модульная изоляция не
    // применяются. C++-имя квалифицированное — открываем namespace-сегменты вокруг определения.
    const std::string nativeName{m_ectx.m_services.declCppFacts().cppNameOf(var_node.declId())};
    // Model B(b): C-ABI-имя символа экспорта (`@[export("NAME")@]` без `::`); реальное C++-имя
    // сохраняется, символ `NAME` публикуется `asm`-меткой (без переименования).
    const std::string cExportAlias{m_ectx.m_services.declCppFacts().cppAliasNameOf(var_node.declId())};
    std::vector<std::string> nativeNamespaces;
    if (!nativeName.empty()) {
        // Инвариант уже проверен при разборе/семантике (`@[export@]` требует реального значения);
        // кодоген не повторяет пользовательскую диагностику — нарушение контракта AST = ICE.
        EXPECT(!noneInit && "export without an initializer must be rejected before codegen");
        if (cppLinkageOf(nativeName) == CppLinkage::C && requiresCppLinkage(cpp_type)) {
            FAULT("C-linkage export '{}' requires a C-compatible type (no C++ namespaces/templates)", var_node.text());
            return;
        }
        // `@[export("a::b::c")@]` задаёт ПОЛНОЕ C++-имя символа ([antipatterns.forbidden]): сегменты, уже открытые
        // объемлющей namespace-областью (`ns:: { ... }`), повторно НЕ открываются (см. decl_func_emit).
        const CppQualifiedParts parts = splitCppName(nativeName);
        const std::vector<std::string> open = openNamespaceSegments(m_ectx.m_output.namespaceStack);
        const std::optional<std::vector<std::string>> remaining = namespacesToOpenForFullName(parts.namespaces, open);
        if (!remaining.has_value()) {
            FAULT("export name '{}' is not reachable from the enclosing namespace '{}'", nativeName, namespacePathString(open));
            return;
        }
        nativeNamespaces = *remaining;
        var_name = parts.name;
        for (const std::string& ns : nativeNamespaces) {
            m_ectx.appendTo(output_idx, cppNamespaceOpen(ns, /*inlineForm=*/false));
        }
        if (cppLinkageOf(nativeName) == CppLinkage::C) {
            m_ectx.appendTo(output_idx, "extern \"C\" {\n");
        }
    }
    // Model B(b): C-ABI-экспорт переменной требует C-совместимого типа (иначе невалидный C++).
    if (!cExportAlias.empty() && requiresCppLinkage(cpp_type)) {
        FAULT("C-linkage export '{}' requires a C-compatible type (no C++ namespaces/templates)", var_node.text());
        return;
    }

    // Generic-лямбды инициализатора: closure-классы — до объявления переменной.
    if (var_node.m_initializer) {
        emitGenericLambdaFunctors(*var_node.m_initializer, output_idx);
    }
    // Диапазон объявления модуля принадлежит заголовку (если оно там опубликовано);
    // локальная переменная в заголовок не попадает — её диапазон мапится здесь.
    const bool declaredInHeader = m_ectx.m_declFacts.isPublishedByHeader(&var_node) || m_ectx.m_declFacts.isDeclaredByHeader(&var_node);
    MapperScope scope(m_ectx.m_services.source(), var_node.range(), output_idx, m_ectx.m_mode.forwardDeclOnly || !declaredInHeader);
    // Константность ОБЪЯВЛЕНИЯ переменной - attr::Const на узле ('^' на имени или
    // @[const@]). Became-const (`x := 42; x^ += 1;`) — flow-факт DA-прохода; декларация
    // остаётся не-const. Признак на узле = const «в типе» объявления.
    // Префикс влияет на смещение имени в выводе (source-map): имя идёт после "<prefix> <cpp_type> ".
    const bool constVar = var_node.has_attr(m_ectx.m_services.attrs(), attr::Const);
    std::string storagePrefix;
    // `@[comptime@]`+`^` модульная переменная В ЗАГОЛОВКЕ пакета: заголовок несёт ОПРЕДЕЛЕНИЕ
    // `inline constexpr` (C++ constexpr-переменная требует определения в том же TU; `extern constexpr`
    // без инициализатора — не определение, GCC/clang отвергают). `.cppt` это определение не повторяет
    // (redefinition) — пропуск в `DeclEmitter::visit_VarDecl`.
    bool comptimeConstHeaderDef = false;
    if (var_node.has_attr(m_ectx.m_services.attrs(), attr::Comptime)) {
        // Строка НЕ constexpr-конструируема (`std::basic_string` — не литеральный тип):
        // `@[comptime@]`-строка невыразима ни как constexpr, ни как constinit. Fail-closed:
        // явная диагностика вместо невалидного C++ (обратная связь: comptime string table).
        // Тип берётся из материализованного inferredType, а для типизированной переменной —
        // из узла аннотации (комментарий выше: inferredType может быть INVALID).
        TypeId comptimeType = var_node.inferredType.getTypeId();
        if (comptimeType == INVALID_TYPE_ID && var_node.m_type != nullptr) {
            if (const auto* typeNameNode = var_node.m_type->as<IdentName>(); typeNameNode != nullptr) {
                comptimeType = typeNameNode->resolvedTypeId;
            }
        }
        const auto& comptimeStore = m_ectx.m_services.readTypes().store();
        if (comptimeType != INVALID_TYPE_ID && comptimeStore.isStringType(comptimeType)) {
            FAULT("'@[comptime@]' is not applicable to string constant '{}': the owning string type is not constexpr-constructible; "
                  "use a non-owning view `@[comptime@] {} : std::string_view := \"...\"` (or expose it via an exported function)",
                  var_node.text(), var_node.text());
            return;
        }
        // Ось времени вычисления: const → constexpr (immutable, usable in constant expression),
        // без const → constinit (compile-time init, остаётся изменяемой). constinit применим
        // только к переменной со static-хранением (уровень модуля/namespace); C++20.
        // Исключение: динамический `Vector` (std::vector) не может быть constexpr-переменной
        // (heap-allocation в constant expression запрещена); для литеральной таблицы вида
        // `Vector<std::string_view>` эмитим `const` с инициализацией (значения — статические view).
        const bool comptimeDynamicVector = comptimeType != INVALID_TYPE_ID && comptimeStore.isVectorType(comptimeStore.desugaredTypeId(comptimeType));
        if (constVar) {
            comptimeConstHeaderDef = m_ectx.m_mode.forwardDeclOnly && var_node.m_initializer && !noneInit;
            storagePrefix +=
                comptimeConstHeaderDef ? (comptimeDynamicVector ? "inline const " : "inline constexpr ") : (comptimeDynamicVector ? "const " : "constexpr ");
        } else if (comptimeDynamicVector) {
            storagePrefix += "const ";
        } else {
            storagePrefix += "constinit ";
        }
    } else if (constVar) {
        storagePrefix += "const ";
    }
    if (var_node.has_attr(m_ectx.m_services.attrs(), attr::ThreadLocal)) {
        storagePrefix += "thread_local ";
    }
    // ISO/GNU-атрибуты объявления переменной — лидирующий префикс: стандартные атрибуты обязаны
    // стоять ПЕРЕД decl-specifiers (`extern [[...]]` невалиден в C++).
    const std::string attrPrefix = cppVarAttrPrefix(m_ectx.m_services.attrs(), var_node);
    // `@[export@]` переменной публикует символ: default-видимость обязательна при
    // `-fvisibility=hidden`. Явный `@[visibility(...)@]` не дублируется.
    const bool publishesVar = !nativeName.empty() || !cExportAlias.empty();
    const std::string exportAttrPrefix =
        (publishesVar && !var_node.has_attr(m_ectx.m_services.attrs(), attr::Visibility)) ? cppDefaultVisibilityAttr() : std::string();
    // `extern`: forward-декларация — всегда; для экспорта — только у const (у прочих типов
    // внешнее сцепление уже дефолтное). Атрибуты идут раньше `extern`.
    const bool forwardDecl = (!var_node.m_initializer || m_ectx.m_mode.forwardDeclOnly) && !comptimeConstHeaderDef;
    const bool needsExtern = (forwardDecl || (publishesVar && constVar)) && !comptimeConstHeaderDef;
    const std::string prefix = exportAttrPrefix + attrPrefix + (needsExtern ? "extern " : "") + storagePrefix;
    // Forward-объявление `x:Type := ...;` → C++ extern-декларация переменной (объявление без
    // определения); иначе - определение с инициализатором.
    // Маркер `_` в позиции инициализатора (`x := _;` / `x:Type := _;`) - «объявить без значения»,
    // не инициализатор-значение: кодоген эмитит определение без инициализатора `T c_x;`
    // (запись до чтения гарантирует анализатор). Проверяем по kind (Ident) ДО text(), т.к.
    // text() требует source-терм, а ручные тестовые узлы (RangeExpr/CallExpr и т.п.) его не имеют.
    if (!cExportAlias.empty() && var_name != cExportAlias) {
        // Model B(b): публикуем C-символ `NAME` `asm`-меткой на объявлении переменной.
        var_name += " asm(\"" + cExportAlias + "\")";
    }
    const TypeId varTypeId = declaredTypeId != INVALID_TYPE_ID ? declaredTypeId : var_node.inferredType.getTypeId();
    const bool functionDeclarator = isFunctionPointerDeclaratorType(m_ectx.m_services.readTypes(), varTypeId);
    const DeclaratorPlacement declarator = placeDeclaratorName(cpp_type, var_name, functionDeclarator);
    const std::string& decl_name = declarator.text;
    uint32_t namePrefixLen = static_cast<uint32_t>(prefix.length()) + declarator.nameOffset;
    if (forwardDecl) {
        m_ectx.appendTo(output_idx, prefix + decl_name + ";");
    } else {
        // Reference-wrapper (std::shared_ptr/std::weak_ptr/Take): инициализация конструкторным стилем
        // `cpp_type name(<init>);` (копирование из существующей ссылки/weak). Создание владеющего
        // объекта из ЗНАЧЕНИЯ — через единый `CppTranspiler::emitValueForTarget` (хелперы `trusted-cpp.hpp`).
        // Владеющий ресурс с deleter (@[deleter(D)@]) — `trust::shared_adopt`/`trust::unique_adopt`
        // (перенос владения сырым handle). Для unique D — часть типа, для shared D стирается.
        const bool adopt_init = !deleter_cpp.empty() && (ref_wrapper || ref_unique) && !noneInit;
        if (noneInit) {
            // Маркер `_` — объявить без значения: значение-тип остаётся неинициализированным,
            // Optional/ссылочная обёртка получает валидное пустое состояние (default-ctor).
            m_ectx.appendTo(output_idx, prefix + decl_name + ";");
        } else if (optionalRefInit) {
            // Optional<std::shared_ptr<T>>/Optional<std::unique_ptr<T>>: внутренний C++-объект создаётся
            // явно, затем кладётся в optional (converting ctor optional из готового T).
            const auto innerCpp = m_driver.m_names.emitTypeName(optionalInnerRef);
            if (!innerCpp.has_value() || innerCpp->empty()) {
                FAULT("unable to generate C++ type for optional reference '{}'", var_node.text());
                return;
            }
            const bool addrInit = var_node.m_initializer->kind() == ParserToken::Kind::RefMakeExpr;
            const TypeId initType = ast::materializedValueType(*var_node.m_initializer).getTypeId();
            bool initIsOptional = false;
            if (initType != INVALID_TYPE_ID) {
                const auto& rt = m_ectx.m_services.readTypes();
                const auto* initOpt = rt.store().getTypeDataAs<NativeTemplateTypeData>(rt.store().desugaredTypeId(initType));
                const TypeId optionalBase = rt.findType(type::Optional).value_or(INVALID_TYPE_ID);
                initIsOptional = initOpt != nullptr && initOpt->templateOf != INVALID_TYPE_ID && optionalBase != INVALID_TYPE_ID &&
                                 rt.store().desugaredTypeId(initOpt->templateOf) == rt.store().desugaredTypeId(optionalBase) && initOpt->args.size() == 1 &&
                                 rt.store().desugaredTypeId(initOpt->args[0]) == rt.store().desugaredTypeId(optionalInnerRef);
            }
            m_ectx.appendTo(output_idx, prefix + decl_name + " = ");
            if (initIsOptional) {
                m_driver.emitExpr(var_node.m_initializer.get());
            } else if (addrInit) {
                m_driver.emitExpr(var_node.m_initializer.get());
            } else if (m_driver.needsRefValueWrap(var_node.m_initializer.get(), optionalInnerRef)) {
                // Значение → владеющая ссылка `shared`: эмиссию фабрики владеет ЕДИНЫЙ
                // `CppTranspiler::emitValueForTarget` (A2/[fact.owner]); здесь — только вызов владельца.
                m_driver.emitValueForTarget(var_node.m_initializer.get(), optionalInnerRef);
            } else {
                const auto& innerTypes = m_ectx.m_services.readTypes();
                const TypeId innerCanon = innerTypes.store().desugaredTypeId(optionalInnerRef);
                const std::optional<RefType> innerRefKind = typeRefOf(innerCanon);
                if (innerRefKind.has_value() && referenceContractOf(*innerRefKind).has(kCapMoveOnly)) {
                    // Владелец move-only (unique) внутри Optional: C++-имя владельца (с deleter'ом, если
                    // задан) — из целевых фактов; создание значения — единая фабрика `ref_from_value`.
                    if (!innerCpp.has_value() || innerCpp->empty()) {
                        FAULT("unable to generate C++ type for optional unique reference");
                        return;
                    }
                    m_ectx.appendTo(output_idx, "trust::ref_from_value<" + *innerCpp + ">(");
                    m_driver.emitExpr(var_node.m_initializer.get());
                    m_ectx.appendTo(output_idx, ")");
                } else {
                    m_ectx.appendTo(output_idx, *innerCpp + "(");
                    m_driver.emitExpr(var_node.m_initializer.get());
                    m_ectx.appendTo(output_idx, ")");
                }
            }
            m_ectx.appendTo(output_idx, ";");
        } else if (adopt_init) {
            if (ref_unique) {
                m_ectx.appendTo(output_idx, prefix + decl_name + " = trust::unique_adopt<" + ref_pointee_cpp + ", " + deleter_cpp + ">(");
            } else {
                const auto& adoptStore = m_ectx.m_services.readTypes().store();
                const TypeId adoptCanon = adoptStore.desugaredTypeId(varTypeId);
                EXPECT(refAccessPolicyOf(adoptStore, adoptCanon) == INVALID_TYPE_ID &&
                       "deleter adopt requires a plain shared/unique reference (semantic rejects synchronized deleter)");
                m_ectx.appendTo(output_idx, prefix + decl_name + " = trust::shared_adopt<" + ref_pointee_cpp + ">(");
            }
            m_driver.emitExpr(var_node.m_initializer.get());
            m_ectx.appendTo(output_idx, ", " + deleter_cpp + "{});");
        } else if (ref_wrapper) {
            // Инициализатор - адресная операция `& shared_var` (RefMakeExpr, даёт weak-временное
            // `std::weak_ptr<...>(c_x)`): копирующая `cpp_type name = <init>;` (с временного Weak валидно).
            // Most-vexing-parse бывает только у `name(T())` (пустой конструктор-вызов парсится как
            // объявление функции): там — brace `name{T()}` (explicit-ctor доступен в direct-list-init).
            // Прочие инициализаторы — конструкторный стиль `name(<init>);`.
            const bool addrInit = var_node.m_initializer && var_node.m_initializer->kind() == ParserToken::Kind::RefMakeExpr;
            const CallExpr* callInit =
                (var_node.m_initializer && var_node.m_initializer->kind() == ParserToken::Kind::CallExpr) ? var_node.m_initializer->as<CallExpr>() : nullptr;
            const bool vexingInit = callInit != nullptr && (!callInit->m_args.has_value() || callInit->m_args->empty());
            if (addrInit) {
                m_ectx.appendTo(output_idx, prefix + decl_name + " = ");
                m_driver.emitExpr(var_node.m_initializer.get());
                m_ectx.appendTo(output_idx, ";");
            } else if (m_driver.needsRefValueWrap(var_node.m_initializer.get(), declared.getTypeId())) {
                // Значение → владеющая ссылка `shared`: эмиссию фабрики владеет
                // `CppTranspiler::emitValueForTarget` (A2/[fact.owner]); copy-init не подвержен most-vexing-parse.
                m_ectx.appendTo(output_idx, prefix + decl_name + " = ");
                m_driver.emitValueForTarget(var_node.m_initializer.get(), declared.getTypeId());
                m_ectx.appendTo(output_idx, ";");
            } else if (vexingInit) {
                m_ectx.appendTo(output_idx, prefix + decl_name + "{");
                m_driver.emitExpr(var_node.m_initializer.get());
                m_ectx.appendTo(output_idx, "};");
            } else {
                m_ectx.appendTo(output_idx, prefix + decl_name + "(");
                m_driver.emitExpr(var_node.m_initializer.get());
                m_ectx.appendTo(output_idx, ");");
            }
        } else if (ref_unique) {
            // Эксклюзивное владение (`std::unique_ptr<T[, D]>`). Инициализатор — сырая C++-вставка
            // (`{% %}`), напр. конверсия `$s.to_unique()`, — уже даёт значение нужного типа; иначе
            // создаём объект ЕДИНОЙ фабрикой по типу-владельцу (`trust::ref_from_value<Owner>`).
            const bool embedInit = var_node.m_initializer && var_node.m_initializer->kind() == ParserToken::Kind::EmbedExpr;
            // Инициализатор уже имеет вид `unique` (напр. `to_unique(s)`): переносим владение
            // напрямую (move-init), а не создаём новый объект.
            const TypeId uniqueInitType =
                (var_node.m_initializer != nullptr) ? ast::materializedValueType(*var_node.m_initializer).getTypeId() : INVALID_TYPE_ID;
            const std::optional<RefType> uniqueInitRefKind = uniqueInitType != INVALID_TYPE_ID ? typeRefOf(uniqueInitType) : std::nullopt;
            const bool directUniqueInit = uniqueInitRefKind.has_value() && referenceContractOf(*uniqueInitRefKind).has(kCapMoveOnly);
            if (embedInit || directUniqueInit) {
                m_ectx.appendTo(output_idx, prefix + decl_name + " = ");
                m_driver.emitExpr(var_node.m_initializer.get());
                m_ectx.appendTo(output_idx, ";");
            } else {
                const std::optional<std::string> ownerCpp = m_driver.m_names.emitTypeName(declared.getTypeId());
                if (!ownerCpp.has_value() || ownerCpp->empty()) {
                    FAULT("unable to generate C++ owner type for unique reference '{}'", var_node.text());
                    return;
                }
                m_ectx.appendTo(output_idx, prefix + decl_name + " = trust::ref_from_value<" + *ownerCpp + ">(");
                m_driver.emitExpr(var_node.m_initializer.get());
                m_ectx.appendTo(output_idx, ");");
            }
        } else if (var_node.has_attr(m_ectx.m_services.attrs(), attr::Comptime) && var_node.m_initializer &&
                   var_node.m_initializer->kind() == ParserToken::Kind::StrChar &&
                   m_ectx.m_services.readTypes().store().isStaticViewType(
                       var_node.inferredType.getTypeId() != INVALID_TYPE_ID
                           ? var_node.inferredType.getTypeId()
                           : (var_node.m_type && var_node.m_type->as<IdentName>() ? var_node.m_type->as<IdentName>()->resolvedTypeId : INVALID_TYPE_ID))) {
            // `@[comptime@]`-строка как НЕВЛАДЕЮЩИЙ view (`std::string_view`): константный view над литералом,
            // пригодный в constant expressions (comptime-таблицы). `std::string_view` constexpr-конструируем;
            // длина — `sizeof(literal) - 1` (корректно учитывает экранирование/встроенные NUL).
            // Литерал рендерится ОДИН раз в строку (подавленный source-map) и вставляется дважды текстом.
            const std::string lit = m_driver.renderExprToString(var_node.m_initializer.get());
            m_ectx.appendTo(output_idx, prefix + decl_name + "(" + lit + ", sizeof(" + lit + ") - 1);");
        } else {
            m_ectx.appendTo(output_idx, prefix + decl_name + " = ");
            // Целевой тип инициализации — материализованный семантикой факт ([backend.no-reanalysis]): тип
            // локальной переменной выводит семантика, кодоген его не пересчитывает.
            TypeId initTarget = var_node.inferredType.getTypeId();
            if (initTarget == INVALID_TYPE_ID && var_node.m_type != nullptr && var_node.m_type->kind() == ParserToken::Kind::TypeName) {
                // Тип аннотации материализован семантикой в узле (identity).
                const auto* annotationType = var_node.m_type->as<IdentType>();
                if (annotationType != nullptr) {
                    initTarget = annotationType->resolvedTypeId;
                }
            }
            m_driver.emitValueForTarget(var_node.m_initializer.get(), initTarget);
            m_ectx.appendTo(output_idx, ";");
        }
        // Trust-условия переменной (--solver-mode=assert): проверка сразу после объявления/инициализации.
        if (!var_node.m_trust.empty()) {
            m_ectx.appendTo(output_idx, "\n"); // проверка - на отдельной строке
            m_driver.m_contract.emitTrustChecks(var_node.m_trust);
        }
        // Тип-условия (тип с trust_assert): при создании значения типа (объявление переменной
        // этого типа) проверяем значение - имя типа подставляется как значение переменной.
        // Источник условий - узел декларации типа (VarDecl::m_typeDecl, ставит семантика);
        // trust-имя типа - из аннотации переменной. Без копий и без карт.
        if (var_node.m_typeDecl && var_node.m_initializer && !noneInit && !var_node.m_typeDecl->m_trust.empty()) {
            m_driver.m_contract.emitTypeTrustChecks(var_node.m_typeDecl->m_trust, requiredText(*var_node.m_type), var_name);
        }
    }

    // Добавляем маппинг имени переменной для hover-ссылок.
    // Диапазон trust-имени: nameRange() хранит диапазон реального имени (важно при
    // макро-раскрытии, где range() самого узла - оператор). Fallback - имя в начале range().
    MapperRange trustNameRange = var_node.nameRange();
    // Fallback на range() узла (имя в начале range) - только если range() валиден, иначе
    // makeLoc с невалидным fileIdx упадёт. Финальную проверку делает mapDeclaredName.
    if (trustNameRange.isInvalid() && !var_node.range().isInvalid()) {
        MapperLocation trustNameBegin = m_ectx.m_services.source().makeLoc(var_node.range().begin.fileIdx(), var_node.range().begin.offset());
        MapperLocation trustNameEnd =
            m_ectx.m_services.source().makeLoc(trustNameBegin.fileIdx(), trustNameBegin.offset() + static_cast<uint32_t>(var_node.text().size()));
        trustNameRange = MapperRange(trustNameBegin, trustNameEnd);
    }
    // Имя выводится сразу после префикса "<cpp_type> " (или "extern <cpp_type> " для forward).
    // trust-имя в маппинге - исходное (var_node.text(), для нативных с '%'), cpp-имя - манглированное.
    mapDeclaredName(output_idx, trustNameRange, namePrefixLen, var_node.text(), var_name);

    if (!nativeName.empty()) {
        if (cppLinkageOf(nativeName) == CppLinkage::C) {
            m_ectx.appendTo(output_idx, "\n}\n");
        }
        for (std::size_t i = 0; i < nativeNamespaces.size(); ++i) {
            m_ectx.appendTo(output_idx, "\n" + cppNamespaceClose(/*inlineForm=*/false));
        }
    }
}

} // namespace trust
