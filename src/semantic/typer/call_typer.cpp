// Типизация вызовов: формат-строки, выбор перегруженной/шаблонной сигнатуры,
// привязка аргументов и материализация многоточия. Выделено из ExprTyper как
// отдельная зона ответственности.
#include "semantic/core/type_materialization.hpp"
#include "types/type_read.hpp"
#include "semantic/typer/call_typer.hpp"
#include "semantic/typer/format_call.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/solver.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/native_string_conversion.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/expr_typer.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "target/cpp_features.hpp"
#include "target/cpp_standard.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/call.hpp"
#include "types/intrinsics.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/ref_operation.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/type_subtype.hpp"
#include "types/names/type_names.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "ast/ident_name.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
#include "semantic/ref/ref_kind.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include <array>
#include "utils/strings.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/type_system.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include <algorithm>
#include <format>
#include <optional>
#include <string>

namespace trust {

namespace {
bool isStaticMemberSymbol(const Symbol& sym) {
    return sym.storage == Storage::Static && sym.decl != nullptr && sym.decl->is<FuncDecl>() && utils::isStaticName(sym.name);
}

/// Единая классификация callee идентификаторной формы ([fact.single-derivation]/D10): все факты выбора формы callee
/// (символ, объявление, вид нативной/шаблонной сущности, владелец статического члена, описание
/// встроенной операции, обозначенный тип) вычисляются ОДИН раз на сайте вызова.
struct CalleeFacts {
    bool isIdent = false;
    const IdentName* ident = nullptr;
    const Symbol* symbol = nullptr;
    const FuncDecl* func = nullptr;
    bool nativeImport = false;
    bool genericNativeImport = false;
    bool nativeFunc = false;
    bool staticMember = false;
    std::optional<BuiltinCallableDescriptor> builtin;
    TypeId denotedType = INVALID_TYPE_ID;
    TypeId calleeType = INVALID_TYPE_ID;
};

CalleeFacts inspectCallee(AnalysisContext& actx, const CallExpr& call, const Symbol* symbol) {
    CalleeFacts facts;
    facts.symbol = symbol;
    facts.isIdent = call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident;
    if (facts.isIdent) {
        facts.ident = call.m_callee->as<IdentName>();
    }
    if (facts.ident != nullptr) {
        facts.builtin = builtinCallableOfDecl(facts.ident->resolvedBuiltin);
        facts.denotedType = facts.ident->resolvedTypeId;
    }
    if (facts.symbol != nullptr) {
        facts.func = (facts.symbol->decl && facts.symbol->decl->is<FuncDecl>()) ? facts.symbol->decl->as<FuncDecl>() : nullptr;
        facts.calleeType = facts.symbol->type.getTypeId();
        if (facts.denotedType == INVALID_TYPE_ID) {
            facts.denotedType = actx.types().typeNameOfSymbol(*facts.symbol);
        }
        facts.nativeImport = facts.func != nullptr && facts.func->isNativeImport();
        facts.genericNativeImport = facts.nativeImport && facts.func->m_templateParams.has_value();
        facts.nativeFunc = facts.nativeImport && !facts.genericNativeImport;
        facts.staticMember = isStaticMemberSymbol(*facts.symbol);
        if (!facts.staticMember && facts.ident != nullptr && facts.ident->resolvedStaticOwner != INVALID_TYPE_ID) {
            facts.staticMember = actx.ctx()
                                     .readTypes()
                                     .methods()
                                     .findStaticMethodInfo(facts.ident->resolvedStaticOwner, utils::shortNameOf(requiredText(*call.m_callee)))
                                     .has_value();
        }
    }
    return facts;
}

} // namespace

void CallTyper::failCall(CallExpr& call) const {
    // Единая точка отказа вызова: диагностику к этому моменту уже выдал вызывающий код.
    m_actx.facts().setExprType(&call, INVALID_TYPE_ID);
}

bool CallTyper::typeIifCall(CallExpr& call) {
    if (ast::hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifNamed, call.range());
        failCall(call);
        return true;
    }
    const std::size_t argc = call.m_args ? call.m_args->size() : 0;
    if (argc != 3) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifArity, call.range(), argc);
        failCall(call);
        return true;
    }
    const AstNodeBase* cond = ast::argumentValueAt(call, 0);
    const AstNodeBase* thenNode = ast::argumentValueAt(call, 1);
    const AstNodeBase* elseNode = ast::argumentValueAt(call, 2);
    if (cond == nullptr || thenNode == nullptr || elseNode == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifArity, call.range(), argc);
        failCall(call);
        return true;
    }
    if (!semantic::checkConditionHasLogicalValue(m_actx, cond, "iif")) {
        failCall(call);
        return true;
    }
    if (m_actx.facts().exprType(*cond) == INVALID_TYPE_ID) {
        failCall(call);
        return true;
    }
    const TypeId thenT = m_actx.facts().exprType(*thenNode);
    const TypeId elseT = m_actx.facts().exprType(*elseNode);
    const TypeReadModel& reg = m_actx.ctx().readTypes();
    const TypeId thenC = (thenT == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(thenT);
    const TypeId elseC = (elseT == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(elseT);
    const auto isVoid = [&](TypeId t) { return t != INVALID_TYPE_ID && typeGroupOf(getTypeKind(reg.store().desugaredTypeId(t))) == Group::kVoid; };
    // Void-функция без явной аннотации имеет returnType == INVALID (см. buildFuncType):
    // отличаем «вызов без значения» от «ошибка в ветви» по разрешённой сигнатуре вызова.
    const auto isVoidBranch = [&](const AstNodeBase* node, TypeId type) -> bool {
        if (isVoid(type) || isNoneMarker(node)) {
            return true;
        }
        if (type != INVALID_TYPE_ID || node == nullptr || node->kind() != ParserToken::Kind::CallExpr) {
            return false;
        }
        const auto* c = node->as<CallExpr>();
        if (ast::callSiteOf(*c).effectiveSignature() == INVALID_TYPE_ID) {
            return false;
        }
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(*c).effectiveSignature());
        return fd != nullptr && fd->returnType == INVALID_TYPE_ID;
    };
    if (isVoidBranch(thenNode, thenT)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifVoid, thenNode->range(), 2);
        failCall(call);
        return true;
    }
    if (isVoidBranch(elseNode, elseT)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifVoid, elseNode->range(), 3);
        failCall(call);
        return true;
    }
    if (thenT == INVALID_TYPE_ID || elseT == INVALID_TYPE_ID) {
        failCall(call); // ошибка ветви уже диагностирована
        return true;
    }
    TypeId resultT = INVALID_TYPE_ID;
    if (reg.identity().sameSemanticType(thenT, elseT) || thenC == elseC) {
        resultT = thenT;
    } else {
        const int toThen = overloadConversionRank(reg, elseT, thenT);
        const int toElse = overloadConversionRank(reg, thenT, elseT);
        if (toThen == conversion_rank::kNotViable && toElse == conversion_rank::kNotViable) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIifBranches, call.range(), reg.printer().typeNameOf(thenT),
                                            reg.printer().typeNameOf(elseT));
            failCall(call);
            return true;
        }
        if (toThen != conversion_rank::kNotViable && (toElse == conversion_rank::kNotViable || toThen <= toElse)) {
            resultT = thenT;
        } else {
            resultT = elseT;
        }
    }
    const TypeId resultC = reg.store().desugaredTypeId(resultT);
    // Материализуем приведения ветвей к общему типу (кодоген не пересчитывает решение семантики).
    std::vector<TypeId> casts(3, INVALID_TYPE_ID);
    if (thenC != resultC) {
        casts[1] = resultT;
    }
    if (elseC != resultC) {
        casts[2] = resultT;
    }
    call.callResolution.setArgumentCasts(std::move(casts));
    call.resultState = QualType::fromTypeId(resultT);
    m_actx.facts().setExprType(&call, resultT);
    return true;
}

// Типизация вызова: проверка формата, результат функции/лямбды, чтение аргументов, многоточие.
// Вызов значения функционального типа идёт ЕДИНЫМ конвейером выбора вызова ([call.single-resolver]):
// вырожденный набор кандидатов (call-operator значения) + общий маппинг `Failure → диагностика`.
// `std::function` не хранит имена/default-значения, поэтому допустимы только позиционные
// аргументы; default-значения inline-лямбды доступны только при НЕМЕДЛЕННОМ вызове
// (directLambda != nullptr): форма задаёт минимум явных аргументов (`requiredCount`), в
// функциональный тип defaults не входят.
void CallTyper::typeFunctionValueCall(CallExpr& call, const FunctionTypeData& fd, const FuncDecl* directLambda, DeclId callOperator,
                                      TypeId callOperatorSignature) {
    if (ast::hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedArgumentsAreNot, call.range());
        failCall(call);
        return;
    }
    EXPECT(callOperator.isValid() && "function value call: call-operator identity (DeclId) is required ([call.single-entity-and-axes])");
    EXPECT(callOperatorSignature != INVALID_TYPE_ID && "function value call: call-operator signature is required ([call.single-entity-and-axes])");
    CallableOverload opRecord;
    opRecord.decl = callOperator;
    opRecord.signature = callOperatorSignature;
    m_actx.registry().callables().ensureOverload(std::move(opRecord));
    const std::array<TypeId, 1> sigs{callOperatorSignature};
    CallCandidateSet candidateSet = callCandidatesFromSignatures(std::span<const TypeId>(sigs), /*templateAware=*/false);
    CallCandidate& candidate = candidateSet.entries.front();
    candidate.decl = callOperator;
    candidate.axes = indirectCallAxes();
    // Минимум явных аргументов: у `std::function` defaults стёрты (полная арность), у немедленной
    // inline-лямбды доступны объявленные defaults; C-вариадик требует все объявленные позиции.
    candidate.allowDefaults = true;
    candidate.requiredCount = fd.variadicType != INVALID_TYPE_ID ? fd.paramTypes.size() : functionValueRequiredArgs(fd, directLambda);
    const CallSite site = makeCallSite(m_actx, call, CallSiteSpec{call.range(), CallSubject{CallDiagnosticForm::kFunctionValue}, INVALID_TYPE_ID});
    // Кандидат не template-aware: границы типовых параметров (единственный потребитель провайдера)
    // не проверяются — провайдер пуст осознанно.
    const CallOutcome outcome = resolveCallSite(m_actx, site, candidateSet.entries, BoundFreeExtensionProvider{});
    if (!outcome.resolved()) {
        failCall(call);
        return;
    }
    (void)finishCallForm(call, outcome);
}
bool CallTyper::typeGenericCallable(CallExpr& call, TypeId signature, const FuncDecl* directLambda, TypeId expectedReturn, DeclId callOperator) {
    const std::string what = directLambda != nullptr ? std::string("generic lambda") : std::string("generic function value");
    if (ast::hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamed, call.range(), what);
        failCall(call);
        return true;
    }
    if (!acceptCallEllipsis(m_actx, call, scanCallEllipsis(call), CallEllipsisForm::kUnsupported, false, false, 1, what)) {
        failCall(call);
        return true;
    }
    if (directLambda != nullptr && directLambda->m_params) {
        for (const auto& p : *directLambda->m_params) {
            if (p && p->is<Parameter>() && p->as<Parameter>()->m_value != nullptr) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefault, call.range(), what);
                failCall(call);
                return true;
            }
        }
    }
    const std::array<TypeId, 1> sigs{signature};
    std::vector<const AstNodeBase*> genericCallDecls;
    if (directLambda != nullptr) {
        genericCallDecls.push_back(directLambda);
    }
    BoundExtensionScope genericCallScope(m_actx, std::move(genericCallDecls));
    const BoundFreeExtensionProvider genericCallProvider = genericCallScope.provider();
    // Запись `Callable` регистрируется ДО разрешения: кандидат ссылается на
    // зарегистрированную идентичность ([call.single-entity-and-axes]), метаданные доступны конвейеру.
    EXPECT(callOperator.isValid() && "generic callable: call-operator identity (DeclId) is required ([call.single-entity-and-axes])");
    CallableOverload opRecord;
    opRecord.decl = callOperator;
    opRecord.signature = signature;
    m_actx.registry().callables().ensureOverload(std::move(opRecord));
    CallCandidateSet candidateSet = callCandidatesFromSignatures(std::span<const TypeId>(sigs), /*templateAware=*/true);
    candidateSet.entries.front().decl = callOperator;
    candidateSet.entries.front().axes = indirectCallAxes();
    const CallSite site =
        makeCallSite(m_actx, call,
                     CallSiteSpec{call.range(), CallSubject{directLambda != nullptr ? CallDiagnosticForm::kGenericLambda : CallDiagnosticForm::kGenericValue},
                                  expectedReturn});
    const CallOutcome outcome = resolveCallSite(m_actx, site, candidateSet.entries, genericCallProvider);
    if (!outcome.resolved()) {
        failCall(call);
        return true;
    }
    (void)finishCallForm(call, outcome);
    return true;
}

void CallTyper::resolveNamedCallSelection(CallExpr& call, const CallCandidateSet& candidateSet, CallSubject subject, TypeId expectedReturn,
                                          bool bindNamedOrDefaults, const BoundFreeExtensionProvider& provider, const AstNodeBase* declNodeHint) {
    const std::vector<AstNodePtr> emptyArgs;
    const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
    const CallSite site = makeCallSite(m_actx, rawArgs, CallSiteSpec{call.range(), subject, expectedReturn, nullptr, bindNamedOrDefaults});
    const CallOutcome out = resolveCallSite(m_actx, site, candidateSet.entries, provider);
    if (!out.resolved()) {
        failCall(call);
        return;
    }
    (void)finishCallForm(call, out, declNodeHint);
}

void CallTyper::typeSharedFromThisCall(CallExpr& call, std::string_view name, bool weak) {
    if (call.m_args && !call.m_args->empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSharedFromThisCall, call.range(), name);
        failCall(call);
        return;
    }
    const TypeId current = m_actx.namespaces().currentTypeBodyId();
    bool enabled = false;
    const AttrPool& attrs = m_actx.ctx().attrs();
    m_actx.symbols().forEachScope([&](const Scope& scope) {
        if (enabled || scope.creator == nullptr) {
            return;
        }
        if (scope.creator->kind() != ParserToken::Kind::StructDecl && scope.creator->kind() != ParserToken::Kind::ClassDecl) {
            return;
        }
        const AstNodeAttr* attrNode = scope.creator->as_attr();
        enabled = attrNode != nullptr && attrNode->has_attr(attrs, attr::EnableSharedFromThis);
    });
    if (current == INVALID_TYPE_ID || !enabled || m_actx.namespaces().currentFunc() == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSharedFromThisOnly, call.range(), name);
        failCall(call);
        return;
    }
    // В @[const@]-методе C++-перегрузка `std::enable_shared_from_this::shared_from_this() const`
    // возвращает `shared_ptr<const T>` (и `weak_from_this() const` — `weak_ptr<const T>`): тип результата
    // отражает pointee-const (bit identity), и обычная проверка возврата даёт диагностику в `.src`.
    const bool constMethod = m_actx.namespaces().currentFunc()->has_attr(attrs, attr::Const);
    const TypeId result = m_actx.registry().interner().applyRefType(current, weak ? RefType::kWeak : RefType::kShared, constMethod);
    m_actx.facts().setExprState(&call, QualType::fromTypeId(result));
}

void CallTyper::typeOwnershipConversionCall(CallExpr& call, std::string_view name, bool toShared) {
    const std::size_t argc = call.m_args ? call.m_args->size() : 0;
    if (argc != 1 || ast::hasNamedArguments(call)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionArgs, call.range(), name, argc);
        failCall(call);
        return;
    }
    const AstNodeBase* arg = ast::argumentValueAt(call, 0);
    if (arg == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionArgs, call.range(), name, argc);
        failCall(call);
        return;
    }
    const QualType opState = m_actx.facts().exprState(*arg);
    const TypeId opType = opState.getTypeId();
    if (opType == INVALID_TYPE_ID) {
        failCall(call);
        return;
    }
    TypeSystem& treg = m_actx.registry();
    const TypeReadModel& reg = treg.read();
    const std::optional<RefType> fk = typeRefOf(opType);
    const RefOperationRule rule = refOperationRule(fk, toShared ? RefOperation::kPromote : RefOperation::kDemote);
    if (!rule.allowed) {
        m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(rule.diagnostic), call.range(), reg.printer().typeNameOf(opType));
        failCall(call);
        return;
    }
    if (opState.isConst()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionConst, call.range(), name);
        failCall(call);
        return;
    }
    // Конверсия опустошает источник: для синхронизированных ссылок смена вида владения не
    // определена (fail-closed; policy — свойство типа, не текста).
    if (refAccessPolicyOf(reg.store(), opType) != INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOwnershipConversionPolicy, call.range(), name, reg.printer().typeNameOf(opType));
        failCall(call);
        return;
    }
    const QualType pointee = reg.store().getPointeeType(opState);
    if (!pointee.isValid()) {
        failCall(call);
        return;
    }
    const QualType result = treg.interner().applyRefType(pointee.withoutInferred(), toShared ? RefType::kShared : RefType::kUnique);
    if (!result.isValid()) {
        failCall(call);
        return;
    }
    m_actx.facts().setExprState(&call, result);
}

bool CallTyper::typeIntrinsicCall(CallExpr& call) {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    // Категория встроенной операции — из дескриптора по идентичности, материализованной
    // поиском имени (`IdentName::resolvedBuiltin`), а не из текста callee ([call.single-entity-and-axes]).
    const auto* ident = call.m_callee->as<IdentName>();
    const std::optional<BuiltinCallableDescriptor> descriptor = ident != nullptr ? builtinCallableOfDecl(ident->resolvedBuiltin) : std::nullopt;
    if (!descriptor.has_value() || !descriptor->intrinsic().has_value()) {
        return false;
    }
    const IntrinsicId intrinsic = *descriptor->intrinsic();
    const std::string opName(descriptor->sourceName());
    // [call.single-entity-and-axes]: вызов интринсика идентифицируется детерминированным `DeclId` из каталога;
    // категория callee (intrinsic) — в записи `Callable`, форма — обычный именованный вызов.
    applyCallSelection(call, descriptor->decl, INVALID_TYPE_ID, directFunctionAxes());
    switch (intrinsic) {
    case IntrinsicId::kIif:
        (void)typeIifCall(call);
        return true;
    case IntrinsicId::kSharedFromThis:
    case IntrinsicId::kWeakFromThis:
        typeSharedFromThisCall(call, opName, intrinsic == IntrinsicId::kWeakFromThis);
        return true;
    case IntrinsicId::kToShared:
    case IntrinsicId::kToUnique:
        typeOwnershipConversionCall(call, opName, intrinsic == IntrinsicId::kToShared);
        return true;
    case IntrinsicId::kSizeof:
    case IntrinsicId::kAlignof: {
        {
            const bool isSizeof = intrinsic == IntrinsicId::kSizeof;
            const std::string displayOp = isSizeof ? "sizeof" : "alignof";
            const std::size_t argc = call.m_args ? call.m_args->size() : 0;
            if (argc != 1) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return true;
            }
            const AstNodeBase* value = ast::argumentValueAt(call, 0);
            TypeId operand = INVALID_TYPE_ID;
            if (value != nullptr) {
                if (value->kind() == ParserToken::Kind::TypeName) {
                    operand = m_actx.types().resolveTypeRef(*value).value_or(INVALID_TYPE_ID);
                } else if (value->kind() == ParserToken::Kind::Ident) {
                    const std::string name(requiredText(*value));
                    if (const auto tid = m_actx.types().lookupTypeName(name); tid.has_value() && *tid != INVALID_TYPE_ID) {
                        auto* ident = value->as<IdentName>();
                        if (ident != nullptr) {
                            materializeResolvedTypeId(*ident, *tid);
                        }
                        operand = *tid;
                    } else {
                        operand = m_actx.facts().exprType(*value);
                        if (operand == INVALID_TYPE_ID) {
                            operand = ast::materializedValueType(*value).getTypeId();
                        }
                    }
                } else {
                    operand = m_actx.facts().exprType(*value);
                    if (operand == INVALID_TYPE_ID) {
                        operand = ast::materializedValueType(*value).getTypeId();
                    }
                }
            }
            if (operand == INVALID_TYPE_ID) {
                failCall(call);
                return true;
            }
            const TypeId canon = m_actx.registry().read().store().desugaredTypeId(operand);
            if (typeGroupOf(getTypeKind(canon)) == Group::kVoid) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSizeofArgument, call.range(), displayOp);
                failCall(call);
                return true;
            }
            const TypeId result = m_actx.ctx().readTypes().getType(type::UInt64);
            call.resultState = QualType::fromTypeId(result);
            m_actx.facts().setExprType(&call, result);
            return true;
        }
    }
    default:
        return false;
    }
}

void CallTyper::typeCallNode(CallExpr& call, TypeId expectedReturn) {
    if (typeIntrinsicCall(call)) {
        return;
    }
    // Потоковые атрибуты: аргумент параметра `@[thread@]` обязан быть ссылкой на функцию/лямбдой,
    // а её ссылочные параметры — с `@[thread_safe@]` (semantic/ref/thread_check). Проверка
    // пост-порядковая: аргументы (в т.ч. `& fn`) уже разрешены/типизированы.
    checkThreadCallArgs(m_actx, call);
    // `optional` — квалификатор объявления (параметр функции), не аргумента вызова:
    // маркер `?`/`@[optional@]` у аргумента — явная ошибка (не молчаливое игнорирование).
    if (call.m_args) {
        for (const auto& a : *call.m_args) {
            if (a && a->as_attr() && a->as_attr()->has_attr(m_actx.ctx().attrs(), attr::Optional)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOptionalMarker, a->range());
            }
        }
    }
    // Строка-формат `"{}"(args)` / `'{}'(args)`: callee - строковый литерал. Результат -
    // строка той же ширины (StrWChar/StrChar), как у литерала. + компиляйт-тайм проверка.
    if (call.m_callee && (call.m_callee->kind() == ParserToken::Kind::StrWChar || call.m_callee->kind() == ParserToken::Kind::StrChar)) {
        const bool wide = call.m_callee->kind() == ParserToken::Kind::StrWChar;
        const TypeId t = m_actx.ctx().readTypes().getType(wide ? type::StrWChar : type::StrChar);
        if (t != INVALID_TYPE_ID) {
            m_actx.facts().setExprState(&call, QualType::fromTypeId(t).withInferred());
        }
        semantic::checkFormatStringArgs(m_actx, call);
        return;
    }
    const bool identCallee = call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident;
    const Symbol* calleeSymbol = identCallee ? m_core.resolveSimple(call.m_callee.get(), requiredText(*call.m_callee)) : nullptr;
    const CalleeFacts callee = inspectCallee(m_actx, call, calleeSymbol);
    // Проверочный хук встроенной операции выбирается по дескриптору ([call.single-entity-and-axes]), не по тексту callee.
    if (callee.builtin.has_value() && callee.builtin->checker() == BuiltinCheckerKind::kPrintFormat) {
        semantic::checkPrintFormatFamily(m_actx, call);
    }
    semantic::checkFormatArgs(m_actx, call, calleeSymbol);
    if (typeQualifiedInstanceCall(call, expectedReturn)) {
        return;
    }
    if (typeImplicitMemberCallIfAny(call, expectedReturn)) {
        return;
    }
    if (identCallee) {
        if (calleeSymbol == nullptr) {
            // Встроенная вызываемая операция (рантайм-символ): идентичность материализована
            // поиском имени (`resolvedBuiltin`), сигнатура — из дескриптора каталога.
            if (callee.builtin.has_value() && callee.builtin->runtime().has_value()) {
                const TypeId sig = semantic::builtinSignatureOf(m_actx, callee.builtin->signature(), INVALID_TYPE_ID);
                applyCallSelection(call, callee.builtin->decl, sig, directFunctionAxes());
                if (sig != INVALID_TYPE_ID) {
                    if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sig); fd != nullptr) {
                        m_actx.facts().setExprType(&call, fd->returnType);
                    }
                }
            }
        }
        if (const Symbol* s = calleeSymbol) {
            if (s->declaredInvalid) {
                failCall(call); // ошибка сигнатуры объявления уже выдана — без каскада
                return;
            }
            const FuncDecl* fdecl = callee.func;
            // Нативная функция (`%name` / импорт-алиас `name := %native` / нативный шаблон-тип):
            // перегрузку и конверсии аргументов разрешает C++-слой - типы заданы явно нативными,
            // имя символа фиксировано внешней библиотекой (не манглируется).
            // ВАЖНО: шаблонный native-import (`<T> run(...) := %...`) сюда НЕ входит - его
            // типовые параметры обязана вывести семантика (иначе результат останется `T`).
            const bool nativeFunc = callee.nativeFunc;
            if (callee.staticMember) {
                typeStaticMemberCall(call, *s, expectedReturn);
                return;
            }
            if (nativeFunc) {
                if (typeNativeCall(call, *s, fdecl, expectedReturn)) {
                    return;
                }
            }
            if (fdecl != nullptr && !nativeFunc) {
                if (typeTrustFunctionCall(call, *s, expectedReturn)) {
                    return;
                }
            } else if (fdecl == nullptr) {
                // Вызов ЗНАЧЕНИЯ (переменная/параметр-лямбда): closure-тип несёт сигнатуру
                // call-оператора; generic-лямбда распознаётся по TemplateParam-вхождениям в ней.
                const auto& store = m_actx.ctx().readTypes().store();
                const TypeId valueType = callee.calleeType;
                if (store.isClosureType(valueType)) {
                    const TypeId signature = store.closureSignatureOf(valueType);
                    std::vector<TypeId> templateParams;
                    collectTemplateParams(m_actx.ctx().readTypes(), signature, templateParams);
                    // Идентичность call-operator'а — номинальный `DeclId` лямбды (closure-тип);
                    // без объявления (синтетический closure) — детерминированный builtin id сигнатуры.
                    DeclId callOperator = store.closureDeclarationIdOf(valueType);
                    if (!callOperator.isValid()) {
                        callOperator = builtinCallOperatorDeclId(m_actx.ctx().readTypes().identity(), signature);
                    }
                    if (!templateParams.empty()) {
                        typeGenericCallable(call, signature, nullptr, expectedReturn, callOperator);
                    } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                        typeFunctionValueCall(call, *fd, nullptr, callOperator, signature);
                    }
                } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(valueType)) {
                    // `:Function<...>` (`std::function`): вызов идёт через синтетическое объявление
                    // call-operator'а типа значения; идентичность — детерминированный builtin id сигнатуры.
                    const DeclId valueCallOp = builtinCallOperatorDeclId(m_actx.ctx().readTypes().identity(), valueType);
                    typeFunctionValueCall(call, *fd, nullptr, valueCallOp, valueType);
                } else {
                    // Значение вызывается, но не является функциональным типом (семантическая ошибка
                    // вне этого пути): фиксируем косвенную форму, объявления-callee нет.
                    applyIndirectSelection(call);
                }
            } else if (nativeFunc) {
                // Нативная функция без зарегистрированной записи `Callable` (объявление отклонено/невалидно):
                // путь без факта выбора запрещён ([call.single-entity-and-axes]) — явный fail-closed отказ.
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, call.range(),
                                                std::format("native function '{}'", requiredText(*call.m_callee)), call.m_args ? call.m_args->size() : 0u);
                failCall(call);
            }
        }
        // Конструктор по ИМЕНИ ТИПА (`Point(...)`, `MyStr(...)`, injected-class-name `C(...)` в теле C):
        // результат конструкции - сам тип. Кодогенерация читает тип левого операнда доступа
        // (`Point().field`) из `CallExpr::resultState`; без материализации тип неизвестен, и доступ
        // к полю уходил бы в словарный путь (`.at()`). Шаблонные типы исключены: их тип-цель
        // выводится контекстом (`coerceTemplateCtor`) либо остаётся CTAD (`Box(...)`).
        const TypeId denoted = callee.denotedType;
        if (denoted != INVALID_TYPE_ID) {
            const TypeReadModel& reg = m_actx.ctx().readTypes();
            const TypeId d = reg.store().desugaredTypeId(denoted);
            if ((reg.store().isRecordType(d) && !reg.store().isRecordTemplate(d)) || reg.store().isNativeClassType(d)) {
                m_actx.facts().setExprType(&call, d);
                // F3: `StrChar` → конструктор нативного класса (единый помощник; литерал/`std::string` допустимы).
                if (reg.store().isNativeClassType(d) && call.m_args) {
                    for (const auto& argNode : *call.m_args) {
                        const AstNodeBase* argVal = ast::callArgumentValueOf(argNode.get());
                        if (argVal == nullptr) {
                            continue;
                        }
                        if (semantic::rejectStrCharNativeConstructor(m_actx.ctx(), m_actx.facts().exprType(*argVal), d, *argVal)) {
                            break;
                        }
                    }
                }
                // Конструктор record-класса разрешается ЕДИНЫМ резолвером перегрузок (как
                // функции/методы): выбранная сигнатура задаёт приведение аргументов
                // (`materializeArgCasts`), включая ковариантный upcast shared<D>→shared<B>.
                // Нет подходящего объявленного конструктора — решение остаётся за C++
                // (агрегатная инициализация/ошибка).
                resolveConstructorCall(call, d);
            } else if (reg.store().isRecordType(d) && reg.store().isRecordTemplate(d)) {
                // Record-шаблон: конструктор объявлен на шаблоне; сигнатура инстанцируется по
                // типу-цели (инстанциация от `coerceTemplateCtor`/ожидаемого типа). Без цели
                // именованные аргументы не теряются молча — fail-closed диагностика.
                TypeId target = call.resultType != INVALID_TYPE_ID ? call.resultType : expectedReturn;
                const TypeId targetCanon = target != INVALID_TYPE_ID ? reg.store().desugaredTypeId(target) : INVALID_TYPE_ID;
                const auto targetInst = targetCanon != INVALID_TYPE_ID ? reg.store().instanceOf(targetCanon) : std::nullopt;
                const bool targetMatches = targetInst.has_value() && reg.store().desugaredTypeId(targetInst->templateOf) == d;
                if (targetMatches) {
                    call.resultType = target;
                    m_actx.facts().setExprType(&call, targetCanon);
                    resolveConstructorCall(call, d, targetCanon);
                } else if (ast::hasNamedArguments(call)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstructorNamedNoTarget, call.range(), reg.printer().typeNameOf(d));
                    failCall(call);
                }
            }
        }
    }
    // CTAD для конструктора абстрактного нативного шаблона с ОДНИМ аргументом-источником
    // (`Iter*(c)`, view-конструкторы): callee-тип резолвим из resolvedTypeId, символа ИЛИ имени типа
    // (на этапе типизации resolvedTypeId может быть ещё не проставлен); типовой параметр выводим
    // ЕДИНЫМ путём — из объявленного члена-типа `value_type` источника (types/call/template_instance).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident && call.m_args && !call.m_args->empty()) {
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        TypeId calleeT = callee.denotedType;
        if (calleeT == INVALID_TYPE_ID) {
            if (const auto named = reg.findType(requiredText(*call.m_callee))) {
                calleeT = *named;
            }
        }
        const TypeId d = calleeT != INVALID_TYPE_ID ? reg.store().desugaredTypeId(calleeT) : INVALID_TYPE_ID;
        if (d != INVALID_TYPE_ID && reg.store().isNativeTemplateType(d) && reg.store().nativeTemplateArgs(d).empty()) {
            // Типы фактических аргументов (обёртка `CallArgument` разворачивается единым проектором).
            std::vector<TypeId> argTypes;
            argTypes.reserve(call.m_args->size());
            for (std::size_t i = 0; i < call.m_args->size(); ++i) {
                const AstNodeBase* argVal = ast::callArgumentValueOf((*call.m_args)[i].get());
                argTypes.push_back(argVal != nullptr ? m_actx.facts().exprType(*argVal) : INVALID_TYPE_ID);
            }
            // ЕДИНЫЙ вход вывода инстанса нативного шаблона из конструктора (types/call/template_instance):
            // элемент источника по `value_type` (итераторы) ЛИБО позиционный вывод (`pair(k,v)`).
            // Попытка — только при позиционно выводимой арности (N аргументов = N типовых параметров);
            // иначе вызов не является CTAD-конструктором шаблона — обычное разрешение (чёткая ошибка).
            const std::size_t argCount = argTypes.size();
            if (isPositionalCtorDeduction(reg.store(), d, argCount)) {
                const TypeId instance = deduceNativeTemplateCtorInstance(reg, m_actx.registry().interner(), d, argTypes);
                if (instance != INVALID_TYPE_ID) {
                    call.resultType = instance; // тип-цель конструктора шаблона (его читает кодоген)
                    m_actx.facts().setExprType(&call, instance);
                } else {
                    // Не выводится объявленным протоколом (value_type источника / позиционная арность) —
                    // ошибка АНАЛИЗАТОРА (fail-closed, [diag.fail-closed]/[diag.layer-matches-check]): не отдаём невалидный вход целевому C++.
                    std::string argList;
                    for (const TypeId t : argTypes) {
                        if (!argList.empty()) {
                            argList += ", ";
                        }
                        argList += (t == INVALID_TYPE_ID) ? std::string("?") : std::string(reg.printer().typeNameOf(t));
                    }
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTheIterableElement, call.range(),
                                                    std::string(reg.store().nameOf(d)), argList);
                    failCall(call);
                }
            }
        }
    }
    // Немедленный вызов лямбды `( lambda )(args)`: callee - не идентификатор, а лямбда-выражение.
    // Арность/типы проверяются тем же путём, что у вызова значения; default-значения
    // inline-лямбды здесь ДОСТУПНЫ (C++ использует их при прямом вызове).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::FuncDecl) {
        const auto& lambda = *call.m_callee->as<FuncDecl>();
        const auto& store = m_actx.ctx().readTypes().store();
        const TypeId ct = m_actx.facts().exprType(*call.m_callee);
        if (store.isClosureType(ct)) {
            const TypeId signature = store.closureSignatureOf(ct);
            std::vector<TypeId> templateParams;
            collectTemplateParams(m_actx.ctx().readTypes(), signature, templateParams);
            const DeclId lambdaDecl = declarationIdOf(lambda);
            EXPECT(lambdaDecl.isValid() && "lambda literal call: lambda declaration has no DeclId ([call.single-entity-and-axes])");
            if (!templateParams.empty()) {
                typeGenericCallable(call, signature, &lambda, expectedReturn, lambdaDecl);
            } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(signature)) {
                typeFunctionValueCall(call, *fd, &lambda, lambdaDecl, signature);
            }
        } else if (const auto* fd = store.getTypeDataAs<FunctionTypeData>(ct)) {
            // Обычная лямбда — мономорфный функциональный тип (IIFE `( lambda )(args)`).
            const DeclId lambdaDecl = declarationIdOf(lambda);
            EXPECT(lambdaDecl.isValid() && "lambda literal call: lambda declaration has no DeclId ([call.single-entity-and-axes])");
            typeFunctionValueCall(call, *fd, &lambda, lambdaDecl, ct);
        }
    }
    // Вызов строкового ЗНАЧЕНИЯ как format-шаблона (`fmt(args...)`, runtime формат-строка):
    // динамическая проверка (рантайм-примитив `trust::formatDynamic`), результат — строка того же
    // семейства. Именованные аргументы требуют литеральной строки (пересчёт `{$name}` статический).
    if (identCallee) {
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        // Резолв символа каллер выполнен ОДИН раз в начале `typeCallNode` (`calleeSymbol`).
        const Symbol* calleeSym = calleeSymbol;
        if (calleeSym != nullptr && (calleeSym->decl == nullptr || calleeSym->decl->kind() != ParserToken::Kind::FuncDecl)) {
            const TypeId st = calleeSym->type.getTypeId();
            const TypeId sc = st != INVALID_TYPE_ID ? reg.store().desugaredTypeId(st) : INVALID_TYPE_ID;
            const TypeId narrowStr = reg.store().desugaredTypeId(reg.getType(type::StrChar));
            const TypeId wideStr = reg.store().desugaredTypeId(reg.getType(type::StrWChar));
            if (sc != INVALID_TYPE_ID && (sc == narrowStr || sc == wideStr)) {
                if (ast::hasNamedArguments(call)) {
                    m_actx.ctx().report(call.range(), semantic::DiagId::Format, "named arguments are not supported when the format string is not a literal");
                    failCall(call);
                    return;
                }
                const TypeId resultType = sc == narrowStr ? reg.getType(type::StrChar) : reg.getType(type::StrWChar);
                m_actx.facts().setExprState(&call, QualType::fromTypeId(resultType).withInferred());
                // Динамический format — обычный вызов функции рантайма `trust::formatDynamic`:
                // формат-строка (callee-выражение) — обычный аргумент 0; сигнатура вариативная.
                semantic::bindFormatArguments(call, call.m_callee.get());
                semantic::applyRuntimeBuiltinSelection(m_actx, call, RuntimeSymbolId::kFormatDynamic, resultType);
                return;
            }
        }
    }
    if (typeCallOperator(call, calleeSymbol)) {
        return;
    }
    // Чтение значения в АРГУМЕНТЕ вызова: вариативные/слабо-типизированные цели (напр. `@print`)
    // не проверяют типы аргументов, поэтому чтение неинициализированной переменной-аргумента не
    // пришло бы через типизацию аргумента. Принудительно резолвим каждый аргумент-Ident как
    // value-read (репорт-дедуп на узле внутри exprType). Составные аргументы уже прочитаны
    // при своей типизации (вложенные операнды) — здесь только верхний слой-Ident.
    if (call.m_args) {
        for (const auto& a : *call.m_args) {
            if (a && a->kind() == ParserToken::Kind::Ident) {
                const TypeId _argRead = m_actx.facts().exprType(*a);
                (void)_argRead; // [[nodiscard]]; результат не нужен — важна проверка чтения
            }
        }
    }
    // Многоточие `f(a, ... expr ...)` / `f(a, ...)`: структурные правила + разворот списка
    // аргументов ЕДИНЫМ примитивом (semantic/ellipsis) - кодоген многоточия не видит.
    analyzeCallFilling(call, calleeSymbol);
    return;
}

// Явная функциональная форма instance-метода `X::m(x, args)` ([call.single-resolver]): получатель — первый аргумент;
// разрешение единым ядром instance-метода на узлах вызова и получателя; `boundArguments` полной
// арности (слот 0 — получатель). true — форма распознана и обработана (успех или диагностика).
bool CallTyper::typeQualifiedInstanceCall(CallExpr& call, TypeId expectedReturn) {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const std::string_view calleeText = requiredText(*call.m_callee);
    const auto* calleeIdent = call.m_callee->as<IdentName>();
    // Владелец-тип квалифицированной формы материализован name resolution ([call.single-entity-and-axes]).
    if (calleeIdent == nullptr || calleeIdent->resolvedStaticOwner == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId owner = calleeIdent->resolvedStaticOwner;
    const std::string_view memberName = utils::shortNameOf(calleeText);
    const TypeReadModel& treg = m_actx.registry().read();
    const TypeId ownerCanon = treg.store().desugaredTypeId(owner);
    const std::optional<MethodRef> inst = ownerCanon != INVALID_TYPE_ID ? treg.methods().findMethodInfo(ownerCanon, memberName) : std::nullopt;
    const std::optional<MethodRef> stat = ownerCanon != INVALID_TYPE_ID ? treg.methods().findStaticMethodInfo(ownerCanon, memberName) : std::nullopt;
    if (!inst.has_value() || inst->key.isStatic) {
        return false;
    }
    if (stat.has_value()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionQualifiedAmbiguous, call.range(), calleeText);
        failCall(call);
        return true;
    }
    if (!call.m_args || call.m_args->empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionConflictArgs, call.range(), calleeText);
        failCall(call);
        return true;
    }
    const AstNodeBase* receiverNode = ast::argumentValueAt(call, 0);
    if (receiverNode == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionConflictArgs, call.range(), calleeText);
        failCall(call);
        return true;
    }
    const TypeId receiverType = treg.store().desugaredTypeId(m_actx.facts().exprType(*receiverNode));
    // [fact.single-derivation]: уже разрешённый `MethodRef` передаётся ядру instance-метода (без повторного поиска).
    m_core.typer().typeExplicitInstanceCall(call, receiverNode, receiverType, *inst, expectedReturn);
    return true;
}

// [call.single-resolver]: лексический поиск в теле типа — член скрывает внешнее имя (C++-модель): неквалифицированный
// `m(args)` в теле типа, если у типа-тела объявлен instance-метод `m`, разрешается ОБЩИМ
// method-путём (`resolveCall`), а не свободной функцией. true — вызов обработан.
bool CallTyper::typeImplicitMemberCallIfAny(CallExpr& call, TypeId expectedReturn) {
    if (!m_actx.namespaces().hasImplicitReceiver()) {
        return false;
    }
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident || call.m_callee->as<IdentName>()->isTypeName() ||
        utils::isQualifiedName(requiredText(*call.m_callee))) {
        return false;
    }
    const TypeId bodyOwner = m_actx.namespaces().currentTypeBodyId();
    if (bodyOwner == INVALID_TYPE_ID) {
        return false;
    }
    const std::optional<MethodRef> implicitMember = m_actx.ctx().readTypes().methods().findMethodInfo(bodyOwner, requiredText(*call.m_callee));
    if (!implicitMember.has_value() || implicitMember->key.isStatic) {
        return false;
    }
    m_core.typer().typeImplicitMemberCall(call, bodyOwner, *implicitMember, expectedReturn);
    return true;
}

// Конструктор record-класса: разрешается единым резолвером перегрузок (включая односимвольные
// литералы `C("Z")` → ctor-`Char` и ковариантность ссылок). Выбранная сигнатура задаёт
// приведение аргументов (`materializeArgCasts`). Без объявленного конструктора позиционная
// агрегатная конструкция валидируется семантикой (`checkPositionalAggregate`).
void CallTyper::resolveConstructorCall(CallExpr& call, TypeId denotedCanonical, TypeId targetType) {
    if (!call.m_args) {
        return;
    }
    const AstNodeBase* decl = m_actx.types().declarationNodeOf(denotedCanonical);
    // `C ::= :Class {...}` — это `TypeDecl` (Binary: left = имя, right = запись типа); саму запись
    // берём из правого узла. Нативные/иные объявления без записи — не ctor-контейнеры.
    if (decl != nullptr && decl->kind() == ParserToken::Kind::TypeDecl) {
        const auto* alias = decl->as<Binary>();
        decl = (alias != nullptr) ? alias->m_right.get() : nullptr;
    }
    if (decl == nullptr || decl->kind() != ParserToken::Kind::StructDecl) {
        // Native-класс/шаблон: конструктор-член в MethodTable под именем типа.
        const TypeReadModel& reg = m_actx.ctx().readTypes();
        const TypeId d = reg.store().desugaredTypeId(denotedCanonical);
        if (d == INVALID_TYPE_ID || !(reg.store().isNativeClassType(d) || reg.store().isNativeTemplateType(d))) {
            return;
        }
        const bool hasNamed = ast::hasNamedArguments(call);
        const ResolvedBoundConstructor resolved = resolveNativeConstructorBound(m_actx, d, *call.m_args, call.range());
        if (resolved.resolved()) {
            applyResolvedConstructor(m_actx, call, resolved);
            m_container.materializeCallArrayLiterals(call, resolved.signature());
            checkNonConstNativeRefArguments(m_actx, call, resolved.signature());
            return;
        }
        if (!hasNamed) {
            if (resolved.hasFailureReason()) {
                reportConstructorFailure(m_actx, resolved);
                failCall(call);
            }
            return;
        }
        if (!resolved.candidateSignatures.empty()) {
            reportConstructorFailure(m_actx, resolved);
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, call.range(), reg.printer().typeNameOf(d));
        }
        failCall(call);
        return;
    }
    const TypeId ctorTarget = targetType != INVALID_TYPE_ID ? targetType : denotedCanonical;
    const ResolvedBoundConstructor resolved = resolveRecordConstructorBound(m_actx, denotedCanonical, *call.m_args, call.range(), ctorTarget);
    if (!resolved.resolved()) {
        bool aggregateInitialized = false;
        if (resolved.hasFailureReason() || (resolved.ambiguous() && !resolved.candidateSignatures.empty())) {
            reportConstructorFailure(m_actx, resolved);
        } else if (resolved.candidateSignatures.empty() && ast::hasNamedArguments(call)) {
            // Нет объявленного конструктора, но есть named-аргументы: агрегатная инициализация полей.
            const TypeReadModel& reg = m_actx.ctx().readTypes();
            if (reg.store().isRecordTemplate(ctorTarget)) {
                const std::string what = std::format("aggregate initialization of '{}'", reg.printer().typeNameOf(ctorTarget));
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedConstructor, call.range(), what);
                failCall(call);
                return;
            }
            if (!m_actx.ctx().target().supportsCppStandard(cppFeatureMinStandard(CppFeature::DesignatedInitializer))) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCppStandardTooLow, call.range(), "designated initializer",
                                                cppStandardSpelling(cppFeatureMinStandard(CppFeature::DesignatedInitializer)),
                                                m_actx.ctx().target().targetInfo().cpp_standard);
                failCall(call);
                return;
            }
            std::vector<std::pair<std::string, const AstNodeBase*>> raw;
            for (const auto& arg : *call.m_args) {
                if (!arg) {
                    continue;
                }
                const ast::SyntaxArgumentView view = ast::syntaxArgumentViewOf(arg);
                raw.emplace_back(std::string(view.name), view.value);
            }
            AggregateFieldBinding binding = bindAggregateFields(m_actx, denotedCanonical, raw);
            if (!binding.ok) {
                const std::string what = std::format("aggregate initialization of '{}'", reg.printer().typeNameOf(denotedCanonical));
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, call.range(), what,
                                                formatAggregateFieldBindingError(binding));
                failCall(call);
                return;
            }
            applyAggregateInitialization(call, std::move(binding.boundArguments));
            aggregateInitialized = true;
        }
        if (!aggregateInitialized && !ast::callSiteOf(call).callee().isValid()) {
            // Объявленного конструктора нет (позиционная агрегатная конструкция): арность/типы
            // полей проверяет семантика (fail-closed), форма — агрегатная, без callable
            // ([call.single-entity-and-axes]/[diag.fail-closed]/[codegen.not-validator]).
            std::vector<const AstNodeBase*> positionalValues;
            positionalValues.reserve(call.m_args ? call.m_args->size() : 0);
            for (std::size_t i = 0; call.m_args && i < call.m_args->size(); ++i) {
                positionalValues.push_back(ast::argumentValueAt(call, i));
            }
            const PositionalAggregateFailure failure = checkPositionalAggregate(m_actx, ctorTarget, positionalValues);
            if (failure.failed()) {
                reportPositionalAggregateFailure(m_actx, call.range(), ctorTarget, failure);
                failCall(call);
                return;
            }
            applyAggregateSelection(call);
        }
        return;
    }
    applyResolvedConstructor(m_actx, call, resolved);
    m_container.materializeCallArrayLiterals(call, resolved.signature());
    checkNonConstNativeRefArguments(m_actx, call, resolved.signature());
}

// Вызов TrustLang-функции по имени: набор перегрузок, named/default binding, многоточие,
// generic-унификация и метаданные узла. true - вызов обработан (успех или диагностика),
// вызывающему нужно вернуться; false - это не вызов TrustLang-функции.
bool CallTyper::typeTrustFunctionCall(CallExpr& call, const Symbol& s, TypeId expectedReturn) {
    // TrustLang-функция: перегрузку разрешает АНАЛИЗАТОР ВСЕГДА (в т.ч. при единственной
    // сигнатуре) - выбор сигнатуры, тип результата и допустимость аргументов определяет
    // компилятор, а не C++-слой. Набор из одной сигнатуры - вырожденный случай.
    std::vector<TypeId> sigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    // [call.scope-aware-bounds]: кандидаты свободных функций для границ типовых параметров — из лексической области
    // объявления ограниченной сущности (definition-site), без ADL.
    BoundExtensionScope boundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const EllipsisInfo einfo = scanCallEllipsis(call);
    const bool anyDefaults = symbolHasAnyDefault(m_actx.ctx().readTypes().callables(), s);
    const bool named = ast::hasNamedArguments(call);
    const CallableRegistry& callables = m_actx.ctx().readTypes().callables();
    const auto candidateIsTemplateAware = [&](TypeId sig, std::size_t i) {
        return i < s.overloads.size() && callableCandidateIsTemplateAware(m_actx.ctx().readTypes(), callables, sig, INVALID_TYPE_ID, s.overloads[i]);
    };
    if (einfo.form != EllipsisForm::None) {
        bool anyGeneric = false;
        for (std::size_t i = 0; i < sigs.size(); ++i) {
            if (candidateIsTemplateAware(sigs[i], i)) {
                anyGeneric = true;
                break;
            }
        }
        if (acceptCallEllipsis(m_actx, call, einfo, CallEllipsisForm::kFunction, named || anyDefaults, anyGeneric, sigs.size(), requiredText(*call.m_callee))) {
            const CallOutcome out = makeSoleOutcome(m_actx.registry(), s.overloads.front(), sigs.front(), directFunctionAxes());
            // Аргументы-многоточие раскрываются общим `analyzeCallFilling` ниже; проверка
            // non-const ref-привязок по ним неприменима до раскрытия.
            (void)finishCallForm(call, out, nullptr, std::nullopt, /*checkNativeRefs=*/false);
        } else {
            failCall(call);
        }
        // Многоточие раскрывает тот же единый примитив (в т.ч. для уже материализованного выбора).
        analyzeCallFilling(call, &s);
        return true;
    }
    // ЕДИНЫЙ не-ellipsis путь: named/default — только стадия binding того же конвейера
    // (каждый кандидат биндится по своим метаданным; default-слоты не участвуют в выводе).
    CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes(), callables, s, sigs);
    resolveNamedCallSelection(call, candidateSet, CallSubject{CallDiagnosticForm::kFunction, requiredText(*call.m_callee)}, expectedReturn,
                              named || anyDefaults, boundFreeExtensions);
    return true;
}

TypeId CallTyper::finishCallForm(CallExpr& call, const CallOutcome& out, const AstNodeBase* declNodeHint,
                                 std::optional<std::vector<BoundArgument>> boundBinding, bool checkNativeRefs) {
    const FinalizedCall finalized = finalizeCallSite(m_actx, call, out, CallFinishingSpec{declNodeHint, std::move(boundBinding), checkNativeRefs});
    if (finalized.effectiveSignature == INVALID_TYPE_ID) {
        failCall(call);
        return INVALID_TYPE_ID;
    }
    const DeclId chosenId = out.decl();
    const AstNodeBase* chosenNode = chosenId.isValid() ? m_actx.ctx().declNodes().find(chosenId) : nullptr;
    if (chosenNode == nullptr || !chosenNode->is<FuncDecl>()) {
        call.callResolution.clearTemplateArguments();
    }
    m_container.materializeCallArrayLiterals(call, finalized.effectiveSignature);
    m_actx.facts().setExprType(&call, finalized.returnType);
    return finalized.returnType;
}

TypeId CallTyper::finishCall(CallExpr& call, const CallOutcome& out, std::vector<BoundArgument> boundNodes) {
    const TypeReadModel& read = m_actx.registry().read();
    const auto* fullFd = read.store().getTypeDataAs<FunctionTypeData>(read.store().desugaredTypeId(out.effectiveSignature()));
    // Инвариант free-extension: получатель — параметр 0 сигнатуры (boundArguments/argumentCasts
    // идут с позиции 0 и включают его).
    EXPECT(fullFd != nullptr && !fullFd->paramTypes.empty() && "free extension signature must include receiver parameter");
    if (fullFd == nullptr || fullFd->paramTypes.empty()) {
        failCall(call);
        return INVALID_TYPE_ID;
    }
    return finishCallForm(call, out, nullptr, std::move(boundNodes));
}

// Вызов значения record/native-класса с объявленным оператором `()` (набор сигнатур,
// перегрузка/арность/многоточие, результат). true - обработка ПРЕРВАНА диагностикой
// (вызывающий обязан вернуться); false - вызова оператора нет либо он успешно типизирован
// (общие проверки аргументов выполняются ниже).
bool CallTyper::typeCallOperator(CallExpr& call, const Symbol* calleeSymbol) {
    // Вызов ЗНАЧЕНИЯ record/native-класса с объявленным оператором `()`: результат = его
    // returnType, арность/многоточие проверяются как у метода. Без `()` - явная ошибка
    // (не откладываем на C++). Не перехватываем: (1) именованные функции/значения
    // функционального типа (обработаны выше), (2) вызов-КОНСТРУКТОР по имени типа (`MyStr(...)`).
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        TypeSystem& reg = m_actx.registry();
        const Symbol* calleeSym = calleeSymbol;
        // Callee обозначает тип — материализованный факт (`IdentName::resolvedTypeId`); если обход
        // ещё не записал его, используем уже разрешённый символ (shadowing учитывается).
        TypeId calleeType = call.m_callee->as<IdentName>()->resolvedTypeId;
        if (calleeType == INVALID_TYPE_ID && calleeSym != nullptr) {
            calleeType = m_actx.types().typeNameOfSymbol(*calleeSym);
            if (calleeType != INVALID_TYPE_ID) {
                m_actx.types().recordTypeName(*call.m_callee, calleeType);
            }
        }
        const bool isTypeName = calleeType != INVALID_TYPE_ID;
        const bool isNamedCallable = calleeSym != nullptr && ((calleeSym->decl != nullptr && calleeSym->decl->kind() == ParserToken::Kind::FuncDecl) ||
                                                              reg.read().store().getTypeDataAs<FunctionTypeData>(calleeSym->type.getTypeId()) != nullptr);
        const TypeId ct = (calleeSym != nullptr) ? calleeSym->type.getTypeId() : INVALID_TYPE_ID;
        const TypeId ctc = (ct != INVALID_TYPE_ID) ? reg.read().store().desugaredTypeId(ct) : INVALID_TYPE_ID;
        // Тип-владелец оператора — ЕДИНЫЙ предикат (`isUserOperatorType`, [fact.owner]): вторая классификация
        // record/native/native-template запрещена.
        const bool userLike = semantic::isUserOperatorType(reg.read(), ctc);
        if (userLike && !isNamedCallable && !isTypeName) {
            const auto opInfo = reg.read().methods().findMethodInfo(ctc, op::callFunctionName());
            if (!opInfo) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeHasNoOperator, call.range(), reg.read().printer().typeNameOf(ctc), "()");
                failCall(call);
                return true;
            }
            // `()`: ВСЕГДА через ЕДИНЫЙ конвейер (как member-форма); native single-signature не обходится.
            // Эффективные сигнатуры (включая типовые аргументы native-template) - общий примитив.
            const std::vector<TypeId> opSigs = effectiveMethodSignatures(reg, ctc, *opInfo);
            const std::string opTypeName = std::string(reg.read().printer().typeNameOf(ctc));
            if (std::find(opSigs.begin(), opSigs.end(), INVALID_TYPE_ID) != opSigs.end()) {
                // Неинстанцируемая сигнатура нативного шаблона: кандидат с INVALID-сигнатурой
                // запрещён контрактом resolveCallSite — явная диагностика ([diag.fail-closed]).
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfNative, call.range(), "()", opTypeName);
                failCall(call);
                return true;
            }
            const EllipsisInfo einfo = scanCallEllipsis(call);
            const bool hasEllipsisOp = einfo.form != EllipsisForm::None;
            const bool opNamed = ast::hasNamedArguments(call);
            const bool opAnyDefaults = methodHasAnyDefault(*opInfo);
            const bool bindNamedOrDefaults = opNamed || opAnyDefaults;
            // Собственные типовые параметры оператора `()` (`<T> _call_(...)`): выбор требует
            // унификации (template-aware), как у свободных generic-функций.
            bool opIsGeneric = false;
            for (std::size_t i = 0; i < opSigs.size(); ++i) {
                const DeclId entryDecl = i < opInfo->entries.size() ? opInfo->entries[i].decl : DeclId{};
                if (callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), opSigs[i], ctc, entryDecl)) {
                    opIsGeneric = true;
                    break;
                }
            }
            // Единая политика многоточия (классификация + форменная диагностика, [fact.single-derivation]).
            if (hasEllipsisOp &&
                !acceptCallEllipsis(m_actx, call, einfo, CallEllipsisForm::kOperatorMember, opNamed || opAnyDefaults, opIsGeneric, opSigs.size(), opTypeName)) {
                failCall(call);
                return true;
            }
            const std::string opSymbol(op::symbolOfFunction(op::callFunctionName()));
            const std::vector<TypeId> bindArgTypes = callArgTypes(m_actx, call);
            // Единственная сигнатура: точная диагностика арности - текст ПРИНАДЛЕЖИТ форме
            // (variadic допускает хвост, поэтому сравнивается нижняя граница). Это форменная
            // диагностика (сообщение называет оператор и тип-владельца), а не второй выбор:
            // правило арности — единый предикат `signatureAcceptsArgCount` ([fact.single-derivation]),
            // а решение о выборе всё равно принимает `resolveCall` ниже.
            if (opSigs.size() == 1 && !bindNamedOrDefaults && !hasEllipsisOp) {
                const auto* only = reg.read().store().getTypeDataAs<FunctionTypeData>(opSigs.front());
                if (only != nullptr && !signatureAcceptsArgCount(*only, bindArgTypes.size())) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorOfType, call.range(), opTypeName, only->paramTypes.size(),
                                                    bindArgTypes.size());
                    failCall(call);
                    return true;
                }
            }
            const std::vector<AstNodePtr> emptyArgs;
            const auto& rawArgs = call.m_args ? *call.m_args : emptyArgs;
            // Операнды сайта: получатель первым (`ctc`), далее объявленные аргументы как записи сайта
            // (тип+узел); `rawArgs` — сырые узлы для binding (named/default) единого резолвера.
            std::vector<CallArgSite> sites;
            sites.reserve(1 + rawArgs.size());
            sites.push_back(CallArgSite{ctc, nullptr, INVALID_TYPE_ID});
            for (const AstNodePtr& raw : rawArgs) {
                sites.push_back(makeCallArgSite(m_actx, ast::callArgumentValueOf(raw.get())));
            }
            const auto out = semantic::resolveUserOperator(m_actx, opSymbol, op::Arity::kCall, sites, &rawArgs, /*postfix=*/false, call.range(),
                                                           CallDiagnosticForm::kOperatorMember, opTypeName, CallOwnerStyle::kOfType);
            if (!out.has_value()) {
                failCall(call);
                return true;
            }
            const TypeId opSig = getUnqualifiedType(out->effectiveSignature());
            const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(opSig);
            EXPECT(fd != nullptr && "call-operator: '()' must have a function type");
            if (hasEllipsisOp) {
                if (!validateEllipsis(einfo, call, m_actx, "call arguments")) {
                    discardCallEllipsisElements(call);
                    failCall(call);
                    return true;
                }
                if (!expandCallEllipsis(call, m_actx, einfo, fd->paramTypes, fd->variadicType != INVALID_TYPE_ID)) {
                    failCall(call);
                    return true;
                }
            }
            // Успешный оператор не прерывает общий путь (аргументный проход/`analyzeCallFilling` ниже).
            (void)finishCallForm(call, *out);
        }
    }
    return false;
}

void CallTyper::typeStaticMemberCall(CallExpr& call, const Symbol& s, TypeId expectedReturn) {
    if (!acceptCallEllipsis(m_actx, call, scanCallEllipsis(call), CallEllipsisForm::kUnsupported, false, false, 1, "static member call")) {
        failCall(call);
        return;
    }
    const CallAxes staticAxes = qualifiedStaticAxes();
    const std::vector<TypeId> sigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    const FuncDecl* fdecl = (s.decl != nullptr && s.decl->is<FuncDecl>()) ? s.decl->as<FuncDecl>() : nullptr;
    // Владелец статического члена — факт выбора (`selection.methodOwner`): кодоген проецирует
    // `<Owner>::<member>` по нему и не выводит владельца из текста callee ([call.single-entity-and-axes]).
    TypeId staticOwner = INVALID_TYPE_ID;
    if (const auto* calleeIdent = (call.m_callee != nullptr) ? call.m_callee->as<IdentName>() : nullptr; calleeIdent != nullptr) {
        staticOwner = calleeIdent->resolvedStaticOwner;
    }
    if (staticOwner == INVALID_TYPE_ID && fdecl != nullptr) {
        staticOwner = fdecl->m_nativeOwner;
    }
    // [call.scope-aware-bounds]: scope-aware границы типовых параметров статического члена — область ОБЪЯВЛЕНИЯ члена.
    BoundExtensionScope memberBoundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider memberFreeExtensions = memberBoundScope.provider();
    const bool named = ast::hasNamedArguments(call);
    const bool anyDefaults = symbolHasAnyDefault(m_actx.ctx().readTypes().callables(), s);
    const CallableRegistry& callables = m_actx.ctx().readTypes().callables();
    const bool bindNamedOrDefaults = named || anyDefaults;
    CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes(), callables, s, sigs, staticAxes, nullptr, staticOwner);
    if (!bindNamedOrDefaults) {
        const bool anyTemplateAware =
            std::any_of(candidateSet.entries.begin(), candidateSet.entries.end(), [](const CallCandidate& c) { return c.templateAware; });
        if (!anyTemplateAware && std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
            // Неинстанцируемая сигнатура native-шаблона: единая диагностика по типу-владельцу.
            const std::string ownerLabel =
                staticOwner != INVALID_TYPE_ID ? std::string(m_actx.ctx().readTypes().printer().typeNameOf(staticOwner)) : std::string{};
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMethodOf, call.range(),
                                            std::string(utils::shortNameOf(requiredText(*call.m_callee))), ownerLabel);
            failCall(call);
            return;
        }
    }
    resolveNamedCallSelection(call, candidateSet, CallSubject{CallDiagnosticForm::kStaticMember, requiredText(*call.m_callee)}, expectedReturn,
                              bindNamedOrDefaults, memberFreeExtensions, s.decl);
}

bool CallTyper::typeNativeCall(CallExpr& call, const Symbol& s, const FuncDecl* fdecl, TypeId expectedReturn) {
    if (!acceptCallEllipsis(m_actx, call, scanCallEllipsis(call), CallEllipsisForm::kUnsupported, false, false, 1, "native function")) {
        failCall(call);
        return true;
    }
    BoundExtensionScope boundScope = BoundExtensionScope::forSymbol(m_actx, s);
    const BoundFreeExtensionProvider boundFreeExtensions = boundScope.provider();
    const bool named = ast::hasNamedArguments(call);
    const bool anyDefaults = symbolHasAnyDefault(m_actx.ctx().readTypes().callables(), s);
    const std::vector<TypeId> nativeSigs = overloadSignatures(m_actx.ctx().readTypes().callables(), s);
    // C++-имя нативного символа: целевой факт объявления (или имя символа), без разбора в предикате.
    const auto nativeSymbolCppName = [&]() -> std::string {
        std::string cppName;
        if (fdecl != nullptr) {
            cppName = std::string(m_actx.ctx().declCppFacts().cppNameOf(fdecl->declId()));
        }
        return cppName.empty() ? std::string(s.name) : cppName;
    };
    const auto reportUnqualifiedNativeOverload = [&]() {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOverloaded, call.range(), requiredText(*call.m_callee));
        failCall(call);
    };
    const bool bindNamedOrDefaults = named || anyDefaults;
    // Перегрузка допустима только у C++-символа (квалифицированное имя). Символ C-линковки
    // (`extern "C"`, имя без '::') перегружать НЕЛЬЗЯ: у всех сигнатур одно C++-имя.
    if (s.overloads.size() > 1 && !utils::isQualifiedName(nativeSymbolCppName())) {
        reportUnqualifiedNativeOverload();
        return true;
    }
    // ЕДИНЫЙ путь для перегрузки/именованных аргументов: bind-стадия и один конвейер выбора.
    if (bindNamedOrDefaults || s.overloads.size() > 1) {
        CallCandidateSet candidateSet = symbolCallCandidates(m_actx.ctx().readTypes(), m_actx.ctx().readTypes().callables(), s, nativeSigs);
        const CallDiagnosticForm form = bindNamedOrDefaults ? CallDiagnosticForm::kFunction : CallDiagnosticForm::kNativeFunction;
        resolveNamedCallSelection(call, candidateSet, CallSubject{form, requiredText(*call.m_callee)}, expectedReturn, bindNamedOrDefaults,
                                  boundFreeExtensions);
        return true;
    }
    // Единственная сигнатура нативной функции: вырожденный набор кандидатов проходит через
    // единый финишер (CallSelection + CallResolution): эффективная сигнатура и идентичность
    // выбранного объявления материализуются всегда. Целевые C++-преобразования аргументов
    // остаются делегированными целевому контракту ([fact.delegated]), поэтому конвейер
    // ранжирования (он проверил бы конверсии аргументов trust-моделью) здесь НЕ применяется;
    // форменная предпроверка арности остаётся единственной — по единому предикату
    // `signatureAcceptsArgCount` (variadic допускает хвост), сообщение то же, что у единого маппинга.
    if (const TypeId singleRaw = s.type.getTypeId(); singleRaw != INVALID_TYPE_ID && s.overloads.size() == 1) {
        const TypeId singleSig = getUnqualifiedType(singleRaw);
        const auto* singleFd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(m_actx.ctx().readTypes().store().desugaredTypeId(singleSig));
        if (singleFd != nullptr) {
            const std::size_t nargs = call.m_args ? call.m_args->size() : 0;
            if (!signatureAcceptsArgCount(*singleFd, nargs)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, call.range(),
                                                std::format("native function '{}'", requiredText(*call.m_callee)), nargs);
                failCall(call);
                return true;
            }
            const CallOutcome out = makeSoleOutcome(m_actx.registry(), s.overloads.front(), singleSig);
            (void)finishCallForm(call, out, s.decl);
            return true;
        }
    }
    return false;
}

// Многоточие в аргументах ВЫЗОВА ФУНКЦИИ (`... expr ...` / `...`): резолв сигнатуры + ЕДИНЫЙ

void CallTyper::analyzeCallFilling(CallExpr& call, const Symbol* sym) {
    const EllipsisInfo info = scanCallEllipsis(call);
    if (info.form == EllipsisForm::None) {
        return;
    }
    // Структурные правила (единственное, последнее) - ДО резолва сигнатуры: форма проверяется
    // независимо от вызываемого.
    if (!validateEllipsis(info, call, m_actx, "call arguments")) {
        discardCallEllipsisElements(call);
        return;
    }
    // Сигнатура: именованная функция или значение функционального типа (`sym` — уже разрешённый
    // символ callee, однократный `resolveSimple`).
    // Сигнатура: для ПЕРЕГРУЖЕННОГО имени - выбранная семантикой (ast::callSiteOf(call).effectiveSignature());
    // иначе - единственная сигнатура символа.
    const FunctionTypeData* fd = nullptr;
    if (ast::callSiteOf(call).effectiveSignature() != INVALID_TYPE_ID) {
        fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(call).effectiveSignature());
    } else if (sym && sym->type.getTypeId() != INVALID_TYPE_ID) {
        fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sym->type.getTypeId());
    }
    if (fd == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallArguments, call.range());
        discardCallEllipsisElements(call);
        return;
    }
    (void)expandCallEllipsis(call, m_actx, info, fd->paramTypes, fd->variadicType != INVALID_TYPE_ID);
}

} // namespace trust
