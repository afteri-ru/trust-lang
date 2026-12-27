#pragma once

// ЕДИНОЕ определение проекции «материализованный type-state значения» из слота узла AST: владелец
// факта — `semantic` (единственный писатель), читатели — семантика (`ExprFacts::exprState`) и кодоген.
// Читается ТОЛЬКО материализованный факт: вывода типа здесь нет ([backend.no-reanalysis]). `QualType{}` (INVALID) — узел
// не является значением (тип-имя, набор типов, маркер, HIR-сахар).

#include "ast/nodes/expr_nodes.hpp"
#include "types/type_id.hpp"

namespace trust::ast {

/// Type-state значения, материализованный семантикой в слоте узла. Для лямбды-объявления
/// (`FuncDecl::isLambda`) тип строится функцией объявления (`ExprFacts::exprState`) — проекция
/// слотов его не возвращает.
[[nodiscard]] inline QualType materializedValueType(const AstNodeBase& node) noexcept {
    const ParserToken::Kind kind = node.kind();
    if (kind == ParserToken::Kind::Ident) {
        const auto& ident = *node.as<IdentName>();
        // Тип ЗНАЧЕНИЯ-ссылки в точке использования (материализует lookupOrError).
        if (ident.valueType.isValid()) {
            return ident.valueType;
        }
        // Тип-имя (`Color.RED`, `Cls.st()`): обозначаемый тип уже материализован в resolvedTypeId.
        return QualType::fromTypeId(ident.resolvedTypeId);
    }
    if (kind == ParserToken::Kind::CallExpr) {
        // Единственный носитель типа результата вызова: resultState (resultType — тип-цель
        // конструктора шаблона, зеркалируется в resultState при её установке).
        return node.as<CallExpr>()->resultState;
    }
    if (node.is<Parameter>()) {
        return node.as<Parameter>()->resultType;
    }
    if (node.is<Capture>()) {
        return node.as<Capture>()->resultType;
    }
    if (node.is<CallArgument>()) {
        return node.as<CallArgument>()->resultType;
    }
    if (node.is<ElementMember>()) {
        return node.as<ElementMember>()->resultType;
    }
    if (node.is<TypeInfoExpr>()) {
        return node.as<TypeInfoExpr>()->resultType;
    }
    if (node.is<ContextTypeValue>()) {
        return node.as<ContextTypeValue>()->resultType;
    }
    if (node.is<SystemRefExpr>()) {
        return node.as<SystemRefExpr>()->resultType;
    }
    if (node.is<SelfExpr>()) {
        return node.as<SelfExpr>()->resultType;
    }
    if (node.is<ArgRefExpr>()) {
        return node.as<ArgRefExpr>()->resultType;
    }
    if (kind == ParserToken::Kind::AwaitExpr) {
        return node.as<AwaitExpr>()->resultType;
    }
    if (kind == ParserToken::Kind::RangeExpr) {
        return node.as<RangeExpr>()->resultState;
    }
    if (kind == ParserToken::Kind::Filling) {
        // Замыкающее многоточие не является самостоятельным выражением: его тип — тип операнда.
        if (const auto* seq = node.as<Sequence>(); seq != nullptr && !seq->m_body.empty() && seq->m_body[0]) {
            return materializedValueType(*seq->m_body[0]);
        }
        return QualType{};
    }
    if (node.is<Binary>()) {
        return node.as<Binary>()->resultType;
    }
    if (is_literal_kind(kind)) {
        return node.as<Literal>()->typeState;
    }
    if (node.is<RefMakeExpr>()) {
        return node.as<RefMakeExpr>()->m_resultType;
    }
    if (node.is<RefTakeExpr>()) {
        return node.as<RefTakeExpr>()->m_resultType;
    }
    if (node.is<DictLiteralNode>()) {
        const auto& dl = *node.as<DictLiteralNode>();
        if (dl.kind() == ParserToken::Kind::ArrayInit && dl.arrayType.isValid()) {
            return dl.arrayType;
        }
        if (dl.tensorType.isValid()) {
            return dl.tensorType;
        }
        return dl.resultState;
    }
    if (node.is<VarDecl>()) {
        return node.as<VarDecl>()->inferredType;
    }
    return QualType{};
}

} // namespace trust::ast
