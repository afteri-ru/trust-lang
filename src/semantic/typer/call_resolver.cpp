#include "semantic/typer/call_resolver.hpp"

#include "ast/ident_name.hpp"
#include "ast/value_slots.hpp"
#include "location/decl_node_index.hpp"
#include "semantic/diag.hpp"
#include "symbols/symbol_table.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/call/overload_resolve.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace trust {

namespace call_resolver_detail {

void reportOperatorAmbiguous(AnalysisContext& actx, const OperatorFailureInfo& op, MapperRange range, std::span<const CallCandidate> candidates,
                             const OverloadResolution& resolution) {
    const TypeReadModel& reg = actx.registry().read();
    const auto ambiguousSig = [&resolution](TypeId sig) {
        return std::find(resolution.ambiguous.begin(), resolution.ambiguous.end(), getUnqualifiedType(sig)) != resolution.ambiguous.end();
    };
    bool memberAmbiguous = false;
    bool freeAmbiguous = false;
    for (const CallCandidate& cand : candidates) {
        if (!ambiguousSig(cand.signature)) {
            continue;
        }
        // Member/free классифицируется по факту выбора владельца кандидата (`methodOwner`, [call.single-entity-and-axes]),
        // а не по побочному полю ранжирования (`implicitObject`).
        (cand.methodOwner != INVALID_TYPE_ID ? memberAmbiguous : freeAmbiguous) = true;
    }
    if (memberAmbiguous && freeAmbiguous) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIs, range, op.symbol, reg.printer().typeNameOf(op.receiver));
        return;
    }
    // Оператор может иметь произвольное число операндов (`_setitem_` = получатель + индексы + значение),
    // поэтому форма диагностики выбирается по числу операндов, а не ограничивается 1–2 (иначе ICE на
    // пользовательском вводе, [ice.only-unreachable]).
    EXPECT(!op.operands.empty() && "resolveUserOperator: ambiguous diagnostic requires at least one operand");
    if (op.operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguous, range, op.symbol, reg.printer().typeNameOf(op.operands.front()));
        return;
    }
    if (op.operands.size() == 2) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguousFor, range, op.symbol, reg.printer().typeNameOf(op.operands[0]),
                                      reg.printer().typeNameOf(op.operands[1]));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, std::format("operator '{}'", op.symbol), resolution.ambiguous.size());
}

void reportOperatorNoMatch(AnalysisContext& actx, const OperatorFailureInfo& op, MapperRange range) {
    const TypeReadModel& reg = actx.registry().read();
    EXPECT(!op.operands.empty() && "resolveUserOperator: no-match diagnostic requires at least one operand");
    if (op.operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNo, range, op.symbol, reg.printer().typeNameOf(op.operands.front()));
        return;
    }
    if (op.operands.size() == 2) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatching, range, op.symbol, reg.printer().typeNameOf(op.operands[0]),
                                      reg.printer().typeNameOf(op.operands[1]));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, range, std::format("operator '{}'", op.symbol),
                                  op.operands.size());
}

} // namespace call_resolver_detail

namespace call_resolver_detail {

/// Диагностика неуспеха разрешения вызова: ЕДИНЫЙ маппинг `OverloadResolution::Failure →
/// диагностика` для всех форм вызова ([call.single-resolver]/[fact.single-derivation]). `sigs` — сигнатуры кандидатов для notes;
/// `candidates` — записи кандидатов (нужны операторной форме неоднозначности; пусто — форма
/// без операторного сайта, напр. конструкторы).
void reportCallFailureImpl(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const TypeId> sigs,
                           std::span<const CallCandidate> candidates, const ArgumentBindingFailure& bindingFailure) {
    const TypeReadModel& reg = actx.registry().read();
    const OperatorFailureInfo* op = site.operatorInfo();
    const CallDiagnosticForm form = site.subject().form;
    // Строка субъекта строится ЛЕНИВО (только в диагностике). Формы явные ([fact.single-derivation]/[fact.owner]): `kOperator` —
    // операторная форма с операндами (диагностика по операндам), `kOperatorMember` — member-only
    // форма (`[]`/`()`) с сообщениями по типу-владельцу; готовых текстов-каналов нет.
    std::string what = site.subject().format();
    const bool operatorForm = form == CallDiagnosticForm::kOperator && op != nullptr;
    const std::string subject = operatorForm ? std::string(op->symbol) : what;
    const auto failedParamName = [&]() -> std::string {
        return r.failedParam != INVALID_TYPE_ID ? std::string(reg.store().templateParamName(r.failedParam)) : std::string{};
    };
    const auto reportNoMatch = [&]() {
        if (operatorForm) {
            call_resolver_detail::reportOperatorNoMatch(actx, *op, site.range());
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, site.range(), what, site.argCount());
        }
    };

    if (!r.ambiguous.empty()) {
        DiagnosticEntry* entry = nullptr;
        if (operatorForm) {
            call_resolver_detail::reportOperatorAmbiguous(actx, *op, site.range(), candidates, r);
        } else {
            // Общий/форменный overload-амбигуа: единый текст `call to overloaded <what> is ambiguous`.
            entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, site.range(), what, r.ambiguous.size());
        }
        attachCharLiteralAmbiguityFixits(actx, entry, sigs, r.ambiguous, site.charSites());
        reportOverloadCandidates(actx, site.range(), sigs, what, r.ambiguous);
        return;
    }
    if (bindingFailure.failed()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, site.range(), what,
                                      formatArgumentBindingFailure(bindingFailure, what));
        reportOverloadCandidates(actx, site.range(), sigs, what);
        return;
    }
    // Единый маппинг `Failure → диагностика` ([fact.single-derivation]): операторная форма различается только
    // сообщением/субъектом; структура выбора причины — одна (`reportChoice`).
    const auto reportChoice = [&](auto&& whenOperator, auto&& whenGeneric) {
        if (operatorForm) {
            whenOperator();
        } else {
            whenGeneric();
        }
    };
    switch (r.failure) {
    case OverloadResolution::Failure::Conflict:
        reportChoice([&] { actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduce, site.range(), subject); },
                     [&] { actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameter, site.range(), what); });
        break;
    case OverloadResolution::Failure::Unbound: {
        const std::string param = failedParamName();
        reportChoice(
            [&] {
                if (!param.empty()) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplate, site.range(), param, subject);
                } else {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameters, site.range(), subject);
                }
            },
            [&] {
                if (semantic::isTypeSetParam(reg, r.failedParam)) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceThe, site.range(), what);
                } else if (!param.empty()) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameterFor, site.range(), param, what);
                } else {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParametersFor, site.range(), what);
                }
            });
        break;
    }
    case OverloadResolution::Failure::BoundViolation: {
        const std::string param = failedParamName();
        reportChoice(
            [&] {
                if (!r.failureDetail.empty()) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNot, site.range(), subject, r.failureDetail);
                } else {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoes, site.range(), subject);
                }
            },
            [&] {
                if (!r.failureDetail.empty()) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, site.range(), what, r.failureDetail);
                } else if (semantic::isTypeSetParam(reg, r.failedParam)) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentType, site.range(), what);
                } else if (!param.empty()) {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgumentDoes, site.range(), param, what);
                } else {
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgument, site.range(), what);
                }
            });
        break;
    }
    case OverloadResolution::Failure::ReturnPack:
        reportChoice([&] { reportNoMatch(); }, [&] { actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInstantiate, site.range(), what); });
        break;
    case OverloadResolution::Failure::PackWithoutTemplate:
        reportChoice([&] { reportNoMatch(); }, [&] { actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallToRequires, site.range(), what); });
        break;
    case OverloadResolution::Failure::None:
    case OverloadResolution::Failure::NoMatch:
        reportNoMatch();
        break;
    }
    reportOverloadCandidates(actx, site.range(), sigs, what, r.ambiguous);
}

} // namespace call_resolver_detail

/// ЕДИНЫЙ маппинг `OverloadResolution::Failure → диагностика` для всех форм вызова ([call.single-resolver]/[fact.single-derivation]).
void reportCallFailure(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const CallCandidate> candidates,
                       const ArgumentBindingFailure& bindingFailure) {
    std::vector<TypeId> sigs;
    sigs.reserve(candidates.size());
    for (const CallCandidate& c : candidates) {
        if (c.signature != INVALID_TYPE_ID) {
            sigs.push_back(c.signature);
        }
    }
    call_resolver_detail::reportCallFailureImpl(actx, site, r, sigs, candidates, bindingFailure);
}

void reportCallFailureForSignatures(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const TypeId> sigs,
                                    const ArgumentBindingFailure& bindingFailure) {
    call_resolver_detail::reportCallFailureImpl(actx, site, r, sigs, {}, bindingFailure);
}

[[nodiscard]] CallResolutionFactsPolicy callResolutionFactPolicy(const TypeReadModel& reg, const CallOutcome& out) {
    CallResolutionFactsPolicy policy;
    const CallableOverload* record = out.decl().isValid() ? reg.callables().find(out.decl()) : nullptr;
    if (record == nullptr) {
        return policy;
    }
    // Производный факт «сигнатура содержит типовые параметры» вычисляется по сигнатуре
    // единственным владельцем (`types/call`), а не хранится вторым полем записи ([fact.owner]/[fact.single-derivation]).
    const bool hasTemplateParams = signatureHasTemplateParams(reg, record->signature);
    policy.writeTemplateArguments = hasTemplateParams;
    policy.explicitTemplateArgsRequiredOnTargetDirected = record->nativeCpp || hasTemplateParams;
    policy.nativeOverloadResolved = out.candidateCount > 1 && !hasTemplateParams;
    return policy;
}

/// ЕДИНЫЙ формирователь фактов `CallResolution` по результату конвейера ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]).
void writeCallResolutionFacts(CallResolution& resolution, const CallOutcome& out, const CallResolutionFactsPolicy& policy) {
    if (out.boundBinding.has_value()) {
        resolution.setBoundArguments(*out.boundBinding);
    }
    if (policy.writeTemplateArguments) {
        resolution.setTemplateArguments(out.templateArguments);
    }
    resolution.setExplicitTemplateArgsRequired(policy.explicitTemplateArgsRequiredOnTargetDirected && out.resolution.targetDirected);
    resolution.setNativeOverloadResolved(policy.nativeOverloadResolved);
}

/// Перепривязка `IdentName::resolvedDecl`/`moduleRef` именуемой формы callee к выбранному
/// объявлению ([call.single-entity-and-axes]); не именуемая форма — no-op.
void bindResolvedCalleeIdent(AnalysisContext& actx, CallExpr& call, DeclId decl, const AstNodeBase* declNodeHint) {
    if (call.m_callee == nullptr || !call.m_callee->is<IdentName>()) {
        return;
    }
    auto* ident = call.m_callee->as<IdentName>();
    const AstNodeBase* declNode = actx.ctx().declNodes().find(decl);
    if (declNode == nullptr) {
        declNode = declNodeHint;
    }
    if (declNode != nullptr) {
        ident->resolvedDecl = declNode;
        if (declNode->module.isValid() && declNode->module != actx.symbols().currentModule()) {
            ident->moduleRef = declNode->module;
        }
    }
}

/// ЕДИНЫЙ конвейер разрешения вызова: bind-стадия + один билдер + resolveCall + диагностика.
/// Кандидат несёт идентичность (`DeclId`, [call.single-entity-and-axes]); результат выбора —
/// идентичность, поэтому связь с исходным набором идёт по ключу, а не по позиции ([fact.no-ordinal-coupling]).
CallOutcome resolveCallSite(AnalysisContext& actx, const CallSite& site, std::span<const CallCandidate> candidates,
                            const BoundFreeExtensionProvider& freeExtensions) {
    CallOutcome out;
    const TypeReadModel& reg = actx.registry().read();
    std::vector<OverloadCandidate> selectable;
    selectable.reserve(candidates.size());
    // Привязанные аргументы — по идентичности кандидата ([fact.no-ordinal-coupling]: ключ, а не позиция).
    std::map<DeclId, BoundCallArguments> boundByIdentity;
    for (const CallCandidate& rec : candidates) {
        const TypeId sigCanon = rec.signature == INVALID_TYPE_ID ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rec.signature);
        // Инвариант кандидата — интернированный функциональный тип; та же политика, что в
        // `selectCallCandidate` ([diag.fail-closed]): молчаливый пропуск кандидата запрещён
        // (неинстанцируемая сигнатура обязана диагностироваться производителем набора).
        const auto* fd = sigCanon == INVALID_TYPE_ID ? nullptr : candidateFunctionType(reg, sigCanon);
        if (fd == nullptr) {
            continue;
        }
        const CallArgs& ca = rec.args != nullptr ? *rec.args : site.args();
        bool hasBound = false;
        std::vector<BoundArg> bound;
        // Метаданные параметров — из владельца записи по единой идентичности ([fact.owner]/[call.single-entity-and-axes]): указатель на
        // запись реестра живёт весь прогон, локальных копий/сырых указателей кандидат не несёт.
        const CallableOverload* recCallable = rec.decl.isValid() ? reg.callables().find(rec.decl) : nullptr;
        const CallableParamInfo* recordParams = recCallable != nullptr ? &recCallable->params : nullptr;
        if (site.bindArguments()) {
            const std::vector<AstNodePtr>* raw = ca.raw;
            EXPECT(raw != nullptr && "resolveCallSite: bound call site requires raw arguments");
            if (raw == nullptr) {
                continue;
            }
            const CallableParamInfo* params = recordParams;
            CallableParamInfo syntheticParams;
            if (params == nullptr) {
                // Без метаданных параметров именованная привязка невозможна (fail-closed);
                // позиционные аргументы связываются ОБЩИМ `bindCallArguments` по синтетическим
                // слотам без имён и default (единая реализация правил binding, [fact.single-derivation]).
                bool namedRejected = false;
                for (const auto& a : *raw) {
                    if (!ast::syntaxArgumentViewOf(a).name.empty()) {
                        if (!out.bindingFailure.failed()) {
                            out.bindingFailure.kind = ArgumentBindingFailureKind::kNamedWithoutMetadata;
                        }
                        namedRejected = true;
                        break;
                    }
                }
                if (namedRejected) {
                    continue;
                }
                syntheticParams.slots.reserve(fd->paramTypes.size());
                for (std::size_t k = 0; k < fd->paramTypes.size(); ++k) {
                    syntheticParams.slots.push_back(ParamSlot{std::string{}, false});
                }
                params = &syntheticParams;
            }
            ArgumentBindingFailure bindFailure;
            std::optional<BoundCallArguments> b = bindCallArguments(actx, *raw, *params, fd->variadicType != INVALID_TYPE_ID, &bindFailure);
            if (!b) {
                if (!out.bindingFailure.failed()) {
                    out.bindingFailure = std::move(bindFailure);
                }
                continue;
            }
            bound = std::move(b->args);
            hasBound = true;
        }
        OverloadCandidate cand;
        cand.identity = rec.decl;
        cand.declaredSig = rec.signature;
        cand.templateAware = rec.templateAware;
        cand.expectedReturn = site.expectedReturn();
        cand.implicitObject = rec.implicitObject;
        cand.preference = rec.preference;
        if (hasBound) {
            cand.allowDefaults = true;
            cand.requiredCount = recordParams != nullptr ? recordParams->requiredCount() : fd->paramTypes.size();
            for (std::size_t slot = 0; slot < bound.size(); ++slot) {
                const BoundArg& arg = bound[slot];
                const TypeId target = slot < fd->paramTypes.size() ? fd->paramTypes[slot] : fd->variadicType;
                TypeId argType = arg.type;
                if (arg.node != nullptr && arg.node->kind() == ParserToken::Kind::ArrayInit && target != INVALID_TYPE_ID &&
                    reg.store().isArrayType(getUnqualifiedType(target)) &&
                    semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*arg.node), target)) {
                    argType = target;
                }
                cand.arguments.push_back(OverloadArgument{argType, target, !arg.defaultDecl.isValid(), singleCharLiteralElementOfArg(actx, arg.node)});
            }
            boundByIdentity.emplace(rec.decl, BoundCallArguments{std::move(bound)});
        } else {
            cand.allowDefaults = rec.allowDefaults;
            cand.requiredCount = rec.requiredCount;
            const std::vector<TypeId> types = adaptedCandidateArgTypes(reg, rec.signature, ca.args);
            for (std::size_t i = 0; i < types.size(); ++i) {
                const TypeId ch = i < ca.args.size() ? ca.args[i].charLiteral : INVALID_TYPE_ID;
                cand.arguments.push_back(OverloadArgument{types[i], INVALID_TYPE_ID, true, ch});
            }
        }
        selectable.push_back(std::move(cand));
    }
    // Число фактически построенных кандидатов (участвующих в выборе): пропущенные (не функция /
    // отказ binding) кандидатами выбора не являются.
    out.candidateCount = selectable.size();
    out.resolution = resolveCall({actx.registry().read(), actx.registry().interner()}, selectable, freeExtensions);
    if (out.resolution.chosen != INVALID_TYPE_ID) {
        const CallCandidate* chosenRec = nullptr;
        for (const CallCandidate& rec : candidates) {
            if (rec.decl == out.resolution.chosenIdentity) {
                chosenRec = &rec;
                break;
            }
        }
        EXPECT(chosenRec != nullptr && "resolveCallSite: chosen identity must match an input candidate ([fact.no-ordinal-coupling])");
        if (chosenRec != nullptr) {
            out.axes = chosenRec->axes;
            out.methodOwner = chosenRec->methodOwner;
            if (const auto it = boundByIdentity.find(out.decl()); it != boundByIdentity.end()) {
                out.boundBinding = boundArgumentNodes(it->second);
            }
            if (chosenRec->templateAware) {
                out.templateArguments = resolvedTemplateArguments(actx, chosenRec->decl, out.resolution.chosen, out.resolution.bindings);
            }
        }
    }
    const bool bindingFailed = site.bindArguments() && out.bindingFailure.failed() && !out.anyCandidateBuilt();
    if (site.emitDiagnostics() && !out.resolved()) {
        const ArgumentBindingFailure reportedFailure = bindingFailed ? out.bindingFailure : ArgumentBindingFailure{};
        reportCallFailure(actx, site, out.resolution, candidates, reportedFailure);
    }
    return out;
}

/// ЕДИНЫЙ финиш bound-резолвера конструктора: результат конвейера → `ResolvedBoundConstructor`.
/// Причина отказа выводится из `outcome` на месте ([fact.single-derivation]) — повторного разрешения нет.
[[nodiscard]] ResolvedBoundConstructor finishConstructorResolution(CallOutcome out, const CallSite& site, std::vector<TypeId> candidateSignatures) {
    ResolvedBoundConstructor result;
    result.site = snapshotCallSite(site);
    result.candidateSignatures = std::move(candidateSignatures);
    result.outcome = std::move(out);
    if (result.outcome.resolved()) {
        EXPECT(result.outcome.decl().isValid() && "resolveConstructorBound: chosen constructor has no DeclId ([call.single-entity-and-axes])");
    }
    return result;
}

namespace {

/// Кандидат конструктора: сигнатура (уже инстанцированная по типу-цели, если запись — шаблон),
/// выбранная запись `Callable` и оси конструктора; template-aware — ЕДИНЫЙ предикат кандидата.
[[nodiscard]] CallCandidate makeConstructorCandidate(const TypeReadModel& reg, TypeId signature, CallableId decl, TypeId receiverView) {
    CallCandidate candidate;
    candidate.signature = signature;
    candidate.decl = decl;
    candidate.axes = constructorCallAxes();
    candidate.templateAware = callableCandidateIsTemplateAware(reg, reg.callables(), signature, receiverView, decl);
    return candidate;
}

/// ЕДИНЫЙ проход bound-конструктора record/native: набор кандидатов → definition-site scope из
/// их объявлений → `CallSite` (bind-режим, тихая диагностика) → `resolveCallSite` → финиш.
/// Различие record/native — только в источнике сигнатур кандидатов (до этой функции).
[[nodiscard]] ResolvedBoundConstructor resolveConstructorCandidatePipeline(AnalysisContext& actx, const std::vector<AstNodePtr>& rawArgs,
                                                                           CallCandidateSet candidateSet, std::vector<TypeId> candidateSignatures,
                                                                           MapperRange range, std::string ownerLabel, TypeId expectedReturn) {
    std::vector<const AstNodeBase*> declarationScopes;
    for (const CallCandidate& candidate : candidateSet.entries) {
        if (const AstNodeBase* declNode = actx.ctx().declNodes().find(candidate.decl)) {
            declarationScopes.push_back(declNode);
        }
    }
    const CallSubject whatSubject{CallDiagnosticForm::kConstructor, {}, ownerLabel};
    BoundExtensionScope boundScope(actx, std::move(declarationScopes));
    CallSite site = makeCallSite(actx, rawArgs, CallSiteSpec{range, whatSubject, expectedReturn, nullptr, /*bindArguments=*/true, /*emitDiagnostics=*/false});
    CallOutcome out = resolveCallSite(actx, site, candidateSet.entries, boundScope.provider());
    return finishConstructorResolution(std::move(out), site, std::move(candidateSignatures));
}

} // namespace

/// Единая диагностика неуспеха bound-конструктора (`reportCallFailure`): без повторного разрешения ([fact.single-derivation]).
void reportConstructorFailure(AnalysisContext& actx, const ResolvedBoundConstructor& resolved) {
    if (!resolved.hasFailureReason() && !resolved.ambiguous()) {
        return;
    }
    const bool bindingFailed = !resolved.outcome.anyCandidateBuilt() && resolved.outcome.bindingFailure.failed();
    // Число аргументов задаёт спецификация сайта (`diagnosticArgCount`) — его видит единый маппинг
    // `Failure → диагностика` (NoMatch печатает количество аргументов); привязка уже выполнена и
    // не повторяется ([fact.single-derivation]).
    const CallSite site = callSiteOfData(resolved.site);
    const ArgumentBindingFailure reportedFailure = bindingFailed ? resolved.outcome.bindingFailure : ArgumentBindingFailure{};
    reportCallFailureForSignatures(actx, site, resolved.outcome.resolution, resolved.candidateSignatures, reportedFailure);
}

/// ЕДИНЫЙ резолвер конструкторов record/class (через общий конвейер `resolveCallSite`).
/// Набор конструкторов читается из индекса владельца по `TypeId` (`MethodTable::constructorDecls`) — без сканирования AST тела и сравнения текста имени.
[[nodiscard]] ResolvedBoundConstructor resolveRecordConstructorBound(AnalysisContext& actx, TypeId ownerType, const std::vector<AstNodePtr>& rawArgs,
                                                                     MapperRange range, TypeId targetType, TypeId expectedReturn) {
    TypeSystem& reg = actx.registry();
    const std::vector<CallableId> ctorDecls = reg.read().methods().constructorDecls(ownerType);
    if (ctorDecls.empty()) {
        return {};
    }
    const std::string ownerName = std::string(reg.read().printer().typeNameOf(ownerType));
    TemplateBindings recordBindings;
    if (targetType != INVALID_TYPE_ID) {
        const TypeId targetCanon = reg.read().store().desugaredTypeId(targetType);
        if (const auto inst = reg.read().store().instanceOf(targetCanon); inst.has_value()) {
            const std::vector<TypeId> params = reg.read().store().templateParamsOf(inst->templateOf);
            if (params.size() == inst->templateArgs.size()) {
                recordBindings.reserve(params.size());
                for (std::size_t i = 0; i < params.size(); ++i) {
                    recordBindings.push_back(TemplateBinding{params[i], false, {inst->templateArgs[i]}});
                }
            }
        }
    }
    std::vector<TypeId> candidateSignatures;
    CallCandidateSet set;
    for (const CallableId ctorDecl : ctorDecls) {
        const CallableOverload* record = reg.read().callables().find(ctorDecl);
        if (record == nullptr || record->signature == INVALID_TYPE_ID) {
            continue;
        }
        TypeId sig = record->signature;
        if (!recordBindings.empty()) {
            sig = instantiateDeclaredSignature(TypeWriteContext{reg.read(), reg.interner()}, sig, recordBindings);
            if (sig == INVALID_TYPE_ID) {
                continue;
            }
        }
        set.entries.push_back(makeConstructorCandidate(reg.read(), sig, ctorDecl, INVALID_TYPE_ID));
        candidateSignatures.push_back(sig);
    }
    if (set.empty()) {
        return {};
    }
    return resolveConstructorCandidatePipeline(actx, rawArgs, std::move(set), std::move(candidateSignatures), range, ownerName, expectedReturn);
}

/// Bound-разрешение конструктора native-класса/шаблона: набор конструкторов — из индекса
/// владельца по `TypeId` (`constructorDecls`), без эвристического перебора имён.
[[nodiscard]] ResolvedBoundConstructor resolveNativeConstructorBound(AnalysisContext& actx, TypeId target, const std::vector<AstNodePtr>& rawArgs,
                                                                     MapperRange range) {
    const TypeReadModel& reg = actx.registry().read();
    const auto declsFor = [&](TypeId id) -> std::vector<CallableId> {
        return id == INVALID_TYPE_ID ? std::vector<CallableId>{} : reg.methods().constructorDecls(id);
    };
    std::vector<CallableId> ctorDecls = declsFor(reg.store().desugaredTypeId(target));
    if (ctorDecls.empty()) {
        ctorDecls = declsFor(reg.store().nativeTemplateOwner(target));
    }
    if (ctorDecls.empty()) {
        ctorDecls = declsFor(reg.builtins().abstractBuiltinOf(target));
    }
    if (ctorDecls.empty()) {
        return {};
    }
    std::vector<DeclId> usedDecls;
    std::vector<TypeId> declaredSigs;
    for (const CallableId decl : ctorDecls) {
        const CallableOverload* record = reg.callables().find(decl);
        if (record == nullptr || record->signature == INVALID_TYPE_ID) {
            continue;
        }
        usedDecls.push_back(decl);
        declaredSigs.push_back(record->signature);
    }
    if (usedDecls.empty()) {
        return {};
    }
    const std::vector<TypeId> sigs = effectiveMethodSignatures(actx.registry(), target, std::span<const TypeId>(declaredSigs));
    const std::string targetLabel = std::string(reg.printer().typeNameOf(target));
    const CallSubject whatSubject{CallDiagnosticForm::kConstructor, {}, targetLabel};
    CallSite site = makeCallSite(actx, rawArgs, CallSiteSpec{range, whatSubject, INVALID_TYPE_ID, nullptr, /*bindArguments=*/true, /*emitDiagnostics=*/false});
    if (std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        CallOutcome failed;
        failed.bindingFailure.kind = ArgumentBindingFailureKind::kSignatureNotInstantiable;
        return finishConstructorResolution(std::move(failed), site, sigs);
    }
    CallCandidateSet set;
    for (std::size_t i = 0; i < usedDecls.size(); ++i) {
        set.entries.push_back(makeConstructorCandidate(reg, sigs[i], usedDecls[i], target));
    }
    return resolveConstructorCandidatePipeline(actx, rawArgs, std::move(set), sigs, range, targetLabel, INVALID_TYPE_ID);
}

} // namespace trust
