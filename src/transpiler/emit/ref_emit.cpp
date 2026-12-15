#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "analysis/runtime_checks.hpp"
#include "analysis/representation_operation_facts.hpp"
#include "target/representation_ops.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <format>
#include <memory>

namespace trust {

namespace {

/// Операнд перед суффиксной операцией (`.lock()`, `.get()`): атомарные выражения не требуют
/// скобок (сохраняем канонический вид `*(x.lock())`), составные (вложенный `*ref`, `&`) — требуют.
bool postfixOperandNeedsParens(const AstNodeBase& node) {
    switch (node.kind()) {
    case ParserToken::Kind::Ident:
    case ParserToken::Kind::MemberAccess:
    case ParserToken::Kind::CallExpr:
    case ParserToken::Kind::ArrayAccess:
    case ParserToken::Kind::DictLiteral:
    case ParserToken::Kind::IntLiteral:
    case ParserToken::Kind::FloatLiteral:
    case ParserToken::Kind::StrChar:
    case ParserToken::Kind::RangeExpr:
    case ParserToken::Kind::RefLockExpr:
        return false;
    default:
        return true;
    }
}

} // namespace

void ExprEmitter::visit_RefMakeExpr(const RefMakeExpr& n) {
    // `& expr` - создание ссылки. Форму РЕШИЛ АНАЛИЗАТОР (`RefMakeExpr::m_lowering`); кодоген
    // переводит буквально. Операнд - m_body[0].
    if (n.m_body.empty()) {
        FAULT("operator '&' has no operand");
        return;
    }
    const AstNodeBase* operand = n.m_body[0].get();
    using ML = RefMakeExpr::MakeLowering;
    switch (n.m_lowering) {
    case ML::kFunctionPointer: {
        // Адрес функции (указатель на функцию): `&<C++-имя объявления>`. Имя берётся у
        // ОБЪЯВЛЕНИЯ (алиас ссылается на цель).
        const auto* ident = (operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
        EXPECT(ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>() &&
               "function address requires an identifier resolving to a function declaration");
        const auto* fn = ident->resolvedDecl->as<FuncDecl>();
        const std::string_view entity = (fn->as_text() != nullptr && !fn->as_text()->text().empty()) ? fn->as_text()->text() : requiredText(*ident);
        m_ectx.append("&");
        m_ectx.append(m_ectx.cppName(entity, CppEntityKind::kFunction));
        return;
    }
    case ML::kDependent:
        // dependent borrow (`T&`): ссылка привязывается прямо к объекту-операнду, без обёртки.
        m_driver.emitExpr(operand);
        return;
    case ML::kWeak: {
        // shared -> weak: `trust::Weak<...>(c_x)` (тип результата вычислен семантикой в m_resultType).
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        std::string cpp;
        if (auto nm = m_driver.m_names.emitTypeName(n.m_resultType.getTypeId())) {
            cpp = *nm;
        } else {
            cpp = m_driver.m_names.anyTypeName();
        }
        m_ectx.append(cpp + "(");
        m_driver.emitExpr(operand);
        m_ectx.append(")");
        return;
    }
    case ML::kUnset:
        EXPECT(false && "RefMakeExpr lowering must be materialized by semantics");
        return;
    }
}

void ExprEmitter::visit_RefTakeExpr(const RefTakeExpr& n) {
    // `*ref` / `*^ref` (take): разыменование ссылочного операнда - доступ к данным. Форму доступа
    // РЕШИЛ АНАЛИЗАТОР (`RefTakeExpr::m_lowering`, `typeRefExpr`); кодоген - буквальный перевод
    // (без обращения к таблице символов). Операнд - m_body[0]; read-only `*^` - attr::Const.
    if (n.m_body.empty()) {
        FAULT("operator '*' (take) has no operand");
        return;
    }
    using TL = RefTakeExpr::TakeLowering;
    // R63: операция понижения имеет запись в нейтральном каталоге; C++-столбец обязан её реализовать.
    const RepresentationOperation representationOp = representationOperationOf(n.m_lowering);
    EXPECT(cppRepresentationSupported(representationOp) && "C++ backend must realize every representation operation");
    // Единый предикат «нужна проверка nullptr» — analysis/runtime_checks.hpp; кодоген только
    // выбирает форму доступа по lowering, но не решает заново, есть ли проверка.
    const RuntimeCheckKind check = runtimeCheckOf(n);
    const auto emitPostfixOperand = [&](const AstNodeBase* operand) {
        const bool parens = postfixOperandNeedsParens(*operand);
        if (parens) {
            m_ectx.append("(");
        }
        m_driver.emitExpr(operand);
        if (parens) {
            m_ectx.append(")");
        }
    };
    switch (n.m_lowering) {
    case TL::StaticUnique:
        // trust::StaticUnique (inline-значение): `*u` -> `(u.get())`.
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append(".get())");
        return;
    case TL::UniqueDirect:
        // trust::Unique с deleter'ом: `trust::checked_deref(u.get())` (проверка nullptr).
        EXPECT(check == RuntimeCheckKind::kDerefNull && "take lowering must require a nullptr check");
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::checked_deref(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append(".get())");
        return;
    case TL::ReferenceDirect:
        // dependent ref (`T&`): данные = сам операнд (ссылка уже адресует объект), без wrapper'а.
        m_driver.emitExpr(n.m_body[0].get());
        return;
    case TL::OptionalUnwrap: {
        // `*opt` — ПРОВЕРЕННОЕ снятие значения из `Optional<T>` (пусто → fail-closed исключение,
        // не UB); зеркало `std::optional::value()`. Read-only `*^opt`/const-цель → `const T&`
        // (`std::as_const(op).value()`); иначе `(op).value()` даёт `T&`.
        m_driver.m_includes.recordRequiredInclude("#include <optional>");
        const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const) || n.m_resultType.isConst();
        if (immutable) {
            m_driver.m_includes.recordRequiredInclude("#include <utility>");
            m_ectx.append("std::as_const(");
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(").value()");
        } else {
            m_ectx.append("(");
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(").value()");
        }
        return;
    }
    case TL::Direct:
        // ptr: `trust::checked_deref(p)`; ptrptr (`T**`): та же форма — перегрузка `checked_deref(T**)`
        // снимает один уровень и возвращает `T*`.
        EXPECT(check == RuntimeCheckKind::kDerefNull && "take lowering must require a nullptr check");
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::checked_deref(");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(")");
        return;
    case TL::UserOperator: {
        // Пользовательский operator*: форма выбрана СЕМАНТИКОЙ (`resolvedOperator`), кодоген эмитит
        // explicit вызов единой функцией `emitUserOperatorCall`; приведение операнда — из
        // материализованных `argCasts` (R1/R2, как у бинарных/`[]`/`()` форм).
        EXPECT(n.resolvedOperator.form != OperatorForm::None && "user operator '*' requires a resolved form");
        EXPECT(n.resolvedOperator.signature != INVALID_TYPE_ID && "user operator '*' dispatch requires a resolved signature");
        const auto* fd = m_ectx.m_services.readTypes().store().getTypeDataAs<FunctionTypeData>(n.resolvedOperator.signature);
        EXPECT(fd != nullptr && "user operator '*' dispatch: resolved signature must be a function type");
        if (n.resolvedOperator.form == OperatorForm::Member) {
            EXPECT(fd->paramTypes.empty() && "member operator '*' takes no parameter");
            const OperatorCallOperand args[] = {{n.m_body[0].get(), INVALID_TYPE_ID}};
            emitUserOperatorCall("*", OperatorForm::Member, {}, args);
            return;
        }
        EXPECT(fd->paramTypes.size() == 1 && "free operator '*' must take one parameter");
        const TypeId cast = (n.argCasts.size() == 1) ? n.argCasts[0] : INVALID_TYPE_ID;
        const OperatorCallOperand args[] = {{n.m_body[0].get(), cast}};
        emitUserOperatorCall("*", OperatorForm::Free, n.resolvedOperator.namespacePath, args);
        return;
    }
    case TL::SharedLocked: {
        // `*(ref.lock())` / `*(ref.lock_const())` (lock() проверяет null/истечение).
        // Read-only: явный `*^ref` ИЛИ константная цель (`const T*`/`const Shared<T>`): m_resultType
        // несёт const-квалификатор pointee (проекция bit 26/привязки), поэтому выбираем lock_const.
        const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const) || n.m_resultType.isConst();
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("*(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append(immutable ? ".lock_const())" : ".lock())");
        return;
    }
    case TL::WeakUpgrade: {
        // `*w` — upgrade weak → владеющая shared: `trust::Shared<PoT>::from_shared_ptr(w.lock_shared())`.
        // Возвращает ссылку на ТОТ ЖЕ объект (идентичность сохранена), пусто — если weak истекла
        // (проверка — при последующем разыменовании результата).
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        std::string cpp;
        if (auto nm = m_driver.m_names.emitTypeName(n.m_resultType.getTypeId())) {
            cpp = *nm;
        } else {
            cpp = m_driver.m_names.anyTypeName();
        }
        m_ectx.append(cpp + "::from_shared_ptr(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append(".lock_shared())");
        return;
    }
    }
}

void ExprEmitter::visit_RefLockExpr(const Sequence& n) {
    // Захват блокировки ссылки (создаёт LOWERING для `with`): <ref>.lock() / <ref>.lock_const().
    // Операнд - единственный ребёнок (m_body[0]). Read-only (`.lock_const()`) - синтетический
    // узел без Term, признак задаёт lowering атрибутом attr::Const (общий принцип).
    if (n.m_body.empty()) {
        FAULT("ref lock capture '*' has no operand");
        return;
    }
    m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
    if (postfixOperandNeedsParens(*n.m_body[0])) {
        m_ectx.append("(");
    }
    m_driver.emitExpr(n.m_body[0].get());
    if (postfixOperandNeedsParens(*n.m_body[0])) {
        m_ectx.append(")");
    }
    const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const);
    m_ectx.append(immutable ? ".lock_const()" : ".lock()");
}

void ExprEmitter::visit_RefLockDeref(const Sequence& n) {
    // Разыменование удерживаемого Locker-темпа (создаёт LOWERING для `with`): *<temp>.
    // Операнд - единственный ребёнок (m_body[0] - имя Locker-темпа).
    if (n.m_body.empty()) {
        FAULT("ref lock deref '*' has no operand");
        return;
    }
    m_ectx.append("*");
    m_driver.emitExpr(n.m_body[0].get());
}

// Многоточие не должно доходить до кодогенерации: семейство `...`/`... expr ...` раскрывает
// (МАТЕРИАЛИЗУЕТ) семантика (semantic/ellipsis), а нераскрытые случаи диагностирует её пост-проход
// (reportUnresolvedEllipsis). Сюда узел может попасть только при нарушении инварианта.
void ExprEmitter::visit_Ellipsis(const Sequence& n) {
    (void)n;
    FAULT("visit_Ellipsis: ellipsis was not expanded by semantic analysis (codegen expects a materialized list)");
}

// `... expr ...` (FILLING) - то же самое: раскрывается семантикой (semantic/ellipsis).
void ExprEmitter::visit_Filling(const Sequence& n) {
    (void)n;
    FAULT("visit_Filling: FILLING was not expanded by semantic analysis (codegen expects a materialized list)");
}

} // namespace trust
