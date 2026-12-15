// Единственный читатель/писатель type-state выражения в полях узлов AST.
#include "types/type_read.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/core/expr_facts.hpp"

#include "semantic/core/type_resolver.hpp"
#include "session/context.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/value_state.hpp"
#include "ast/token_type.hpp"
#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"

namespace trust {

ExprFacts::ExprFacts(Context& ctx, const TypeResolution& types)
: m_ctx(ctx)
, m_types(types) {
}

QualType ExprFacts::exprState(const AstNodeBase& node) const {
    // ЧТЕНИЕ МАТЕРИАЛИЗОВАННОГО ФАКТА: единая проекция слотов (ast::materializedValueType) —
    // тот же проектор использует кодоген. Здесь доводятся только случаи, требующие владельца
    // (семантика): неинтерпретированный литерал и лямбда-объявление.
    const ParserToken::Kind kind = node.kind();
    if (is_literal_kind(kind) && !node.as<Literal>()->typeState.isValid()) {
        // Литерал ещё не типизирован (объявление enum/variant анализируется до обхода детей):
        // тип детерминированно выводится из аннотации/текста — это НЕ fallback, а тот же
        // единый решатель, что и в typeLiteralNode.
        const auto& lit = *node.as<Literal>();
        const TypeReadModel& reg = m_ctx.types();
        if (lit.typeAnnotation) {
            return QualType::fromTypeId(annotatedLiteralType(lit, m_types.resolveTypeRef(*lit.typeAnnotation), reg).type).withInferred();
        }
        return QualType::fromTypeId(literalType(lit, reg)).withInferred();
    }
    if (node.is<FuncDecl>()) {
        const auto* fn = node.as<FuncDecl>();
        if (fn->isLambda()) {
            // Тип лямбды — материализованный факт `FuncDecl::inferredValueType` (писатель —
            // `VarTyper::typeLambdaNode`). Отсутствует (до типизации) — детерминированный вывод
            // объявления (buildLambdaValueType создаёт собственный scope типовых параметров).
            if (fn->inferredValueType.isValid()) {
                return fn->inferredValueType;
            }
            return QualType::fromTypeId(m_types.buildLambdaValueType(*fn)).withInferred();
        }
    }
    // Не-значения (тип-имена/наборы типов, маркеры, ErrorExpr-recovery, embed, HIR-сахар
    // RefLock/VarRef) не имеют type-state: INVALID — осознанный контракт, а не пропуск.
    return ast::materializedValueType(node);
}

TypeId ExprFacts::exprType(const AstNodeBase& node) const {
    // IDENTITY-only: единый контракт для всех узлов (в т.ч. Ident). Полное состояние - exprState.
    return exprState(node).getTypeId();
}

void ExprFacts::setExprType(AstNodeBase* node, TypeId id) {
    if (node != nullptr) {
        EXPECT(isUnqualifiedType(id) && "setExprType: expression type must not carry type-state flags; use setExprState");
        setExprState(node, QualType::fromTypeId(id));
    }
}

void ExprFacts::setExprState(AstNodeBase* node, QualType state) {
    if (node == nullptr) {
        return;
    }
    // ЕДИНСТВЕННАЯ точка записи type-state выражения: поле узла-носителя (см. exprState).
    const ParserToken::Kind kind = node->kind();
    if (kind == ParserToken::Kind::Ident) {
        node->as<IdentName>()->valueType = state;
        return;
    }
    if (kind == ParserToken::Kind::CallExpr) {
        node->as<CallExpr>()->resultState = state;
        return;
    }
    if (node->is<Parameter>()) {
        node->as<Parameter>()->resultType = state;
        return;
    }
    if (node->is<Capture>()) {
        node->as<Capture>()->resultType = state;
        return;
    }
    if (node->is<CallArgument>()) {
        node->as<CallArgument>()->resultType = state;
        return;
    }
    if (node->is<ElementMember>()) {
        node->as<ElementMember>()->resultType = state;
        return;
    }
    if (node->is<TypeInfoExpr>()) {
        node->as<TypeInfoExpr>()->resultType = state;
        return;
    }
    if (node->is<ContextTypeValue>()) {
        node->as<ContextTypeValue>()->resultType = state;
        return;
    }
    if (node->is<SystemRefExpr>()) {
        node->as<SystemRefExpr>()->resultType = state;
        return;
    }
    if (node->is<SelfExpr>()) {
        node->as<SelfExpr>()->resultType = state;
        return;
    }
    if (node->is<ArgRefExpr>()) {
        node->as<ArgRefExpr>()->resultType = state;
        return;
    }
    if (kind == ParserToken::Kind::AwaitExpr) {
        node->as<AwaitExpr>()->resultType = state;
        return;
    }
    if (kind == ParserToken::Kind::RangeExpr) {
        node->as<RangeExpr>()->resultState = state;
        return;
    }
    if (node->is<Binary>()) {
        node->as<Binary>()->resultType = state;
        return;
    }
    if (is_literal_kind(node->kind())) {
        node->as<Literal>()->typeState = state;
        return;
    }
    if (node->is<RefMakeExpr>()) {
        node->as<RefMakeExpr>()->m_resultType = state;
        return;
    }
    if (node->is<RefTakeExpr>()) {
        node->as<RefTakeExpr>()->m_resultType = state;
        return;
    }
    if (node->is<DictLiteralNode>()) {
        node->as<DictLiteralNode>()->resultState = state;
        return;
    }
    if (node->is<VarDecl>()) {
        node->as<VarDecl>()->inferredType = state;
        return;
    }
    if (node->is<FuncDecl>()) {
        EXPECT(node->as<FuncDecl>()->isLambda() && "setExprState: only a lambda FuncDecl carries an expression type");
        return; // тип лямбды выводится из объявления (exprState -> buildFuncType)
    }
    if (kind == ParserToken::Kind::Filling || kind == ParserToken::Kind::Ellipsis) {
        return; // тип выводится из операнда (exprState)
    }
    FAULT("setExprState: kind '{}' has no type-state storage", ParserToken::name(kind));
}

} // namespace trust
