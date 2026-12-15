// ExprEmitter: Вызов функции/метода: аргументы, шаблонные аргументы, format-строки, интринсики.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/visibility.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {

/// RAII-обёртка защиты стека: печатает `(guard(), ` в конструкторе и `)` в деструкторе.
/// Форма comma-выражения живёт здесь; в ветках эмиссии ручных пар скобок нет.
class StackGuardScope {
  public:
    StackGuardScope(CppEmitContext& ectx, const std::optional<std::string>& guard)
    : m_ectx(ectx)
    , m_open(guard.has_value()) {
        if (m_open) {
            m_ectx.append("(");
            m_ectx.append(*guard);
            m_ectx.append(", ");
        }
    }
    ~StackGuardScope() {
        if (m_open) {
            m_ectx.append(")");
        }
    }
    StackGuardScope(const StackGuardScope&) = delete;
    StackGuardScope& operator=(const StackGuardScope&) = delete;

  private:
    CppEmitContext& m_ectx;
    bool m_open;
};

/// Тип параметра нативного импорта, объявленного как `@[reftype("shared")]`: на границе C++
/// такой параметр имеет вид `std::shared_ptr<T>` (симметрично возврату, оборачиваемому
/// `from_shared_ptr`). INVALID — не shared-параметр нативного импорта.
TypeId nativeSharedParamType(const CallExpr& call, std::size_t index) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return INVALID_TYPE_ID;
    }
    const IdentName* ident = call.m_callee->as<IdentName>();
    if (ident == nullptr || ident->resolvedDecl == nullptr || !ident->resolvedDecl->is<FuncDecl>()) {
        return INVALID_TYPE_ID;
    }
    const FuncDecl& fdecl = *ident->resolvedDecl->as<FuncDecl>();
    if (!fdecl.isNativeImport()) {
        return INVALID_TYPE_ID;
    }
    const Parameter* param = ast::parameterAt(fdecl, index);
    if (param == nullptr || !param->m_type) {
        return INVALID_TYPE_ID;
    }
    TypeId pt = INVALID_TYPE_ID;
    if (param->m_type->kind() == ParserToken::Kind::TypeName) {
        const auto& annotation = static_cast<const IdentType&>(*param->m_type);
        pt = annotation.resolvedState.isValid() ? annotation.resolvedState.getTypeId() : annotation.resolvedTypeId;
    }
    return (pt != INVALID_TYPE_ID && typeRefOf(pt) == RefType::kShared) ? pt : INVALID_TYPE_ID;
}

} // namespace

/// Вызов `callee(args)` с опциональной защитой стека: `(guard(), callee(args))`.
/// Аргументы — значения без приведений (`emitCallArgValues`).
void ExprEmitter::emitGuardedCall(const std::optional<std::string>& guard, std::string_view callee, const CallExpr& n) {
    StackGuardScope guardScope(m_ectx, guard);
    m_ectx.append(callee);
    m_ectx.append("(");
    if (n.argCasts.size() == ast::argumentCount(n)) {
        emitCastCallArgs(n);
    } else {
        emitCallArgValues(n);
    }
    m_ectx.append(")");
}

void ExprEmitter::emitCastCallArgs(const CallExpr& call, std::string_view defaultScope) {
    const std::size_t n = ast::argumentCount(call);
    // Решение о приведении принято СЕМАНТИКОЙ и записано на узле: эмиттер не пересчитывает
    // его из FunctionTypeData (иначе C++ мог бы выбрать другую перегрузку, чем анализатор).
    EXPECT(call.argCasts.size() == n && "operator dispatch: semantic must materialize argument casts");
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        const BoundArgument* record = ast::boundArgumentAt(call, i);
        if (record != nullptr && record->isDefault()) {
            // Подставленный default уже имеет тип параметра (аксессор возвращает его) — приведение не нужно.
            emitDefaultAccessorArg(*record, call, static_cast<std::uint32_t>(i), defaultScope);
            continue;
        }
        const AstNodeBase* arg = ast::argumentValueAt(call, i);
        EXPECT(arg != nullptr && "operator () dispatch: missing argument");
        // Цель приведения: представление позиции в ВЫБРАННОЙ сайтом единице специализации → базовое
        // представление параметра каллера (владелец факта — стадия `Optimize`, R39) → материализованная
        // семантикой цель неявной конверсии. Решение не пересчитывается (R1/R2). INVALID - параметр
        // Auto/неизвестен: приводить некуда (нативная функция без аннотации).
        std::optional<TypeId> target;
        if (const representation::SpecializationUnit* unit = m_ectx.specializationUnitOf(call)) {
            if (const TypeId* representation = unit->representationOf(i)) {
                target = *representation;
            }
        }
        if (!target.has_value()) {
            // Узел параметра каллера — по `resolvedDecl` вызова (семантика нормализует перегрузку/алиас);
            // проекция позиции — единая `ast::parameterAt`.
            const FuncDecl* callee = nullptr;
            if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
                const AstNodeBase* decl = call.m_callee->as<IdentName>()->resolvedDecl;
                if (decl != nullptr && decl->is<FuncDecl>()) {
                    callee = decl->as<FuncDecl>();
                }
            }
            if (callee != nullptr) {
                if (const Parameter* parameter = ast::parameterAt(*callee, i)) {
                    target = m_ectx.representationOf(parameter);
                }
            }
        }
        const TypeId castTarget = target.has_value() ? *target : call.argCasts[i];
        if (castTarget == INVALID_TYPE_ID) {
            m_driver.emitExpr(arg);
        } else if (isAnyType(castTarget, m_ectx.m_services.readTypes())) {
            // Параметр `:Any`: C++-приведение к носителю НЕ выражает trust-тег значения — аргумент
            // конструируется носителем с ТОЧНЫМ тегом (единый эмиттер, см. emitValueForTarget).
            m_driver.emitValueForTarget(arg, castTarget);
        } else if (isTypeSetType(castTarget, m_ectx.m_services.readTypes())) {
            // Представление-набор (T2, `std::variant`): значение эмитится своей альтернативой
            // (единый эмиттер выбора альтернативы), а не `static_cast` к варианту.
            m_driver.emitValueForTarget(arg, castTarget);
        } else if (nativeSharedParamType(call, i) != INVALID_TYPE_ID) {
            m_ectx.append("(");
            if (castTarget == INVALID_TYPE_ID) {
                m_driver.emitExpr(arg);
            } else {
                emitCastOperand(arg, castTarget);
            }
            m_ectx.append(").get_shared()");
        } else {
            emitCastOperand(arg, castTarget);
        }
    }
}

// CallExpr - только выражение: callee(args). Statement-позицию оборачивает SemicolonStmt.
void ExprEmitter::visit_CallExpr(const CallExpr& n) {
    // Интринсик языка (например `trust::intrinsic_assert`): разворачивается на этапе генерации
    // (emitIntrinsic), а не эмитится как обычный вызов (см. types/intrinsics.hpp).
    if (n.m_callee) {
        // Интринсики и явные функции контроля стека (`trust_stack_check*`) разворачиваются
        // на этапе генерации (emitIntrinsic), а не эмитятся как обычный вызов.
        if (const auto id = findIntrinsicByName(requiredText(*n.m_callee))) {
            emitIntrinsic(*id, n);
            return;
        }
    }
    // Строка-формат: `"{}"(args)` / `'{}'(args)` - callee строковый литерал → std::format.
    if (n.m_callee && (n.m_callee->kind() == ParserToken::Kind::StrWChar || n.m_callee->kind() == ParserToken::Kind::StrChar)) {
        emitFormatCall(n);
        return;
    }
    // Строковое значение-формат (runtime-строка): `fmt(args...)` → trust::formatDynamic.
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        const AttrPool& attrs = m_ectx.m_services.attrs();
        const auto fmtAttr = attrs.lookup(attr::Format);
        if (fmtAttr.has_value() && n.has_attr(*fmtAttr)) {
            emitRuntimeFormatCall(n);
            return;
        }
    }
    // Рантайм-функции (print/assert): заголовки и C++-имя по callee (источник-имя или C++-имя).
    // C++-имя печатается из реестра (`runtimeSymbolName`), trust-имя не манглируется.
    std::optional<RuntimeSymbolId> runtimeSymbol;
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        runtimeSymbol = findRuntimeSymbolByName(requiredText(*n.m_callee));
        if (runtimeSymbol) {
            m_driver.m_includes.recordRuntimeSymbolHeaders(*runtimeSymbol);
        }
    }
    // Контроль переполнения стека: если callee - защищаемая функция (@[stack_check@]*), оборачиваем
    // вызов в comma-выражение `(check(), call)`, чтобы вставка работала и в выражении, и в statement.
    const std::optional<std::string> guard = stackCheckExpr(n);
    if (guard) {
        m_driver.m_includes.recordRequiredInclude("@trust/stack_check.hpp");
    }
    // Перегруженный оператор `()` (member): `(obj)(static_cast<...>(args...))`. Выбор сделан
    // семантикой; C++ не должен разрешать набор повторно.
    if (n.resolvedOperator.form != OperatorForm::None) {
        StackGuardScope guardScope(m_ectx, guard);
        m_ectx.append("(");
        m_driver.emitExpr(n.m_callee.get());
        m_ectx.append(")(");
        // Default-аксессор оператора `()` — static-член типа получателя; тип берётся БЕЗ вычисления
        // выражения (`decltype` — unevaluated context).
        std::string operatorScope;
        if (n.m_callee) {
            m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
            operatorScope = "std::remove_reference_t<decltype((" + m_driver.renderExprToString(n.m_callee.get()) + "))>";
        }
        emitCastCallArgs(n, operatorScope);
        m_ectx.append(")");
        return;
    }
    // Конструктор НАТИВНОГО шаблона-типа (`Iterator<T>(...)`): callee - абстрактный native-шаблон,
    // а n.resultType - конкретная инстанциация (Iterator<Int32>). Эмитим C++-имя инстанциации
    // (trust::TIterator<int32_t>) + on-use инклуд; без манглинга `c_Iterator`.
    TypeId calleeType = INVALID_TYPE_ID;
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        calleeType = n.m_callee->as<IdentName>()->resolvedTypeId;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType == INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType)) {
        FAULT("constructor of native template '{}' requires the generic template form: write ':<Template><...>(...)' "
              "(the instance-alias name '{}' is not a constructor), or annotate the target with an explicit type",
              requiredText(*n.m_callee), requiredText(*n.m_callee));
        return;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType) &&
        !m_ectx.m_services.readTypes().store().isNativeTemplateType(n.resultType)) {
        FAULT("constructor of native template '{}' must produce a native template instance, got '{}'", requiredText(*n.m_callee),
              m_ectx.m_services.readTypes().printer().typeNameOf(n.resultType));
        return;
    }

    // Конструктор НАТИВНОГО класса: `MyStr(...)` - callee - имя класса, зарегистрированного как
    // нативный класс (ClassDecl, Group::kNativeClass). Эмитим нативное C++-имя `std::string(...)`
    // (без мэнглинга `c_MyStr`, т.к. C++-struct НЕ генерируется) + инклуд класса on-use.
    if (calleeType != INVALID_TYPE_ID) {
        if (m_ectx.m_services.readTypes().store().isNativeClassType(calleeType)) {
            const std::string_view cpp = m_ectx.cppFactsView().declaredCppName(calleeType);
            if (!cpp.empty()) {
                m_driver.m_includes.recordUsedType(calleeType); // инклуд @[include@] on-use
                emitGuardedCall(guard, cpp, n);
                return;
            }
        }
    }
    // Конструктор пользовательского record-шаблона (`Box(...)`): семантика записала инстанциацию
    // в `CallExpr::resultType` (по типу-цели объявления/присваивания) → эмитим `c_Box<int32_t>(args)`
    // (в т.ч. ПУСТОЙ список). Без типа-цели - обычный путь (CTAD `c_Box(5)` для непустых).
    if (n.resultType != INVALID_TYPE_ID) {
        auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(n.resultType));
        if (cpp && !cpp->empty()) {
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Конструктор по ВТОРОМУ имени типа (`:A ::- T;` → `A(...)`): собственного C++-типа у алиаса
    // нет, поэтому имя берётся из РАЗРЕШЁННОГО типа, а не из spelling callee (`c_A` не существует).
    if (n.resultType == INVALID_TYPE_ID && calleeType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().fieldsOf(calleeType) != nullptr) {
        auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(calleeType));
        if (cpp && !cpp->empty()) {
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Вызов свободной функции: имя НЕ манглируется — конкретную C++-перегрузку различает C++-ABI,
    // а ВЫБОР перегрузки фиксируют приведения аргументов к её сигнатуре (иначе литералы/конверсии
    // дали бы другую перегрузку). Прямой вызов свободной системной функции (`_eq_(a,b)`): эмитится
    // как C++-оператор (`operator==(a,b)`), а не как несуществующая C++-функция `_eq_`
    // (идентификаторы с `__` зарезервированы).
    const bool calleeIsIdent = n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident;
    if (calleeIsIdent) {
        const std::string_view calleeName = requiredText(*n.m_callee);
        if (const op::OperatorInfo* opinfo = op::findByFunctionName(calleeName); opinfo != nullptr && opinfo->allowFree) {
            EXPECT(n.resolvedSignature != INVALID_TYPE_ID && "free operator call: semantic must resolve a signature");
            StackGuardScope guardScope(m_ectx, guard);
            m_ectx.append(m_ectx.cppName(calleeName, CppEntityKind::kOperator) + "(");
            emitCastCallArgs(n);
            m_ectx.append(")");
            return;
        }
    }
    // Нативный импорт-алиас: ключ — ОБЪЯВЛЕНИЕ callee (`resolvedDecl`), а не текст (одноимённые
    // импорты разных модулей дают разные записи).
    // Обёртка защиты стека охватывает ВЕСЬ вызов этого пути (callee → template-args → args).
    StackGuardScope guardScope(m_ectx, guard);
    const IdentName* calleeIdentName = calleeIsIdent ? n.m_callee->as<IdentName>() : nullptr;
    // Статический член нативного класса: C++-имя печатает проекция владельца (visit_Ident),
    // а не манглинг trust-имени; overload-приведения аргументов остаются «нативными».
    const bool nativeStaticCallee = calleeIdentName != nullptr && nativeStaticOwner(*calleeIdentName) != INVALID_TYPE_ID;
    const bool nativeAlias = calleeIdentName != nullptr && !m_ectx.nativeCppNameOf(calleeIdentName->resolvedDecl).empty();
    const bool nativeCall = calleeIsIdent && (nativeStaticCallee || nativeAlias);
    // Декларативное требование стандарта на вызываемом объявлении (`@[cpp_std("c++NN")@]`):
    // проверяем при каждом вызове (в т.ч. нативного импорта — оно не эмитит C++-декларацию в модуле-владельце).
    if (calleeIdentName != nullptr && calleeIdentName->resolvedDecl != nullptr && calleeIdentName->resolvedDecl->is<FuncDecl>()) {
    }
    // Подстановленный default вызывается как `<scope>::<accessor>()`: область берётся из
    // КВАЛИФИЦИРОВАННОГО spelling вызываемой функции (аксессор определён в области объявления).
    std::string defaultScope;
    if (calleeIsIdent) {
        const std::string_view calleeSpelling = requiredText(*n.m_callee);
        if (utils::isQualifiedName(calleeSpelling)) {
            defaultScope = std::string(calleeSpelling.substr(0, calleeSpelling.rfind("::")));
        }
        if (defaultScope.empty()) {
            // Вызов значения с `operator()` (record/native-класс): аксессор — static-член ТИПА значения.
            const QualType valueState = ast::materializedValueType(*n.m_callee);
            const TypeId valueType =
                valueState.getTypeId() != INVALID_TYPE_ID ? m_ectx.m_services.readTypes().store().desugaredTypeId(valueState.getTypeId()) : INVALID_TYPE_ID;
            if (valueType != INVALID_TYPE_ID &&
                (m_ectx.m_services.readTypes().store().isRecordType(valueType) || m_ectx.m_services.readTypes().store().isNativeClassType(valueType))) {
                if (auto cpp = m_driver.m_names.emitTypeName(valueType)) {
                    defaultScope = std::move(*cpp);
                }
            }
        }
    }
    // Граница нативного вызова (P1-4 / TL-0106): нативный импорт, объявленный возвращающим владеющую
    // ссылку `shared` (`@[reftype("shared")@]`), соответствует C++-функции, возвращающей `std::shared_ptr<T>`
    // (TrustLang не выражает `std::shared_ptr` напрямую). Адаптер — ЕДИНАЯ named-фабрика
    // `trust::Shared<T>::from_shared_ptr(expr)` (refcount сохраняется, dynamic type не срезается).
    bool wrapSharedNative = false;
    const FuncDecl* nativeCallee =
        (nativeCall && calleeIdentName != nullptr && calleeIdentName->resolvedDecl != nullptr && calleeIdentName->resolvedDecl->is<FuncDecl>())
            ? calleeIdentName->resolvedDecl->as<FuncDecl>()
            : nullptr;
    if (nativeCallee != nullptr && nativeCallee->isNativeImport() && nativeCallee->m_type != nullptr &&
        nativeCallee->m_type->kind() == ParserToken::Kind::TypeName) {
        const auto* returnAnn = nativeCallee->m_type->as<IdentType>();
        const TypeId returnType =
            (returnAnn != nullptr) ? (returnAnn->resolvedState.isValid() ? returnAnn->resolvedState.getTypeId() : returnAnn->resolvedTypeId) : INVALID_TYPE_ID;
        if (returnType != INVALID_TYPE_ID && typeRefOf(returnType) == RefType::kShared) {
            if (auto cpp = m_driver.m_names.emitTypeName(returnType)) {
                m_ectx.append(*cpp + "::from_shared_ptr(");
                wrapSharedNative = true;
            }
        }
    }
    // Имя callee: базовое C++-имя (emitExpr); нативные имена (символ фиксирован внешней
    // библиотекой) не манглируются. Trust-имя, квалифицированное namespace-контейнером (`ns::f`),
    // эмитится через `cppName` (`ns::f`), а не nameToCpp по всему тексту (иначе `::` попал бы в один сегмент).
    if (calleeIsIdent && !nativeCall && !nativeAlias && calleeType == INVALID_TYPE_ID && utils::isQualifiedName(requiredText(*n.m_callee))) {
        std::string calleeCpp = m_ectx.cppName(requiredText(*n.m_callee), CppEntityKind::kFunction);
        // Внутренний (file-private) вызываемый в области имён: модуль-уникальный суффикс —
        // единая формула с объявлением (decl_func_emit) и обычной ссылкой (visit_Ident).
        if (calleeIdentName != nullptr && calleeIdentName->resolvedDecl != nullptr && calleeIdentName->resolvedDecl->isFilePrivate()) {
            calleeCpp += m_ectx.internalNameSuffix(calleeIdentName->resolvedDecl->module);
        } else if (calleeIdentName != nullptr && calleeIdentName->resolvedDecl != nullptr &&
                   calleeIdentName->resolvedDecl->visibility == AstNodeBase::Visibility::Protected) {
            calleeCpp += m_ectx.internalProtectedNameSuffix(calleeIdentName->resolvedDecl->module);
        }
        m_ectx.append(calleeCpp);
    } else if (runtimeSymbol) {
        // C++-имя рантайм-символа — из единого реестра; суффикс/манглинг не применяются.
        m_ectx.append(runtimeSymbolName(*runtimeSymbol));
    } else {
        m_driver.emitExpr(n.m_callee.get());
    }
    // Generic Trust-функция: явные типовые аргументы (native-import оставляем на C++ deduction).
    // Closure-тип не имеет C++-имени: если он попал в выведенные аргументы,
    // весь список оставляем на C++ deduction (аргументы уже приведены к инстанцированным типам).
    bool hasClosureTemplateArg = false;
    for (const TypeId tid : n.resolvedTemplateArgs) {
        if (m_ectx.m_services.readTypes().store().isClosureType(tid)) {
            hasClosureTemplateArg = true;
            break;
        }
    }
    if (calleeIsIdent && !nativeAlias && !n.resolvedTemplateArgs.empty() && !hasClosureTemplateArg) {
        m_ectx.append("<");
        for (size_t i = 0; i < n.resolvedTemplateArgs.size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            const TypeId tid = n.resolvedTemplateArgs[i];
            auto cpp = m_driver.m_names.emitTypeName(tid);
            if (!cpp) {
                FAULT("unable to generate C++ type for template argument");
                return;
            }
            m_ectx.append(*cpp);
        }
        m_ectx.append(">");
    }
    m_ectx.append("(");
    // Печать (`_print_`/`_eprint_`): значения понижаются единым входом печати (языковой тип → toString,
    // нативный — своим std::formatter); форматная строка остаётся нативным std::format_string.
    if (runtimeSymbol && (*runtimeSymbol == RuntimeSymbolId::kTrustPrint || *runtimeSymbol == RuntimeSymbolId::kTrustPrintErr)) {
        // `@print`/`@eprint` (их рантайм `@trust/io.hpp`) печатают через `std::format`/`std::format_string`
        // (C++20): под низким целевым стандартом — декларативная диагностика версии C++ (fail-closed),
        // а не падение в g++ на заголовке io.hpp.
        emitPrintCallArgs(n);
        return;
    }
    // Нативный generic-import оставлен на C++ deduction (приведения не эмитятся); у прочих вызовов
    // выбор перегрузки фиксируют приведения аргументов к объявленным типам (C++-имена не манглируются).
    if (nativeCall && !(n.resolvedNativeOverload && n.resolvedSignature != INVALID_TYPE_ID)) {
        emitCallArgs(n, defaultScope);
    } else {
        emitCallArgsWithCasts(n, defaultScope);
    }
    if (wrapSharedNative) {
        m_ectx.append(")");
    }
}

// Строка-формат `"{}"(args)` / `'{}'(args)` → `std::format(fmt, args...)`; способ
// форматирования — атрибут `attr::Format` на узле вызова (семантика). printf-стиль →
// рантайм-примитив `trust::formatPrintf`. Форматная строка — материализованный семантикой
// `CallExpr::formatString` (пересчёт именованных плейсхолдеров), иначе литерал callee.
void ExprEmitter::emitFormatCall(const CallExpr& n) {
    const AttrPool& attrs = m_ectx.m_services.attrs();
    const auto fmtAttr = attrs.lookup(attr::Format);
    const std::vector<std::string>* fmtArgs = (fmtAttr.has_value() && n.has_attr(*fmtAttr)) ? n.attr_args(*fmtAttr) : nullptr;
    const bool isPrintf = fmtArgs != nullptr && !fmtArgs->empty() && fmtArgs->at(0) == attr::FormatPrintf;
    const bool wide = n.m_callee && n.m_callee->kind() == ParserToken::Kind::StrWChar;
    if (isPrintf) {
        if (wide) {
            FAULT("printf-style formatting of a wide string literal is not supported; use a narrow literal or std::format style");
            return;
        }
        m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kFormatPrintf);
        m_ectx.append(std::format("{}(", runtimeSymbolName(RuntimeSymbolId::kFormatPrintf)));
        if (n.formatString.has_value()) {
            m_ectx.append("\"" + utils::escapeCppString(*n.formatString) + "\"");
        } else if (n.m_callee) {
            m_driver.emitExpr(n.m_callee.get());
        }
        if (n.m_args) {
            for (std::size_t i = 0; i < n.m_args->size(); ++i) {
                const AstNodeBase* value = ast::argumentValueAt(n, i);
                if (value == nullptr) {
                    continue;
                }
                m_ectx.append(", ");
                m_driver.emitExpr(value);
            }
        }
        m_ectx.append(")");
        return;
    }
    // Гейт целевого стандарта: `std::format` требует C++20 (fail-closed; при недостатке — ошибка).
    m_driver.m_includes.recordRequiredInclude("#include <format>");
    m_ectx.append("std::format(");
    if (n.formatString.has_value()) {
        m_ectx.append(wide ? "L\"" : "\"");
        m_ectx.append(utils::escapeCppString(*n.formatString));
        m_ectx.append("\"");
    } else if (n.m_callee) {
        m_driver.emitExpr(n.m_callee.get());
    }
    if (n.m_args) {
        for (std::size_t i = 0; i < n.m_args->size(); ++i) {
            const AstNodeBase* value = ast::argumentValueAt(n, i);
            if (value == nullptr) {
                continue;
            }
            m_ectx.append(", ");
            emitPrintArg(value);
        }
    }
    m_ectx.append(")");
}

// Динамический format-вызов по runtime-строке: `fmt(args...)` → `trust::formatDynamic(fmt, ...)`.
// Примитив проверяет индексы/синтаксис/типы в рантайме (fail-closed исключение trust::Error).
void ExprEmitter::emitRuntimeFormatCall(const CallExpr& n) {
    m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kFormatDynamic);
    m_ectx.append(std::format("{}(", runtimeSymbolName(RuntimeSymbolId::kFormatDynamic)));
    if (n.m_callee) {
        m_driver.emitExpr(n.m_callee.get());
    }
    if (n.m_args) {
        for (std::size_t i = 0; i < n.m_args->size(); ++i) {
            const AstNodeBase* value = ast::argumentValueAt(n, i);
            if (value == nullptr) {
                continue;
            }
            m_ectx.append(", ");
            emitPrintArg(value);
        }
    }
    m_ectx.append(")");
}

// Запись определяет opt-in метод `data()` (нестатический метод с таким именем)? Тогда печать записи
// использует ЕГО (разработчик кладёт в класс метод из модуля reflection, чтобы печатать приватные поля).
static bool recordHasPrintDataMethod(const TypeStore& store, TypeId recId) {
    const auto* methods = store.methodsOf(recId);
    if (methods == nullptr) {
        return false;
    }
    for (const auto& [key, info] : *methods) {
        (void)info;
        if (!key.isStatic && std::string_view(key.name) == op::printDataFunctionName()) {
            return true;
        }
    }
    return false;
}

// Элемент-запись контейнера печати: `Array<Rec>`/`Vector<Rec>`/`Optional<Rec>` → TypeId записи;
// иначе INVALID_TYPE_ID. `isOptional` — контейнер `Optional<T>` (элемент через `*`).
static TypeId recordContainerElement(const TypeReadModel& types, TypeId tid, bool& isOptional) {
    isOptional = false;
    const TypeStore& store = types.store();
    if (store.isArrayType(tid)) {
        const TypeId elem = store.arrayElementType(tid);
        return (elem != INVALID_TYPE_ID && typeRefOf(elem) == RefType::kValue && store.isRecordType(elem)) ? elem : INVALID_TYPE_ID;
    }
    if (isOptionalCppTarget(types, tid)) {
        const auto* nt = store.getTypeDataAs<NativeTemplateTypeData>(store.desugaredTypeId(tid));
        if (nt != nullptr && !nt->args.empty()) {
            const TypeId elem = nt->args[0];
            if (elem != INVALID_TYPE_ID && typeRefOf(elem) == RefType::kValue && store.isRecordType(elem)) {
                isOptional = true;
                return elem;
            }
        }
    }
    return INVALID_TYPE_ID;
}

// Понижение аргумента печати: языковой тип (enum/variant) отдаёт текстовую форму через ADL-точку
// `printData` (`trust::printArg`); ЗАПИСЬ рендерится ИНЛАЙН в точке печати по статической рефлексии
// (публичные поля; приватные → `_`). КОНТЕЙНЕР ЗАПИСЕЙ (`Array<Rec>`/`Vector<Rec>`/`Optional<Rec>`)
// рендерится тем же входом (элементы — рендером записи); прочие типы проходят неизменными (свой
// std::formatter). Заголовок подтягивается on-use.
void ExprEmitter::emitPrintArg(const AstNodeBase* value) {
    const QualType qt = ast::materializedValueType(*value);
    const TypeId tid = qt.getTypeId();
    const TypeReadModel& types = m_ectx.m_services.readTypes();
    const TypeStore& store = types.store();
    if (tid != INVALID_TYPE_ID && typeRefOf(qt) == RefType::kValue) {
        if (store.isRecordType(tid)) {
            // Opt-in printable form: разработчик определил в классе метод `_data_` (модуль reflection) —
            // используется ОН (может включать приватные поля). Иначе — публичные поля по рефлексии.
            if (recordHasPrintDataMethod(store, tid)) {
                m_ectx.append("(");
                m_driver.emitExpr(value);
                m_ectx.append(")." + utils::cppDeclName(op::printDataFunctionName()) + "()");
                return;
            }
            emitRecordPrintValue(value, tid);
            return;
        }
        bool isOptional = false;
        const TypeId elem = recordContainerElement(types, tid, isOptional);
        if (elem != INVALID_TYPE_ID) {
            emitRecordContainerPrintValue(value, elem, isOptional);
            return;
        }
    }
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_ectx.append("trust::printArg(");
    m_driver.emitExpr(value);
    m_ectx.append(")");
}

// Печать ЗНАЧЕНИЯ контейнера записей: инлайн-рендер элементов ТЕМ ЖЕ входом, что и прямой
// аргумент-запись (публичные поля по рефлексии, приватные → `_`). НЕ полагается на нативный
// range-форматтер (он требует `std::formatter<запись>`, которого нет). Тело класса НЕ меняется.
void ExprEmitter::emitRecordContainerPrintValue(const AstNodeBase* value, TypeId elemType, bool isOptional) {
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_driver.m_includes.recordRequiredInclude("#include <string>");
    m_ectx.append("([&]{ const auto& __trust_c = (");
    m_driver.emitExpr(value);
    m_ectx.append("); ");
    bool anyPrivate = false;
    if (isOptional) {
        m_ectx.append("if (!__trust_c.has_value()) { return std::string(\"_\"); } return ");
        anyPrivate = emitRecordStringExpr(elemType, "(*__trust_c)", 0);
        m_ectx.append("; }())");
    } else {
        m_ectx.append("std::string __trust_s = \"[\"; for (std::size_t __trust_i = 0; __trust_i < __trust_c.size(); ++__trust_i) { if (__trust_i != 0) { "
                      "__trust_s += \", \"; } __trust_s += ");
        anyPrivate = emitRecordStringExpr(elemType, "__trust_c[__trust_i]", 0);
        m_ectx.append("; } __trust_s += \"]\"; return __trust_s; }())");
    }
    if (anyPrivate) {
        reportPrivateFieldsWarning(value->range(), elemType);
    }
}

// Печать ЗНАЧЕНИЯ записи единым входом без члена класса: кодоген рендерит значения ПУБЛИЧНЫХ полей по
// статической рефлексии в точке печати; приватные поля недоступны в рантайме → `_` + предупреждение.
void ExprEmitter::emitRecordPrintValue(const AstNodeBase* value, TypeId recId) {
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_driver.m_includes.recordRequiredInclude("#include <string>");
    m_ectx.append("([&]{ const auto& __trust_r0 = (");
    m_driver.emitExpr(value);
    m_ectx.append("); return ");
    const bool anyPrivate = emitRecordStringExpr(recId, "__trust_r0", 0);
    m_ectx.append("; }())");
    if (anyPrivate) {
        reportPrivateFieldsWarning(value->range(), recId);
    }
}

// Предупреждение о приватных полях печатаемой записи (публичные → значения, приватные → `_`).
void ExprEmitter::reportPrivateFieldsWarning(MapperRange range, TypeId recId) {
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    m_ectx.m_services.report(range, trust::transpiler::DiagId::RecordPrivateFields,
                             "record '{}' has private fields; printing public fields only ('_' for private). "
                             "Add a reflection-module _data_() method to print private fields",
                             std::string(store.nameOf(recId)));
}

bool ExprEmitter::emitRecordStringExpr(TypeId recId, const std::string& var, int depth) {
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    const std::vector<TupleElementData>* fields = store.fieldsOf(recId);
    EXPECT(fields != nullptr && "record print: form must be materialized by semantic");
    m_ectx.append("(std::string(\"{\")");
    bool anyPrivate = false;
    for (std::size_t i = 0; i < fields->size(); ++i) {
        const TupleElementData& f = (*fields)[i];
        m_ectx.append(std::string(i == 0 ? " + \"" : " + \", ") + f.name + "=\"");
        if (f.access != Visibility::Public) {
            anyPrivate = true;
            m_ectx.append(" + \"_\"");
            continue;
        }
        const std::string cname = utils::cppDeclName(f.name);
        const TypeId ft = f.type.getTypeId();
        if (ft != INVALID_TYPE_ID && typeRefOf(f.type) == RefType::kValue && store.isRecordType(ft)) {
            const std::string sub = "__trust_r" + std::to_string(depth + 1);
            m_ectx.append(" + ([&]{ const auto& " + sub + " = (" + var + "." + cname + "); return ");
            emitRecordStringExpr(ft, sub, depth + 1);
            m_ectx.append("; }())");
        } else {
            m_ectx.append(" + trust::printText(" + var + "." + cname + ")");
        }
    }
    m_ectx.append(" + \"}\")");
    return anyPrivate;
}

// Аргументы вызова печати (`_print_`/`_eprint_`): первый аргумент — форматная строка std::format
// (без понижения), остальные — через `emitPrintArg`. Включает закрывающую ')'.
void ExprEmitter::emitPrintCallArgs(const CallExpr& call) {
    const std::size_t n = ast::argumentCount(call);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        const AstNodeBase* value = ast::argumentValueAt(call, i);
        EXPECT(value != nullptr && "print call argument wrapper has no value");
        if (i == 0) {
            m_driver.emitExpr(value);
        } else {
            emitPrintArg(value);
        }
    }
    m_ectx.append(")");
}

// ЕДИНАЯ эмиссия аргументов вызова (функции и метода): `a, b, c` + закрывающая ')'. Семейство
// многоточия (`... expr ...`/`...`) раскрыто (материализовано) СЕМАНТИКОЙ (semantic/ellipsis),
// поэтому кодоген видит обычный список аргументов - без логики заполнения.
void ExprEmitter::emitDefaultAccessorArg(const BoundArgument& arg, const CallExpr& call, std::uint32_t parameterIndex, std::string_view defaultScope) {
    if (!defaultScope.empty()) {
        m_ectx.append(defaultScope);
        m_ectx.append("::");
    }
    m_ectx.append(defaultAccessorName(arg.defaultDecl, parameterIndex));
    if (!call.resolvedTemplateArgs.empty()) {
        m_ectx.append("<");
        for (std::size_t i = 0; i < call.resolvedTemplateArgs.size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            auto cpp = m_driver.m_names.emitTypeName(call.resolvedTemplateArgs[i]);
            EXPECT(cpp.has_value() && "default accessor: template argument type must render");
            m_ectx.append(*cpp);
        }
        m_ectx.append(">");
    }
    m_ectx.append("()");
}

void ExprEmitter::emitCallArgValues(const CallExpr& call, std::string_view defaultScope) {
    const std::size_t n = ast::argumentCount(call);
    bool first = true;
    for (std::size_t i = 0; i < n; ++i) {
        const BoundArgument* record = ast::boundArgumentAt(call, i);
        if (record != nullptr && record->isDefault()) {
            if (!first) {
                m_ectx.append(", ");
            }
            first = false;
            emitDefaultAccessorArg(*record, call, static_cast<std::uint32_t>(i), defaultScope);
            continue;
        }
        const AstNodeBase* value = ast::argumentValueAt(call, i);
        EXPECT(value != nullptr && "call argument wrapper has no value");
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        if (nativeSharedParamType(call, i) != INVALID_TYPE_ID) {
            // Граница нативного вызова: `trust::Shared<T>` → `std::shared_ptr<T>` тем же
            // control block (`get_shared()`), без создания второго владельца.
            m_ectx.append("(");
            m_driver.emitExpr(value);
            m_ectx.append(").get_shared()");
        } else {
            m_driver.emitExpr(value);
        }
    }
}

void ExprEmitter::emitCallArgs(const CallExpr& call, std::string_view defaultScope) {
    emitCallArgValues(call, defaultScope);
    m_ectx.append(")");
}

void ExprEmitter::emitCallArgsWithCasts(const CallExpr& call, std::string_view defaultScope) {
    const std::size_t argc = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
    if (call.argCasts.size() == argc) {
        emitCastCallArgs(call, defaultScope);
        m_ectx.append(")");
    } else {
        emitCallArgs(call, defaultScope);
    }
}

void ExprEmitter::emitCommaSeparatedExprs(const std::vector<const AstNodeBase*>& values) {
    bool first = true;
    for (const AstNodeBase* value : values) {
        if (value == nullptr) {
            continue;
        }
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        m_driver.emitExpr(value);
    }
}

void ExprEmitter::emitIntrinsic(IntrinsicId id, const CallExpr& call) {
    // Требуемые заголовки - единый источник (реестр интринсиков, types/intrinsics.hpp).
    for (const auto h : intrinsicHeaders(id)) {
        m_driver.m_includes.recordRequiredInclude(h);
    }
    switch (id) {
    case IntrinsicId::kTrustAssert:
        m_driver.m_contract.emitRuntimeAssertCheck(call);
        return;
    case IntrinsicId::kTrustStackCheck:
        // trust_stack_check(N) -> trust::stack_check::check_overflow(N) (free >= N + reserve).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::check_overflow(");
            if (call.m_args && !call.m_args->empty()) {
                m_driver.emitExpr((*call.m_args)[0].get());
            }
            m_ectx.append(")");
        }
        return;
    case IntrinsicId::kTrustStackCheckLimit:
        // trust_stack_check() -> trust::stack_check::check_stack_limit() (free >= m_stack_limit + reserve).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::check_stack_limit()");
        }
        return;
    case IntrinsicId::kTrustStackCheckReserve:
        // trust_stack_check_set_reserve(N) -> trust::stack_check::set_reserve(N) (мин. резерв для всех функций).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::set_reserve(");
            if (call.m_args && !call.m_args->empty()) {
                m_driver.emitExpr((*call.m_args)[0].get());
            }
            m_ectx.append(")");
        }
        return;
    case IntrinsicId::kIif: {
        const AstNodeBase* cond = ast::argumentValueAt(call, 0);
        const AstNodeBase* thenNode = ast::argumentValueAt(call, 1);
        const AstNodeBase* elseNode = ast::argumentValueAt(call, 2);
        EXPECT(cond != nullptr && thenNode != nullptr && elseNode != nullptr && "iif intrinsic requires three arguments");
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        const auto emitBranch = [&](const AstNodeBase* node, TypeId castTarget) {
            if (castTarget == INVALID_TYPE_ID) {
                m_driver.emitExpr(node);
            } else if (isAnyType(castTarget, reg)) {
                m_driver.emitValueForTarget(node, castTarget);
            } else if (isTypeSetType(castTarget, reg)) {
                m_driver.emitValueForTarget(node, castTarget);
            } else {
                emitCastOperand(node, castTarget);
            }
        };
        const TypeId castThen = call.argCasts.size() > 1 ? call.argCasts[1] : INVALID_TYPE_ID;
        const TypeId castElse = call.argCasts.size() > 2 ? call.argCasts[2] : INVALID_TYPE_ID;
        m_ectx.append("(");
        m_driver.emitExpr(cond);
        m_ectx.append(" ? ");
        emitBranch(thenNode, castThen);
        m_ectx.append(" : ");
        emitBranch(elseNode, castElse);
        m_ectx.append(")");
        return;
    }
    case IntrinsicId::kSizeof:
    case IntrinsicId::kAlignof: {
        const bool align = id == IntrinsicId::kAlignof;
        m_ectx.append(align ? "alignof(" : "sizeof(");
        const AstNodeBase* value = ast::argumentValueAt(call, 0);
        if (value != nullptr) {
            const auto* ident = value->kind() == ParserToken::Kind::Ident ? value->as<IdentName>() : nullptr;
            const bool typeOperand = value->kind() == ParserToken::Kind::TypeName || (ident != nullptr && ident->isTypeName());
            if (typeOperand) {
                TypeId tid = INVALID_TYPE_ID;
                if (value->kind() == ParserToken::Kind::TypeName) {
                    const auto& it = static_cast<const IdentType&>(*value);
                    tid = it.resolvedState.isValid() ? it.resolvedState.getTypeId() : it.resolvedTypeId;
                } else {
                    tid = ident->resolvedTypeId;
                }
                if (auto cpp = m_driver.m_names.emitTypeName(tid)) {
                    m_ectx.append(*cpp);
                }
            } else {
                m_driver.emitExpr(value);
            }
        }
        m_ectx.append(")");
        return;
    }
    case IntrinsicId::kStackCheckCall:
    case IntrinsicId::kStackCheckSetReserve:
    case IntrinsicId::kStackCheckGetReserve:
    case IntrinsicId::kStackCheckGetLimit:
    case IntrinsicId::kStackCheckSetLimit:
        // Явные функции контроля стека: раскрытие — в handleStackCheckNative (единый список имён).
        handleStackCheckNative(call);
        return;
    case IntrinsicId::kSharedFromThis:
        m_ectx.append("this->shared_from_this()");
        return;
    case IntrinsicId::kWeakFromThis:
        m_ectx.append("this->weak_from_this()");
        return;
    case IntrinsicId::kCount:
        break;
    }
}

} // namespace trust
