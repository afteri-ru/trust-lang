#include "types/type_read.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/expr_typer.hpp"
#include "semantic/typer/binary_typer.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/typer/var_typer.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/method_call_typer.hpp"
#include "semantic/typer/ref_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/verify/format_check.hpp"
#include "semantic/solver.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "semantic/ref/ref_kind.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace trust {

ExprTyper::ExprTyper(AnalysisContext& actx, NameResolutionPass& core)
: TyperBase(actx, core)
, m_container(std::make_unique<ContainerTyper>(actx, core))
, m_var(std::make_unique<VarTyper>(actx, core, *m_container))
, m_call(std::make_unique<CallTyper>(actx, core, *m_container))
, m_method_call(std::make_unique<MethodCallTyper>(actx, core, *m_container, *m_call))
, m_ref(std::make_unique<RefTyper>(actx, core))
, m_binary(std::make_unique<BinaryTyper>(actx, core, *m_container)) {
}

ExprTyper::~ExprTyper() = default;

void ExprTyper::checkAssignmentType(const AstNodeBase* valueNode, TypeId sourceType, TypeId targetType, std::string_view targetName) {
    checkAssignmentNarrowing(valueNode, sourceType, targetType, targetName);
}

void ExprTyper::analyzeDictLiteral(Sequence& dict_node) {
    m_container->analyzeDictLiteral(dict_node);
}
void ExprTyper::analyzeArrayInit(DictLiteralNode& node) {
    m_container->analyzeArrayInit(node);
}
void ExprTyper::analyzeTensorInit(DictLiteralNode& node, TypeId target) {
    m_container->analyzeTensorInit(node, target);
}
TypeId ExprTyper::resolveUnionType(const std::vector<TypeId>& types, ScalarWidthPolicy policy, const AstNodeBase* literal) const {
    return m_container->resolveUnionType(types, policy, literal);
}
void ExprTyper::analyzeRangeExpr(RangeExpr& range_node) {
    m_container->analyzeRangeExpr(range_node);
}
void ExprTyper::coerceArrayInitToTarget(DictLiteralNode& node, TypeId targetType) {
    m_container->coerceArrayInitToTarget(node, targetType);
}
void ExprTyper::materializeArrayLiteralForTarget(DictLiteralNode& node, TypeId targetType) {
    m_container->coerceArrayInitToTarget(node, targetType);
}
int64_t ExprTyper::dictSizeOf(const AstNodeBase* obj) const {
    return m_container->dictSizeOf(obj);
}
QualType ExprTyper::dictElementType(const AstNodeBase* valueNode) const {
    return m_container->dictElementType(valueNode);
}
std::vector<QualType> ExprTyper::dictElementTypes(const AstNodeBase* src) const {
    return m_container->dictElementTypes(src);
}
TypeId ExprTyper::naturalRuntimeType(TypeId nominal) const {
    return m_container->naturalRuntimeType(nominal);
}
TypeId ExprTyper::dictFieldTypeOf(const Binary& access) const {
    return m_container->dictFieldTypeOf(access);
}

void ExprTyper::typeMethodCall(Binary& n) {
    // ОТДЕЛЬНЫЙ вход типизатора (мимо `typeExpr`): member-call приходит из `AccessResolver`
    // напрямую. Ожидаемый тип потребляется здесь ОДИН раз на узел; маршрутизация MemberAccess
    // через `typeExpr` сняла бы цель раньше и потеряла её для method-типера (R1).
    const std::optional<TypeId> expected = m_actx.state().takeExpectedType(&n);
    m_method_call->typeMethodCall(n, expected.value_or(INVALID_TYPE_ID));
}

void ExprTyper::typeExplicitInstanceCall(CallExpr& call, const AstNodeBase* receiverNode, TypeId receiverType, const MethodRef& methodInfo,
                                         TypeId expectedReturn) {
    m_method_call->typeExplicitInstanceCall(call, receiverNode, receiverType, methodInfo, expectedReturn);
}

void ExprTyper::typeImplicitMemberCall(CallExpr& call, TypeId owner, const MethodRef& methodInfo, TypeId expectedReturn) {
    m_method_call->typeImplicitMemberCall(call, owner, methodInfo, expectedReturn);
}

// Семейства обрабатываются профильными типизаторами (Var/Call/MethodCall/Container/Binary/Ref).
void ExprTyper::typeExpr(AstNodeBase* node) {
    if (!node) {
        return;
    }
    // Целевой (ожидаемый) тип зарегистрирован родителем (аннотация/`return`) ДО обхода этого
    // выражения; потребляется один раз и используется только там, где типизатор умеет его учесть.
    const std::optional<TypeId> expected = m_actx.state().takeExpectedType(node);
    const TypeId expectedReturn = expected.value_or(INVALID_TYPE_ID);
    if (node->kind() == ParserToken::Kind::Filling) {
        typeFillingNode(static_cast<Sequence&>(*node));
        return;
    }
    if (node->kind() == ParserToken::Kind::TypeSet) {
        if (!m_actx.types().isResolvedTypeSetNode(*node)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeSetAsValue, node->range());
        }
        return;
    }
    if (is_binary_expr_kind(node->kind())) {
        m_binary->typeBinaryNode(static_cast<Binary&>(*node));
        return;
    }
    if (node->is<FuncDecl>()) {
        m_var->typeLambdaNode(*node->as<FuncDecl>());
        return;
    }
    if (node->is<VarDecl>()) {
        m_var->typeVarDeclNode(*node->as<VarDecl>());
        return;
    }
    if (is_literal_kind(node->kind())) {
        typeLiteralNode(*node->as<Literal>());
        return;
    }
    if (node->is<CallExpr>()) {
        m_call->typeCallNode(*node->as<CallExpr>(), expectedReturn);
        return;
    }
    if (node->is<AwaitExpr>()) {
        typeAwaitNode(*node->as<AwaitExpr>());
        return;
    }
    // Ссылочные выражения (address-of/borrow, take, нативные операторы) - отдельная зона
    // ответственности, реализована в ref_typer.cpp (RefTyper::typeRefExpr).
    if (node->is<RefMakeExpr>() || node->is<RefTakeExpr>()) {
        m_ref->typeRefExpr(node, expectedReturn);
    }
}

namespace {

void reportLiteralAnnotProblem(trust::Context& ctx, const Literal& lit, std::optional<TypeId> ann, const TypeReadModel& reg, LiteralAnnotProblem problem) {
    switch (problem) {
    case LiteralAnnotProblem::UnknownType:
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeAnnotation, lit.typeAnnotation->range(), requiredText(*lit.typeAnnotation));
        break;
    case LiteralAnnotProblem::RationalExpected:
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticRational, lit.range(), reg.printer().typeNameOf(reg.store().desugaredTypeId(*ann)));
        break;
    case LiteralAnnotProblem::BoolNot01:
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticBooleanLiteral, lit.range(), lit.text());
        break;
    case LiteralAnnotProblem::IntOverflow:
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticIntegerLiteral, lit.range(), lit.text(),
                               reg.printer().typeNameOf(reg.store().desugaredTypeId(*ann)));
        break;
    case LiteralAnnotProblem::NonNumeric:
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticCannotAnnotate, lit.range(), reg.printer().typeNameOf(reg.store().desugaredTypeId(*ann)));
        break;
    case LiteralAnnotProblem::None:
        break;
    }
}

} // namespace

// Типизация `... expr ...` (Filling) как элемента списка: тип = тип операнда (нужен для
// вывода элементного типа массива). Расширение списка/capacity - в analyzeArrayInit/
// analyzeCallFilling; самостоятельным выражением FILLING не является.
void ExprTyper::typeAwaitNode(AwaitExpr& node) {
    // Guard «await только в @[coroutine@]» и «операнд обязателен» — у драйвера (name_resolution).
    if (!node.m_value) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAwaitOperand, node.range());
        return;
    }
    const FuncDecl* fn = m_actx.namespaces().currentFunc();
    if (fn == nullptr || !fn->has_attr(m_actx.ctx().attrs(), attr::Coroutine)) {
        return;
    }
    TypeSystem& reg = m_actx.registry();
    const TypeId operand = m_actx.facts().exprType(*node.m_value);
    if (operand == INVALID_TYPE_ID) {
        return; // ошибка операнда уже диагностирована
    }
    const TypeId awaited = reg.awaitedTypeOf(operand);
    if (awaited == INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCo, node.range(), m_actx.ctx().readTypes().printer().typeNameOf(operand));
        return;
    }
    m_actx.facts().setExprType(&node, awaited);
    node.m_moveOperand = reg.isCoroutineFrameType(operand);
}

void ExprTyper::typeFillingNode(Sequence& f) {
    if (!f.m_body.empty() && f.m_body[0]) {
        const QualType t = m_actx.facts().exprState(*f.m_body[0]);
        if (t.isValid()) {
            m_actx.facts().setExprState(&f, t);
        }
    }
}

// Типизация литерала: постфиксная аннотация `literal :Type` либо вывод по виду/тексту.
void ExprTyper::typeLiteralNode(Literal& lit) {
    const TypeReadModel& reg = m_actx.registry();
    // Литерал: тип задаёт постфиксная аннотация `literal :Type` (0 :Bool, 5 :Rational,
    // 5 :BigInteger, 256 :Int16, 1.5 :Float32; RationalLiteral `num\den` - только :Rational)
    // либо выводится по виду/тексту (literalType). Единые правила и единственный репортёр
    // ошибок - annotatedLiteralType / reportLiteralAnnotProblem.
    if (lit.typeAnnotation) {
        const auto ann = m_actx.types().resolveTypeRef(*lit.typeAnnotation);
        const LiteralAnnotResult r = annotatedLiteralType(lit, ann, reg);
        if (r.problem == LiteralAnnotProblem::None) {
            lit.typeState = QualType::fromTypeId(r.type).withInferred();
            m_actx.facts().setExprState(&lit, lit.typeState);
        } else {
            // Единственный репортёр невалидной аннотации (typeExpr - авторитетный проход);
            // кешируем INVALID, чтобы exprType не возвращал текст-тип/не пересчитывал.
            reportLiteralAnnotProblem(m_actx.ctx(), lit, ann, reg, r.problem);
            m_actx.facts().setExprType(&lit, INVALID_TYPE_ID);
        }
        return;
    }
    // Кешируем выведенный тип (literalType), чтобы exprType не пересчитывал его; тип с
    // битом inferred (для join/расширения; см. typeBinaryResult). Транспилятор литерала
    // словаря читает lit.typeState, не пересчитывая диапазоны.
    const TypeId t = literalType(lit, reg);
    if (t != INVALID_TYPE_ID) {
        lit.typeState = QualType::fromTypeId(t).withInferred();
        m_actx.facts().setExprState(&lit, lit.typeState);
    }
    return;
}

} // namespace trust
