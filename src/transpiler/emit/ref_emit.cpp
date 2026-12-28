#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "analysis/runtime_checks.hpp"
#include "analysis/representation_operation_facts.hpp"
#include "target/representation_ops.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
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

/// Операнд перед суффиксной операцией (`.get()`): атомарные выражения не требуют
/// скобок (сохраняем канонический вид `trust::lock(x)`), составные (вложенный `*ref`, `&`) — требуют.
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
        // Адрес функции (указатель на функцию): `&<C++-имя объявления><targs>`. Имя берётся у
        // ОБЪЯВЛЕНИЯ (алиас ссылается на цель); операнд нормализован семантикой в `IdentName`
        // (явная форма `&:f<...>` — с сохранённым AST-списком аргументов).
        const auto* ident = (operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
        EXPECT(ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>() &&
               "function address requires an identifier resolving to a function declaration");
        const AstNodeBase* fnDecl = ident->resolvedDecl;
        EXPECT(fnDecl != nullptr && fnDecl->is<FuncDecl>() && "function address requires an identifier resolving to a function declaration");
        const TypeId staticOwner = ident->resolvedStaticOwner;
        const CallSelection selection = makeCallSelection(declarationIdOf(*fnDecl), INVALID_TYPE_ID,
                                                          staticOwner != INVALID_TYPE_ID ? qualifiedStaticAxes() : directFunctionAxes(), staticOwner);
        const CalleeProjection projection = projectCallee(selection);
        if (projection.cppName.empty()) {
            return;
        }
        if (n.m_overloadCast) {
            m_ectx.append("static_cast<");
            const auto ptrType = m_driver.m_names.emitTypeName(n.m_resultType.getTypeId());
            EXPECT(ptrType.has_value() && !ptrType->empty() && "overload address cast requires a renderable pointer result type");
            m_ectx.append(*ptrType);
            m_ectx.append(">(&");
        } else {
            m_ectx.append("&");
        }
        m_ectx.append(projection.cppName);
        const auto* fn = fnDecl->as<FuncDecl>();
        if (n.m_explicitTemplateArgs.has_value()) {
            if (!emitExplicitTemplateArgList(*n.m_explicitTemplateArgs, *fn)) {
                return;
            }
        } else if (!n.callResolution.templateArguments().empty()) {
            emitTemplateTypeArgList(n.callResolution.templateArguments());
        }
        if (n.m_overloadCast) {
            m_ectx.append(")");
        }
        return;
    }
    case ML::kReference:
        // заём (`T&`): ссылка привязывается прямо к объекту-операнду, без обёртки.
        m_driver.emitExpr(operand);
        return;
    case ML::kWeak: {
        // shared -> weak: `std::weak_ptr<...>(c_x)` (тип результата вычислен семантикой в m_resultType).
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
    // [representation.operation-catalog]: операция понижения имеет запись в нейтральном каталоге; C++-столбец обязан её реализовать.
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
    case TL::Direct:
    case TL::UniqueDirect:
        // ptr: `trust::checked_deref(p)`; вложенный `ptr<ptr<T>>` (`T**`): та же форма — перегрузка `checked_deref(T**)`
        // снимает один уровень и возвращает `T*`; unique (`std::unique_ptr`) — `checked_deref(u.get())`.
        EXPECT(check == RuntimeCheckKind::kDerefNull && "take lowering must require a nullptr check");
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::checked_deref(");
        if (n.m_lowering == TL::UniqueDirect) {
            emitPostfixOperand(n.m_body[0].get());
            m_ectx.append(".get())");
        } else {
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(")");
        }
        return;
    case TL::OptionalUnwrap: {
        // `*opt` — ПРОВЕРЕННОЕ снятие значения из `Optional<T>` (пусто → fail-closed исключение,
        // не UB); зеркало `std::optional::value()`. Read-only `*^opt`/const-цель → `const T&`
        // (`trust::as_const(op).value()`); иначе `(op).value()` даёт `T&`.
        m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
        const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const) || n.m_resultType.isConst();
        if (immutable) {
            m_driver.m_includes.recordRequiredInclude("#include <utility>");
            m_ectx.append("trust::as_const(");
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(").value()");
        } else {
            m_ectx.append("(");
            m_driver.emitExpr(n.m_body[0].get());
            m_ectx.append(").value()");
        }
        return;
    }
    case TL::UserOperator: {
        // Пользовательский operator*: форма выбрана СЕМАНТИКОЙ (`selection`), кодоген эмитит
        // explicit вызов единой функцией `emitUserOperatorCall`; приведение операнда — из
        // материализованных `argumentCasts` ([fact.owner]/[fact.single-derivation], как у бинарных/`[]`/`()` форм).
        EXPECT(isOperatorCall(ast::callSiteOf(n).axes()) && "user operator '*' requires a resolved form");
        EXPECT(ast::callSiteOf(n).callee().isValid() && "user operator '*' requires a callee DeclId ([call.single-entity-and-axes])");
        EXPECT(ast::callSiteOf(n).effectiveSignature() != INVALID_TYPE_ID && "user operator '*' dispatch requires a resolved signature");
        const auto* fd = m_ectx.m_services.readTypes().store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(n).effectiveSignature());
        EXPECT(fd != nullptr && "user operator '*' dispatch: resolved signature must be a function type");
        if (isMemberOperatorCall(ast::callSiteOf(n).selection())) {
            EXPECT(fd->paramTypes.empty() && "member operator '*' takes no parameter");
            const OperatorCallOperand args[] = {{n.m_body[0].get(), INVALID_TYPE_ID}};
            emitUserOperatorCall("*", ast::callSiteOf(n).selection(), args);
            return;
        }
        EXPECT(fd->paramTypes.size() == 1 && "free operator '*' must take one parameter");
        const std::span<const TypeId> casts = ast::callSiteOf(n).argumentCasts();
        const TypeId cast = (casts.size() == 1) ? casts[0] : INVALID_TYPE_ID;
        const OperatorCallOperand args[] = {{n.m_body[0].get(), cast}};
        emitUserOperatorCall("*", ast::callSiteOf(n).selection(), args);
        return;
    }
    case TL::SharedLocked: {
        // `*(trust::lock(ref))` / `*(trust::lock_const(ref))` (lock() проверяет null/истечение).
        // Read-only: явный `*^ref` ИЛИ константная цель (`const T*`/`const std::shared_ptr<T>`): m_resultType
        // несёт const-квалификатор pointee (проекция bit 26/привязки), поэтому выбираем lock_const.
        const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const) || n.m_resultType.isConst();
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append(immutable ? "*(trust::lock_const(" : "*(trust::lock(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append("))");
        return;
    }
    case TL::WeakUpgrade: {
        // `*w` — upgrade weak → владеющая shared: `trust::weak_upgrade(w)`.
        // Возвращает ссылку на ТОТ ЖЕ объект (идентичность сохранена), пусто — если weak истекла
        // (проверка — при последующем разыменовании результата).
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_ectx.append("trust::weak_upgrade(");
        emitPostfixOperand(n.m_body[0].get());
        m_ectx.append(")");
        return;
    }
    }
}

void ExprEmitter::visit_RefLockExpr(const Sequence& n) {
    // Захват блокировки ссылки (создаёт LOWERING для `with`): trust::lock(<ref>) / trust::lock_const(<ref>).
    // Операнд - единственный ребёнок (m_body[0]). Read-only (`trust::lock_const`) - синтетический
    // узел без Term, признак задаёт lowering атрибутом attr::Const (общий принцип).
    if (n.m_body.empty()) {
        FAULT("ref lock capture '*' has no operand");
        return;
    }
    m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
    const bool immutable = n.has_attr(m_ectx.m_services.attrs(), attr::Const);
    m_ectx.append(immutable ? "trust::lock_const(" : "trust::lock(");
    if (postfixOperandNeedsParens(*n.m_body[0])) {
        m_ectx.append("(");
    }
    m_driver.emitExpr(n.m_body[0].get());
    if (postfixOperandNeedsParens(*n.m_body[0])) {
        m_ectx.append(")");
    }
    m_ectx.append(")");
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
