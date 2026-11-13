// ExprEmitter: Вызов функции/метода: аргументы, шаблонные аргументы, format-строки, интринсики.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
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

} // namespace

/// Параметр объявления-каллера по ПОЗИЦИИ (AST-проекция): nullptr — callee не свободная функция/нет
/// такой позиции. `resolvedDecl` указывает на выбранную перегрузку (синонимы нормализуются на цель),
/// поэтому узел параметра принадлежит тому же HIR, что и записи факта представления.
[[nodiscard]] const ArgNode* calleeParameterAt(const CallExpr& call, std::size_t position) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return nullptr;
    }
    const IdentName& callee = *call.m_callee->as<IdentName>();
    const AstNodeBase* decl = callee.resolvedDecl;
    if (decl == nullptr || !decl->is<FuncDecl>()) {
        return nullptr;
    }
    const FuncDecl& fn = *decl->as<FuncDecl>();
    if (!fn.m_params || position >= fn.m_params->size()) {
        return nullptr;
    }
    const AstNodePtr& param = (*fn.m_params)[position];
    return param != nullptr && param->is<ArgNode>() ? param->as<ArgNode>() : nullptr;
}

/// Вызов `callee(args)` с опциональной защитой стека: `(guard(), callee(args))`.
/// Аргументы — значения без приведений (`emitCallArgValues`).
void ExprEmitter::emitGuardedCall(const std::optional<std::string>& guard, std::string_view callee, const CallExpr& n) {
    StackGuardScope guardScope(m_ectx, guard);
    m_ectx.append(callee);
    m_ectx.append("(");
    emitCallArgValues(n);
    m_ectx.append(")");
}

void ExprEmitter::emitCastCallArgs(const CallExpr& call) {
    const size_t n = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args ? call.m_args->size() : 0);
    // Решение о приведении принято СЕМАНТИКОЙ и записано на узле: эмиттер не пересчитывает
    // его из FunctionTypeData (иначе C++ мог бы выбрать другую перегрузку, чем анализатор).
    EXPECT(call.argCasts.size() == n && "operator dispatch: semantic must materialize argument casts");
    for (size_t i = 0; i < n; ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        const AstNodeBase* arg = nullptr;
        if (call.boundArgs.has_value()) {
            arg = (*call.boundArgs)[i];
        } else {
            const auto& node = (*call.m_args)[i];
            EXPECT(node != nullptr && "operator () dispatch: missing argument");
            if (node->kind() == ParserToken::Kind::ArgNode) {
                const auto& an = static_cast<const ArgNode&>(*node);
                EXPECT(an.m_value != nullptr && "operator () dispatch: argument wrapper has no value");
                arg = an.m_value.get();
            } else {
                arg = node.get();
            }
        }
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
            if (const ArgNode* parameter = calleeParameterAt(call, i)) {
                target = m_ectx.representationOf(parameter);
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
    if (n.m_callee && (n.m_callee->kind() == ParserToken::Kind::StrWide || n.m_callee->kind() == ParserToken::Kind::StrChar)) {
        emitFormatCall(n);
        return;
    }
    // Рантайм-функции (print/assert): заголовки и C++-имя по callee (источник-имя или C++-имя).
    // C++-имя печатается из реестра (`runtimeSymbolName`), trust-имя не манглируется.
    std::optional<RuntimeSymbolId> runtimeSymbol;
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        runtimeSymbol = findRuntimeSymbolByName(requiredText(*n.m_callee));
        if (runtimeSymbol) {
            m_driver.m_type.recordRuntimeSymbolHeaders(*runtimeSymbol);
        }
    }
    // Контроль переполнения стека: если callee - защищаемая функция (@[stack_check]*), оборачиваем
    // вызов в comma-выражение `(check(), call)`, чтобы вставка работала и в выражении, и в statement.
    const std::optional<std::string> guard = stackCheckExpr(n);
    if (guard) {
        m_driver.m_type.recordRequiredInclude("@trust/stack_check.hpp");
    }
    // Перегруженный оператор `()` (member): `(obj)(static_cast<...>(args...))`. Выбор сделан
    // семантикой; C++ не должен разрешать набор повторно.
    if (n.resolvedOperatorSignature != INVALID_TYPE_ID) {
        StackGuardScope guardScope(m_ectx, guard);
        m_ectx.append("(");
        m_driver.emitExpr(n.m_callee.get());
        m_ectx.append(")(");
        emitCastCallArgs(n);
        m_ectx.append(")");
        return;
    }
    // Конструктор НАТИВНОГО шаблона-типа (`Iterator<T>(...)`): callee - абстрактный native-шаблон,
    // а n.resultType - конкретная инстанциация (Iterator<Int32>). Эмитим C++-имя инстанциации
    // (trust::Iterator<int32_t>) + on-use инклуд; без манглинга `c_Iterator`.
    TypeId calleeType = INVALID_TYPE_ID;
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        calleeType = n.m_callee->as<IdentName>()->resolvedTypeId;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType == INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType)) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen,
                                 "constructor of native template '{}' requires an explicit target type (e.g. 'it : Iterator<Int32> := {}(...);')",
                                 requiredText(*n.m_callee), requiredText(*n.m_callee));
        return;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType != INVALID_TYPE_ID) {
        if (m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType) &&
            !m_ectx.m_services.readTypes().store().isNativeTemplateType(n.resultType)) {
            m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen,
                                     "constructor of native template '{}' must produce a native template instance, got '{}'", requiredText(*n.m_callee),
                                     m_ectx.m_services.readTypes().printer().typeNameOf(n.resultType));
            return;
        }
        if (m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType) &&
            m_ectx.m_services.readTypes().store().isNativeTemplateType(n.resultType)) {
            auto cpp = m_driver.m_type.emitTypeName(getUnqualifiedType(n.resultType));
            if (cpp && !cpp->empty()) {
                m_driver.m_type.recordUsedType(n.resultType);
                emitGuardedCall(guard, *cpp, n);
                return;
            }
        }
    }
    // Конструктор НАТИВНОГО класса: `MyStr(...)` - callee - имя класса, зарегистрированного как
    // нативный класс (ClassDecl, Group::kNativeClass). Эмитим нативное C++-имя `std::string(...)`
    // (без мэнглинга `c_MyStr`, т.к. C++-struct НЕ генерируется) + инклуд класса on-use.
    if (calleeType != INVALID_TYPE_ID) {
        if (m_ectx.m_services.readTypes().store().isNativeClassType(calleeType)) {
            const std::string_view cpp = m_ectx.cppFactsView().declaredCppName(calleeType);
            if (!cpp.empty()) {
                m_driver.m_type.recordUsedType(calleeType); // инклуд @[include] on-use
                emitGuardedCall(guard, cpp, n);
                return;
            }
        }
    }
    // Конструктор пользовательского record-шаблона (`Box(...)`): семантика записала инстанциацию
    // в `CallExpr::resultType` (по типу-цели объявления/присваивания) → эмитим `c_Box<int32_t>(args)`
    // (в т.ч. ПУСТОЙ список). Без типа-цели - обычный путь (CTAD `c_Box(5)` для непустых).
    if (n.resultType != INVALID_TYPE_ID) {
        auto cpp = m_driver.m_type.emitTypeName(getUnqualifiedType(n.resultType));
        if (cpp && !cpp->empty()) {
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Конструктор по ВТОРОМУ имени типа (`:A ::- T;` → `A(...)`): собственного C++-типа у алиаса
    // нет, поэтому имя берётся из РАЗРЕШЁННОГО типа, а не из spelling callee (`c_A` не существует).
    if (n.resultType == INVALID_TYPE_ID && calleeType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().fieldsOf(calleeType) != nullptr) {
        auto cpp = m_driver.m_type.emitTypeName(getUnqualifiedType(calleeType));
        if (cpp && !cpp->empty()) {
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Вызов свободной функции: имя НЕ манглируется — конкретную C++-перегрузку различает C++-ABI,
    // а ВЫБОР перегрузки фиксируют приведения аргументов к её сигнатуре (иначе литералы/конверсии
    // дали бы другую перегрузку). Прямой вызов свободной системной функции (`__eq__(a,b)`): эмитится
    // как C++-оператор (`operator==(a,b)`), а не как несуществующая C++-функция `__eq__`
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
    // Имя callee: базовое C++-имя (emitExpr); нативные имена (символ фиксирован внешней
    // библиотекой) не манглируются. Trust-имя, квалифицированное namespace-контейнером (`ns::f`),
    // эмитится через `cppName` (`ns::f`), а не nameToCpp по всему тексту (иначе `::` попал бы в один сегмент).
    if (calleeIsIdent && !nativeCall && !nativeAlias && calleeType == INVALID_TYPE_ID && utils::isQualifiedName(requiredText(*n.m_callee))) {
        m_ectx.append(m_ectx.cppName(requiredText(*n.m_callee), CppEntityKind::kFunction));
    } else if (runtimeSymbol) {
        // C++-имя рантайм-символа — из единого реестра; суффикс/манглинг не применяются.
        m_ectx.append(runtimeSymbolName(*runtimeSymbol));
    } else {
        m_driver.emitExpr(n.m_callee.get());
    }
    // Generic Trust-функция: явные типовые аргументы (native-import оставляем на C++ deduction).
    if (calleeIsIdent && !nativeAlias && !n.resolvedTemplateArgs.empty()) {
        m_ectx.append("<");
        for (size_t i = 0; i < n.resolvedTemplateArgs.size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            const TypeId tid = n.resolvedTemplateArgs[i];
            auto cpp = m_driver.m_type.emitTypeName(tid);
            if (!cpp) {
                m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for template argument");
                return;
            }
            m_ectx.append(*cpp);
        }
        m_ectx.append(">");
    }
    m_ectx.append("(");
    // Нативный generic-import оставлен на C++ deduction (приведения не эмитятся); у прочих вызовов
    // выбор перегрузки фиксируют приведения аргументов к объявленным типам (C++-имена не манглируются).
    if (nativeCall && !(n.resolvedNativeOverload && n.resolvedSignature != INVALID_TYPE_ID)) {
        emitCallArgs(n);
    } else {
        emitCallArgsWithCasts(n);
    }
}

// Строка-формат `"{}"(args)` / `'{}'(args)` → `std::format(fmt, args...)`. Ширина строки
// задаётся Kind callee: StrWide → L"…" (std::format<wchar_t>), StrChar → "…". Требуется
// #include <format> в генерируемом C++ (записываем через recordRequiredInclude).
void ExprEmitter::emitFormatCall(const CallExpr& n) {
    m_driver.m_type.recordRequiredInclude("#include <format>");
    m_ectx.append("std::format(");
    m_driver.emitExpr(n.m_callee.get());
    if (n.m_args) {
        for (const auto& arg : *n.m_args) {
            m_ectx.append(", ");
            m_driver.emitExpr(arg.get());
        }
    }
    m_ectx.append(")");
}

// ЕДИНАЯ эмиссия аргументов вызова (функции и метода): `a, b, c` + закрывающая ')'. Семейство
// многоточия (`... expr ...`/`...`) раскрыто (материализовано) СЕМАНТИКОЙ (semantic/ellipsis),
// поэтому кодоген видит обычный список аргументов - без логики заполнения.
void ExprEmitter::emitCallArgValues(const CallExpr& call) {
    std::vector<const AstNodeBase*> values;
    if (call.boundArgs.has_value()) {
        values.assign(call.boundArgs->begin(), call.boundArgs->end());
    } else if (call.m_args) {
        values.reserve(call.m_args->size());
        for (const auto& arg : *call.m_args) {
            if (!arg) {
                continue;
            }
            if (arg->kind() == ParserToken::Kind::ArgNode) {
                const auto& an = static_cast<const ArgNode&>(*arg);
                EXPECT(an.m_value != nullptr && "call argument wrapper has no value");
                values.push_back(an.m_value.get());
            } else {
                values.push_back(arg.get());
            }
        }
    }
    emitCommaSeparatedExprs(values);
}

void ExprEmitter::emitCallArgs(const CallExpr& call) {
    emitCallArgValues(call);
    m_ectx.append(")");
}

void ExprEmitter::emitCallArgsWithCasts(const CallExpr& call) {
    const std::size_t argc = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
    if (call.argCasts.size() == argc) {
        emitCastCallArgs(call);
        m_ectx.append(")");
    } else {
        emitCallArgs(call);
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
        m_driver.m_type.recordRequiredInclude(h);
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
    case IntrinsicId::kStackCheckCall:
    case IntrinsicId::kStackCheckSetReserve:
    case IntrinsicId::kStackCheckGetReserve:
    case IntrinsicId::kStackCheckGetLimit:
    case IntrinsicId::kStackCheckSetLimit:
        // Явные функции контроля стека: раскрытие — в handleStackCheckNative (единый список имён).
        handleStackCheckNative(call);
        return;
    case IntrinsicId::kCount:
        break;
    }
}

} // namespace trust
