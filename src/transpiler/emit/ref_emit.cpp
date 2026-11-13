#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "analysis/runtime_checks.hpp"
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

void ExprEmitter::visit_RefMakeExpr(const RefMakeExpr& n) {
    // `& expr` - создание ссылки. Форму РЕШИЛ АНАЛИЗАТОР (`RefMakeExpr::m_lowering`); кодоген
    // переводит буквально. Операнд - m_body[0].
    if (n.m_body.empty()) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "operator '&' has no operand");
        return;
    }
    const AstNodeBase* operand = n.m_body[0].get();
    // Адрес функции (указатель на функцию): `&<C++-имя объявления>`. Имя берётся у ОБЪЯВЛЕНИЯ
    // (алиас ссылается на цель).
    const TypeId resultType = n.m_resultType.getTypeId();
    if (resultType != INVALID_TYPE_ID && typeRefOf(resultType) == RefType::kPtr &&
        m_ectx.m_services.readTypes().store().getTypeDataAs<FunctionTypeData>(resultType) != nullptr) {
        const auto* ident = (operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
        EXPECT(ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>() &&
               "function address requires an identifier resolving to a function declaration");
        const auto* fn = ident->resolvedDecl->as<FuncDecl>();
        const std::string_view entity = (fn->as_text() != nullptr && !fn->as_text()->text().empty()) ? fn->as_text()->text() : requiredText(*ident);
        m_ectx.append("&");
        m_ectx.append(m_ectx.cppName(entity, CppEntityKind::kFunction));
        return;
    }
    // shared -> weak: `trust::Weak<...>(c_x)` (тип результата вычислен семантикой в m_resultType).
    m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
    std::string cpp;
    if (auto nm = m_driver.m_type.emitTypeName(n.m_resultType.getTypeId())) {
        cpp = *nm;
    } else {
        cpp = m_driver.m_type.anyTypeName();
    }
    m_ectx.append(cpp + "(");
    m_driver.emitExpr(operand);
    m_ectx.append(")");
}

void ExprEmitter::visit_RefTakeExpr(const RefTakeExpr& n) {
    // `*ref` / `*^ref` (take): разыменование ссылочного операнда - доступ к данным. Форму доступа
    // РЕШИЛ АНАЛИЗАТОР (`RefTakeExpr::m_lowering`, `typeRefExpr`); кодоген - буквальный перевод
    // (без обращения к таблице символов). Операнд - m_body[0]; read-only `*^` - attr::ReadOnly.
    if (n.m_body.empty()) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "operator '*' (take) has no operand");
        return;
    }
    using TL = RefTakeExpr::TakeLowering;
    // Единый предикат «нужна проверка nullptr» — analysis/runtime_checks.hpp; кодоген только
    // выбирает форму доступа по lowering, но не решает заново, есть ли проверка.
    const RuntimeCheckKind check = runtimeCheckOf(n);
    switch (n.m_lowering) {
    case TL::StaticUnique:
        // trust::StaticUnique (inline-значение): `*u` -> `(u.get())`.
        m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("(");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(".get())");
        return;
    case TL::UniqueDirect:
        // trust::Unique с deleter'ом: `trust::checked_deref(u.get())` (проверка nullptr).
        EXPECT(check == RuntimeCheckKind::kDerefNull && "take lowering must require a nullptr check");
        m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::checked_deref(");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(".get())");
        return;
    case TL::Direct:
        // ptr: `trust::checked_deref(p)`.
        EXPECT(check == RuntimeCheckKind::kDerefNull && "take lowering must require a nullptr check");
        m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::checked_deref(");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(")");
        return;
    case TL::UserOperator: {
        // Пользовательский operator*: member/перегруженный — explicit вызов с приведением;
        // СВОБОДНЫЙ оператор модуля — квалифицированный вызов в trust-namespace
        // (`<ns>::operator*`), иначе краткий `(*operand)`.
        if (n.resolvedOperatorIsMember) {
            EXPECT(n.resolvedOperatorSignature != INVALID_TYPE_ID && "member operator '*' dispatch requires a resolved signature");
            m_ectx.append("((");
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(").operator*()");
            return;
        }
        if (n.resolvedOperatorIsFree) {
            const std::string opName = m_ectx.operatorCppName("*", n.resolvedOperatorNamespace);
            m_ectx.append("(" + opName + "(");
            if (n.resolvedOperatorSignature != INVALID_TYPE_ID) {
                const auto* fd = m_ectx.m_services.readTypes().store().getTypeDataAs<FunctionTypeData>(n.resolvedOperatorSignature);
                EXPECT(fd != nullptr && !fd->paramTypes.empty() && "free operator '*' dispatch: expected one parameter");
                emitCastOperand(n.m_body[0].get(), fd->paramTypes[0]);
            } else {
                m_driver.emitExpr(n.m_body[0].get());
            }
            m_ectx.append("))");
            return;
        }
        if (n.resolvedOperatorSignature != INVALID_TYPE_ID) {
            const auto* fd = m_ectx.m_services.readTypes().store().getTypeDataAs<FunctionTypeData>(n.resolvedOperatorSignature);
            EXPECT(fd != nullptr && !fd->paramTypes.empty() && "free operator '*' dispatch: expected one parameter");
            m_ectx.append("(operator*(");
            emitCastOperand(n.m_body[0].get(), fd->paramTypes[0]);
            m_ectx.append("))");
            return;
        }
        // Пользовательский operator*: одиночная сигнатура - краткий `(*operand)`; C++ связывает
        // единственный объявленный member/free operator*.
        m_ectx.append("(*");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(")");
        return;
    }
    case TL::SharedLocked: {
        // `*(ref.lock())` / `*(ref.lock_const())` (lock() проверяет null/истечение).
        const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::ReadOnly);
        m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("*(");
        m_driver.emitExpr(n.m_body[0].get());
        m_ectx.append(immutable ? ".lock_const()" : ".lock()");
        m_ectx.append(")");
        return;
    }
    }
}

void ExprEmitter::visit_RefLockExpr(const Sequence& n) {
    // Захват блокировки ссылки (создаёт LOWERING для `with`): <ref>.lock() / <ref>.lock_const().
    // Операнд - единственный ребёнок (m_body[0]). Read-only (`.lock_const()`) - синтетический
    // узел без Term, признак задаёт lowering атрибутом attr::ReadOnly (общий принцип).
    if (n.m_body.empty()) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "ref lock capture '*' has no operand");
        return;
    }
    m_driver.m_type.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
    m_driver.emitExpr(n.m_body[0].get());
    const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::ReadOnly);
    m_ectx.append(immutable ? ".lock_const()" : ".lock()");
}

void ExprEmitter::visit_RefLockDeref(const Sequence& n) {
    // Разыменование удерживаемого Locker-темпа (создаёт LOWERING для `with`): *<temp>.
    // Операнд - единственный ребёнок (m_body[0] - имя Locker-темпа).
    if (n.m_body.empty()) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "ref lock deref '*' has no operand");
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
