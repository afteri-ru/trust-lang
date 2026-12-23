#include "types/type_read.hpp"
#include "analysis/builtin_catalog.hpp"
#include "semantic/verify/verify_typed_ast.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "ast/ident_name.hpp"
#include "ast/binary_op.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"

#include <functional>
#include <span>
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
            // Инвариант «единственный владелец факта» ([fact.owner]/[fact.single-derivation], [write-point-check]/[call.single-entity-and-axes]): узел
            // перегружаемого оператора с пользовательским операндом ОБЯЗАН нести выбранный оператор (`selection.callee` + оси kOperator (member vs free — по
            // methodOwner)); эффективная сигнатура — интернированный функциональный тип.
            const bool overloadable = (b.kind() == ParserToken::Kind::CompareOp && !isTypeCheckOp(b.m_op)) || b.kind() == ParserToken::Kind::MathOp ||
                                      b.kind() == ParserToken::Kind::BitwiseOp || (b.kind() == ParserToken::Kind::AssignOp && isCompoundAssignOp(b.m_op)) ||
                                      isIncDecOp(b.m_op) || b.kind() == ParserToken::Kind::ArrayAccess;
            if (overloadable) {
                const TypeId lt = b.lhsType.getTypeId();
                const TypeId rt = b.rhsType.getTypeId();
                // Встроенная ссылочная identity (`shared == shared`): `isUserOperatorType` смотрит СКВОЗЬ
                // ссылку (boundView) и даёт true по классу-pointee, но оператор здесь — ВСТРОЕННЫЙ
                // (`std::shared_ptr::operator==`), selection не требуется. Владелец правила — typer
                // (binary_typer: ссылочная identity обрабатывается как встроенная).
                const bool refIdentity = b.kind() == ParserToken::Kind::CompareOp && isReferenceType(lt) && isReferenceType(rt);
                const bool userOperand = !refIdentity && (semantic::isUserOperatorType(types, lt) || semantic::isUserOperatorType(types, rt));
                if (userOperand && !isOperatorCall(b.selection.axes)) {
                    fail(kindFieldMessage(node, "selection") + " is not resolved for a user-defined operator");
                    return;
                }
            }
            if (isOperatorCall(b.selection.axes) || isMemberConversionCall(b.selection.axes)) {
                if (!b.selection.callee.isValid()) {
                    fail(kindFieldMessage(node, "selection.callee") + " is missing for a resolved operator ([call.single-entity-and-axes])");
                    return;
                }
                if (b.selection.effectiveSignature == INVALID_TYPE_ID ||
                    types.store().getTypeDataAs<FunctionTypeData>(b.selection.effectiveSignature) == nullptr) {
                    fail(kindFieldMessage(node, "selection.effectiveSignature") + " is not an interned function type");
                    return;
                }
                // Форма приведения операндов (`argumentCasts`) материализуется семантикой ровно под
                // explicit-dispatch; inc/dec, `[]` и объявленная конверсия имеют собственную форму — их пропускаем.
                const std::span<const TypeId> argumentCasts = b.callResolution.argumentCasts();
                if (!isIncDecOp(b.m_op) && b.kind() != ParserToken::Kind::ArrayAccess && !isMemberConversionCall(b.selection.axes)) {
                    const bool unary = (b.m_left == nullptr);
                    std::size_t expected = isMemberOperatorCall(b.selection) ? (unary ? 0u : 1u) : (unary ? 1u : 2u);
                    // Запись по подписке `lhs[k] = v` (`_setitem_`): параметры = N индексов + значение.
                    if (b.kind() == ParserToken::Kind::AssignOp && b.m_left && b.m_left->kind() == ParserToken::Kind::ArrayAccess) {
                        const auto* wfd = types.store().getTypeDataAs<FunctionTypeData>(b.selection.effectiveSignature);
                        expected = (wfd != nullptr) ? wfd->paramTypes.size() : 0u;
                    }
                    if (argumentCasts.size() != expected) {
                        fail(kindFieldMessage(node, "argumentCasts") + " size does not match the resolved operator form");
                        return;
                    }
                }
            }
            const std::span<const TypeId> templateArguments = b.callResolution.templateArguments();
            for (const TypeId id : templateArguments) {
                if (id == INVALID_TYPE_ID) {
                    fail(kindFieldMessage(node, "templateArguments") + " contains an invalid type");
                    return;
                }
            }
            if (b.callResolution.isExplicitTemplateArgsRequired() && templateArguments.empty()) {
                fail(kindFieldMessage(node, "templateArguments") + " is empty for an explicit-template-arguments call");
                return;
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
            if (!isValidCallAxes(call.selection.axes)) {
                fail("CallExpr::selection.axes is an invalid syntax/callee-kind combination ([call.single-entity-and-axes])");
                return;
            }
            if (call.selection.effectiveSignature != INVALID_TYPE_ID &&
                types.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature) == nullptr) {
                fail("CallExpr::selection.effectiveSignature is not an interned function type");
                return;
            }
            if (isOperatorCall(call.selection.axes)) {
                if (!call.selection.callee.isValid()) {
                    fail("CallExpr::selection.callee is missing for a resolved operator ([call.single-entity-and-axes])");
                    return;
                }
                if (call.selection.effectiveSignature == INVALID_TYPE_ID) {
                    fail("CallExpr::selection.effectiveSignature is missing for a resolved operator");
                    return;
                }
            }
            if (call.selection.axes.calleeKind == CallCalleeKind::kAggregate && call.selection.callee.isValid()) {
                fail("CallExpr::selection (kAggregate) must not carry a callable DeclId ([call.single-entity-and-axes])");
                return;
            }
            if (isQualifiedStaticCall(call.selection.axes) && call.selection.methodOwner == INVALID_TYPE_ID) {
                fail("CallExpr::selection.methodOwner is missing for a qualified static call ([call.single-entity-and-axes])");
                return;
            }
            const std::vector<BoundArgument>* boundArguments = call.callResolution.boundArgumentList();
            const std::span<const TypeId> argumentCasts = call.callResolution.argumentCasts();
            const std::span<const TypeId> templateArguments = call.callResolution.templateArguments();
            // Понижение аргументов выбранной операции (print/format/варargs-runtime, [call.single-entity-and-axes]): эффективная
            // сигнатура действительна (интернирована), а приведения не материализуются — их эмитит
            // кодоген по факту записи `Callable` (`argumentLowering`).
            const bool registeredCallee = call.selection.callee.isValid() && types.callables().contains(call.selection.callee);
            if (registeredCallee && types.callables().argumentLoweringOf(call.selection.callee) != ArgumentLowering::kDeclared) {
                if (call.selection.effectiveSignature == INVALID_TYPE_ID) {
                    fail("CallExpr::selection.effectiveSignature is missing for a lowered-argument callable ([call.single-entity-and-axes])");
                    return;
                }
                if (!argumentCasts.empty()) {
                    fail("CallExpr::argumentCasts must be empty for a lowered-argument callable ([call.single-entity-and-axes])");
                    return;
                }
            }
            if (call.runtimeDispatch.active()) {
                for (const RuntimeDispatchAlternative& alternative : call.runtimeDispatch.alternatives) {
                    if (!alternative.decl.isValid()) {
                        fail("CallExpr::runtimeDispatch alternative has no callee DeclId ([call.single-entity-and-axes])");
                        return;
                    }
                    if (alternative.signature == INVALID_TYPE_ID || types.store().getTypeDataAs<FunctionTypeData>(alternative.signature) == nullptr) {
                        fail("CallExpr::runtimeDispatch alternative signature is not an interned function type");
                        return;
                    }
                    const std::span<const TypeId> alternativeTemplates = alternative.resolution.templateArguments();
                    for (const TypeId id : alternativeTemplates) {
                        if (id == INVALID_TYPE_ID) {
                            fail("CallExpr::runtimeDispatch alternative templateArguments contains an invalid type");
                            return;
                        }
                    }
                    if (alternative.resolution.isExplicitTemplateArgsRequired() && alternativeTemplates.empty()) {
                        fail("CallExpr::runtimeDispatch alternative templateArguments is empty for explicit template arguments");
                        return;
                    }
                }
            }
            if (!argumentCasts.empty()) {
                const std::size_t expected = boundArguments != nullptr ? boundArguments->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
                if (argumentCasts.size() != expected) {
                    fail("CallExpr::argumentCasts size does not match the bound argument list");
                    return;
                }
            }
            if (boundArguments != nullptr && !isAggregateInitCall(call.selection.axes)) {
                for (const BoundArgument& bound : *boundArguments) {
                    if (bound.value == nullptr) {
                        fail("CallExpr::boundArguments contains a null argument value");
                        return;
                    }
                }
            }
            for (const TypeId id : templateArguments) {
                if (id == INVALID_TYPE_ID) {
                    fail("CallExpr::templateArguments contains an invalid type");
                    return;
                }
            }
            if (call.callResolution.isExplicitTemplateArgsRequired() && templateArguments.empty()) {
                fail("CallExpr::templateArguments is empty for an explicit-template-arguments call");
                return;
            }
            if (call.callResolution.isNativeOverloadResolved() && call.selection.effectiveSignature == INVALID_TYPE_ID) {
                fail("CallExpr::nativeOverloadResolved requires a materialized effectiveSignature");
                return;
            }
            // Единый инвариант выбора вызова ([call.single-entity-and-axes]): у любого разрешённого вызова (кроме агрегатной
            // конструкции и неразрешённого косвенного вызова) `selection.callee` зарегистрирован
            // в едином реестре `Callable`, а `effectiveSignature` — интернированный функциональный тип.
            // Исключение — intrinsic (компиляторная операция без функции-сигнатуры).
            const CallCalleeKind kind = call.selection.axes.calleeKind;
            const BuiltinOp* builtinOp = call.selection.callee.isValid() ? types.callables().builtinOpOf(call.selection.callee) : nullptr;
            const bool intrinsicOperation = builtinOp != nullptr && builtinOp->kind() == BuiltinOpKind::kIntrinsic;
            const bool unresolvedCallable = !call.selection.callee.isValid() && call.selection.effectiveSignature == INVALID_TYPE_ID;
            if (kind != CallCalleeKind::kAggregate && !call.runtimeDispatch.active() && !unresolvedCallable) {
                const bool unresolvedIndirect = kind == CallCalleeKind::kIndirect && !call.selection.callee.isValid();
                if (!unresolvedIndirect) {
                    if (!call.selection.callee.isValid()) {
                        const std::string calleeText = call.m_callee != nullptr ? std::string(requiredText(*call.m_callee)) : std::string("<none>");
                        fail("CallExpr::selection.callee is missing for a resolved call ([call.single-entity-and-axes]) [callee='" + calleeText +
                             "', calleeKind=" + std::to_string(static_cast<int>(kind)) + "]");
                        return;
                    }
                    if (!types.callables().contains(call.selection.callee)) {
                        fail("CallExpr::selection.callee is not registered as Callable ([call.single-entity-and-axes])");
                        return;
                    }
                }
                if (!unresolvedIndirect && !intrinsicOperation && call.selection.effectiveSignature == INVALID_TYPE_ID) {
                    fail("CallExpr::selection.effectiveSignature is missing for a resolved callable ([call.single-entity-and-axes])");
                    return;
                }
            }
        }

        // 4a) DictLiteralNode: вызов функции с явными типовыми аргументами, конструктор и объявленная
        //     конверсия идентифицируются `selection.callee` ([call.single-entity-and-axes]).
        if (node.is<DictLiteralNode>()) {
            const auto& dict = *node.as<DictLiteralNode>();
            if (!isValidCallAxes(dict.selection.axes)) {
                fail("DictLiteralNode::selection.axes is an invalid syntax/callee-kind combination ([call.single-entity-and-axes])");
                return;
            }
            const bool chosen = isExplicitTemplateCall(dict.selection.axes) || isMemberConversionCall(dict.selection.axes) ||
                                dict.selection.effectiveSignature != INVALID_TYPE_ID;
            if (chosen && !dict.selection.callee.isValid()) {
                fail("DictLiteralNode::selection.callee is missing for a resolved call ([call.single-entity-and-axes])");
                return;
            }
            const std::vector<BoundArgument>* boundArguments = dict.callResolution.boundArgumentList();
            const std::span<const TypeId> argumentCasts = dict.callResolution.argumentCasts();
            const std::span<const TypeId> templateArguments = dict.callResolution.templateArguments();
            if (!argumentCasts.empty()) {
                const std::size_t expected = boundArguments != nullptr ? boundArguments->size() : dict.m_body.size();
                if (argumentCasts.size() != expected) {
                    fail("DictLiteralNode::argumentCasts size does not match the bound argument list");
                    return;
                }
            }
            if (boundArguments != nullptr && !isAggregateInitCall(dict.selection.axes)) {
                for (const BoundArgument& bound : *boundArguments) {
                    if (bound.value == nullptr) {
                        fail("DictLiteralNode::boundArguments contains a null argument value");
                        return;
                    }
                }
            }
            for (const TypeId id : templateArguments) {
                if (id == INVALID_TYPE_ID) {
                    fail("DictLiteralNode::templateArguments contains an invalid type");
                    return;
                }
            }
            if (dict.callResolution.isExplicitTemplateArgsRequired() && templateArguments.empty()) {
                fail("DictLiteralNode::templateArguments is empty for an explicit-template-arguments call");
                return;
            }
        }

        // 4b) RefMakeExpr: lowering выражения материализован; тип-позиционная аннотация отличается
        //     материализованным m_resultType при kUnset; адрес функции нормализован в
        //     IdentName->FuncDecl; типовые аргументы валидны и не смешивают явную/выведенную формы.
        if (node.is<RefMakeExpr>()) {
            const auto& ref = *node.as<RefMakeExpr>();
            if (ref.m_lowering == RefMakeExpr::MakeLowering::kUnset && !ref.isTypeAnnotation()) {
                fail(kindFieldMessage(node, "m_lowering") + " is not materialized");
                return;
            }
            if (ref.m_lowering == RefMakeExpr::MakeLowering::kFunctionPointer) {
                const AstNodeBase* operand = ref.m_body.empty() ? nullptr : ref.m_body[0].get();
                const auto* ident = (operand != nullptr && operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
                if (ident == nullptr || ident->resolvedDecl == nullptr || !ident->resolvedDecl->is<FuncDecl>()) {
                    fail("RefMakeExpr::kFunctionPointer requires an identifier resolving to a function declaration");
                    return;
                }
            }
            const std::span<const TypeId> templateArguments = ref.callResolution.templateArguments();
            for (const TypeId id : templateArguments) {
                if (id == INVALID_TYPE_ID) {
                    fail("RefMakeExpr::templateArguments contains an invalid type");
                    return;
                }
            }
            if (ref.callResolution.isExplicitTemplateArgsRequired() && templateArguments.empty()) {
                fail("RefMakeExpr::templateArguments is empty for an explicit-template-arguments call");
                return;
            }
            if (ref.m_explicitTemplateArgs.has_value() && !templateArguments.empty()) {
                fail("RefMakeExpr cannot carry both explicit and deduced template arguments");
                return;
            }
            const std::span<const TypeId> argumentCasts = ref.callResolution.argumentCasts();
            if (!argumentCasts.empty()) {
                fail("RefMakeExpr::argumentCasts must be empty");
                return;
            }
        }

        // 4c) RefTakeExpr: пользовательский operator* несёт приведения операнда по форме.
        if (node.is<RefTakeExpr>()) {
            const auto& take = *node.as<RefTakeExpr>();
            const std::span<const TypeId> argumentCasts = take.callResolution.argumentCasts();
            const std::span<const TypeId> templateArguments = take.callResolution.templateArguments();
            for (const TypeId id : templateArguments) {
                if (id == INVALID_TYPE_ID) {
                    fail("RefTakeExpr::templateArguments contains an invalid type");
                    return;
                }
            }
            if (take.callResolution.isExplicitTemplateArgsRequired() && templateArguments.empty()) {
                fail("RefTakeExpr::templateArguments is empty for an explicit-template-arguments call");
                return;
            }
            if (isOperatorCall(take.selection.axes)) {
                const std::size_t expected = isFreeOperatorCall(take.selection) ? 1u : 0u;
                if (argumentCasts.size() != expected) {
                    fail("RefTakeExpr::argumentCasts size does not match the resolved operator form");
                    return;
                }
            } else if (!argumentCasts.empty()) {
                fail("RefTakeExpr::argumentCasts must be empty without a resolved operator");
                return;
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
