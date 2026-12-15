#include "types/type_read.hpp"
#include "semantic/verify/verify_typed_ast.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "ast/ident_name.hpp"
#include "ast/binary_op.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"

#include <functional>
#include <string>
#include <vector>

namespace trust {

namespace {

void walkNodes(const AstNodePtr& node, const std::function<void(const AstNodeBase&)>& onNode) {
    if (!node) {
        return;
    }
    onNode(*node);
    for (const AstNodePtr& child : node->children()) {
        walkNodes(child, onNode);
    }
}

std::string kindFieldMessage(const AstNodeBase& node, std::string_view field) {
    return std::string(ParserToken::name(node.kind())) + "::" + std::string(field);
}

} // namespace

std::optional<std::string> verifyTypedAst(const TypeReadModel& types, const std::vector<AstNodePtr>& roots) {
    std::optional<std::string> failure;
    const auto fail = [&](std::string message) {
        if (!failure.has_value()) {
            failure = std::move(message);
        }
    };
    const auto visit = [&](const AstNodeBase& node) {
        if (failure.has_value()) {
            return;
        }

        // 1) VarDecl: кодоген читает inferredType для нетипизированных переменных с
        //    инициализатором. Исключение: отложенный `x := _` (тип выводится по истории
        //    записей в DA, который идёт ПОСЛЕ семантики).
        if (node.is<VarDecl>()) {
            const auto& v = *node.as<VarDecl>();
            if (v.m_type == nullptr && v.initKind() == VarInitKind::Initialized && !v.inferredType.isValid()) {
                fail(kindFieldMessage(node, "inferredType") + " is not materialized");
                return;
            }
        }

        // 2) Binary: специальные операторы обязаны иметь материализованную классификацию.
        if (node.is<Binary>()) {
            const auto& b = static_cast<const Binary&>(node);
            if (isTypeCheckOp(b.m_op) && !b.m_typeCheck.isClassified()) {
                fail(kindFieldMessage(node, "m_typeCheck") + " is not classified");
                return;
            }
            if (isOverflowCheckableOp(b.m_op) && !b.m_overflowCheck.has_value()) {
                fail(kindFieldMessage(node, "m_overflowCheck") + " is not classified");
                return;
            }
            // Инвариант «единственный владелец факта» (R1/R2, R13): узел перегружаемого оператора
            // с пользовательским операндом ОБЯЗАН нести разрешённую перегрузку; если факт есть —
            // его сигнатура обязана быть интернированным функциональным типом.
            const bool overloadable = (b.kind() == ParserToken::Kind::CompareOp && !isTypeCheckOp(b.m_op)) || b.kind() == ParserToken::Kind::MathOp ||
                                      b.kind() == ParserToken::Kind::BitwiseOp || (b.kind() == ParserToken::Kind::AssignOp && isCompoundAssignOp(b.m_op)) ||
                                      isIncDecOp(b.m_op) || b.kind() == ParserToken::Kind::ArrayAccess;
            if (overloadable) {
                const TypeId lt = b.lhsType.getTypeId();
                const TypeId rt = b.rhsType.getTypeId();
                // Встроенная ссылочная identity (`shared == shared`): `isUserOperatorType` смотрит СКВОЗЬ
                // ссылку (boundView) и даёт true по классу-pointee, но оператор здесь — ВСТРОЕННЫЙ
                // (`trust::Shared::operator==`), resolvedOperator не требуется. Владелец правила — typer
                // (binary_typer: ссылочная identity обрабатывается как встроенная).
                const bool refIdentity = b.kind() == ParserToken::Kind::CompareOp && isReferenceType(lt) && isReferenceType(rt);
                const bool userOperand = !refIdentity && (semantic::isUserOperatorType(types, lt) || semantic::isUserOperatorType(types, rt));
                if (userOperand && b.resolvedOperator.form == OperatorForm::None) {
                    fail(kindFieldMessage(node, "resolvedOperator") + " is not resolved for a user-defined operator");
                    return;
                }
            }
            if (b.resolvedOperator.form != OperatorForm::None) {
                if (b.resolvedOperator.signature == INVALID_TYPE_ID || types.store().getTypeDataAs<FunctionTypeData>(b.resolvedOperator.signature) == nullptr) {
                    fail(kindFieldMessage(node, "resolvedOperator.signature") + " is not an interned function type");
                    return;
                }
                // Форма приведения операндов (`argCasts`) материализуется семантикой ровно под
                // explicit-dispatch; inc/dec и `[]` имеют собственную форму — их пропускаем.
                if (!isIncDecOp(b.m_op) && b.kind() != ParserToken::Kind::ArrayAccess) {
                    const bool unary = (b.m_left == nullptr);
                    std::size_t expected = b.resolvedOperator.form == OperatorForm::Member ? (unary ? 0u : 1u) : (unary ? 1u : 2u);
                    // Запись по подписке `lhs[k] = v` (`_setitem_`): параметры = N индексов + значение.
                    if (b.kind() == ParserToken::Kind::AssignOp && b.m_left && b.m_left->kind() == ParserToken::Kind::ArrayAccess) {
                        const auto* wfd = types.store().getTypeDataAs<FunctionTypeData>(b.resolvedOperator.signature);
                        expected = (wfd != nullptr) ? wfd->paramTypes.size() : 0u;
                    }
                    if (b.argCasts.size() != expected) {
                        fail(kindFieldMessage(node, "argCasts") + " size does not match the resolved operator form");
                        return;
                    }
                }
            }
        }

        // 2b) MatchStmt: каждая ветка type-match обязана иметь план проверки (читает кодоген).
        //     Биндинг `case(x:T)` — только при одном паттерне, классифицированном плане,
        //     материализованной форме сужения и константном типе биндинга.
        if (node.is<MatchStmt>()) {
            const auto& match = static_cast<const MatchStmt&>(node);
            if (isTypeMatchOp(match.m_op)) {
                for (const MatchStmt::MatchCase& matchCase : match.m_cases) {
                    for (const MatchStmt::MatchCasePattern& pattern : matchCase.patterns) {
                        if (!pattern.node || !pattern.check.isClassified()) {
                            fail("MatchStmt::MatchCasePattern::check is not classified");
                            return;
                        }
                        if (pattern.binding) {
                            if (matchCase.patterns.size() != 1) {
                                fail("MatchStmt: a bound pattern must be the single pattern of its case");
                                return;
                            }
                            if (pattern.narrowForm == MatchNarrowForm::kNone) {
                                fail("MatchStmt: bound pattern has no narrowing form");
                                return;
                            }
                            if (!pattern.binding->is<VarDecl>()) {
                                fail("MatchStmt: bound pattern node is not a VarDecl");
                                return;
                            }
                            const auto& binding = static_cast<const VarDecl&>(*pattern.binding);
                            if (!binding.inferredType.isValid()) {
                                fail("MatchStmt: match binding inferredType is not materialized");
                                return;
                            }
                        }
                    }
                }
            }
        }

        // 3) AwaitExpr: тип результата ожидания материализует семантика.
        if (node.is<AwaitExpr>()) {
            if (!node.as<AwaitExpr>()->resultType.isValid()) {
                fail(kindFieldMessage(node, "resultType") + " is not materialized");
                return;
            }
        }

        // 4) CallExpr: выбранная сигнатура — интернированный функциональный тип; слоты
        //    приведений и типовые аргументы должны быть валидны и согласованы по арности.
        if (node.kind() == ParserToken::Kind::CallExpr) {
            const auto& call = static_cast<const CallExpr&>(node);
            if (call.resolvedSignature != INVALID_TYPE_ID && types.store().getTypeDataAs<FunctionTypeData>(call.resolvedSignature) == nullptr) {
                fail("CallExpr::resolvedSignature is not an interned function type");
                return;
            }
            if (!call.argCasts.empty()) {
                const std::size_t expected = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
                if (call.argCasts.size() != expected) {
                    fail("CallExpr::argCasts size does not match the bound argument list");
                    return;
                }
            }
            for (const TypeId id : call.resolvedTemplateArgs) {
                if (id == INVALID_TYPE_ID) {
                    fail("CallExpr::resolvedTemplateArgs contains an invalid type");
                    return;
                }
            }
        }

        // 5) Лямбда: захваты — Internal-слот (не в children()), но их факты читают
        //    dependent-flow/кодоген; на успешной семантике каждый захват обязан быть разрешён.
        if (node.is<FuncDecl>()) {
            const auto& fn = *node.as<FuncDecl>();
            if (fn.isLambda() && fn.m_captures) {
                for (const AstNodePtr& capture : *fn.m_captures) {
                    if (!capture || !capture->is<Capture>()) {
                        fail("FuncDecl::m_captures contains a non-argument capture");
                        return;
                    }
                    const auto& arg = *capture->as<Capture>();
                    if (arg.resolvedDecl == nullptr) {
                        fail("FuncDecl::m_captures capture is not resolved");
                        return;
                    }
                    // Нетипизированный отложенный источник (`x := _`) получает inferred-тип в DA
                    // ПОСЛЕ semantic-гейта; resultType такого захвата законно ещё не материализован.
                    bool deferredSource = false;
                    if (arg.resolvedDecl->is<VarDecl>()) {
                        const auto& source = *arg.resolvedDecl->as<VarDecl>();
                        deferredSource = !source.inferredType.isValid() && source.m_type == nullptr &&
                                         (source.initKind() == VarInitKind::DeferredInit || source.initKind() == VarInitKind::Uninitialized);
                    }
                    if (!arg.resultType.isValid() && !deferredSource) {
                        fail("FuncDecl::m_captures capture has no result type");
                        return;
                    }
                }
            }
        }
    };

    for (const AstNodePtr& root : roots) {
        walkNodes(root, visit);
        if (failure.has_value()) {
            break;
        }
    }
    return failure;
}

} // namespace trust
