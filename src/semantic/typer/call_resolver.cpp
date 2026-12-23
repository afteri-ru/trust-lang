#include "semantic/typer/call_resolver.hpp"

#include "ast/ident_name.hpp"
#include "location/decl_node_index.hpp"
#include "semantic/diag.hpp"
#include "symbols/symbol_table.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/call/overload_resolve.hpp"

#include <algorithm>
#include <format>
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
        (cand.implicitObject.present() ? memberAmbiguous : freeAmbiguous) = true;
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
void reportCallFailureImpl(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const CallCandidate> candidates,
                           const ArgumentBindingFailure& bindingFailure) {
    const TypeReadModel& reg = actx.registry().read();
    std::vector<TypeId> sigs;
    sigs.reserve(candidates.size());
    for (const CallCandidate& c : candidates) {
        if (c.signature != INVALID_TYPE_ID) {
            sigs.push_back(c.signature);
        }
    }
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
    call_resolver_detail::reportCallFailureImpl(actx, site, r, candidates, bindingFailure);
}

[[nodiscard]] CallResolutionFactsPolicy callResolutionFactPolicy(const TypeReadModel& reg, const CallOutcome& out) {
    CallResolutionFactsPolicy policy;
    const CallableOverload* record = out.decl.isValid() ? reg.callables().find(out.decl) : nullptr;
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
    if (out.hasBoundArguments) {
        resolution.setBoundArguments(out.boundArguments);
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
CallOutcome resolveCallSite(AnalysisContext& actx, const CallSite& site, std::span<const CallCandidate> candidates,
                            const BoundFreeExtensionProvider& freeExtensions) {
    CallOutcome out;
    const TypeReadModel& reg = actx.registry().read();
    // Одна запись на собранного участника ([fact.no-ordinal-coupling]): кандидат для выбора, индекс исходной записи
    // вызывающего и результат binding'а живут вместе — без параллельных контейнеров и ordinal-связи.
    struct BuiltRecord {
        OverloadCandidate candidate;
        std::size_t recordIndex = 0;
        std::optional<BoundCallArguments> bound;
    };
    std::vector<BuiltRecord> built;
    built.reserve(candidates.size());
    for (std::size_t ri = 0; ri < candidates.size(); ++ri) {
        const CallCandidate& rec = candidates[ri];
        const TypeId sigCanon = rec.signature == INVALID_TYPE_ID ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rec.signature);
        const auto* fd = sigCanon == INVALID_TYPE_ID ? nullptr : reg.store().getTypeDataAs<FunctionTypeData>(sigCanon);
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
                    if (a && a->is<CallArgument>() && !static_cast<const CallArgument&>(*a).text().empty()) {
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
        } else {
            cand.allowDefaults = false;
            cand.requiredCount = 0;
            const std::vector<TypeId> types = adaptedCandidateArgTypes(reg, rec.signature, ca.args);
            for (std::size_t i = 0; i < types.size(); ++i) {
                const TypeId ch = i < ca.args.size() ? ca.args[i].charLiteral : INVALID_TYPE_ID;
                cand.arguments.push_back(OverloadArgument{types[i], INVALID_TYPE_ID, true, ch});
            }
        }
        BuiltRecord record;
        record.candidate = std::move(cand);
        record.recordIndex = ri;
        if (hasBound) {
            record.bound = BoundCallArguments{std::move(bound)};
        }
        built.push_back(std::move(record));
    }
    std::vector<OverloadCandidate> selectable;
    selectable.reserve(built.size());
    for (const BuiltRecord& record : built) {
        selectable.push_back(record.candidate);
    }
    out.anyCandidateBuilt = !built.empty();
    out.candidateCount = candidates.size();
    out.resolution = resolveCall({actx.registry().read(), actx.registry().interner()}, selectable, freeExtensions);
    if (out.resolution.chosen != INVALID_TYPE_ID) {
        EXPECT(out.resolution.chosenIndex < built.size() && "resolveCallSite: chosen index out of range");
        if (out.resolution.chosenIndex < built.size()) {
            const BuiltRecord& chosen = built[out.resolution.chosenIndex];
            const std::size_t ri = chosen.recordIndex;
            EXPECT(ri < candidates.size() && "resolveCallSite: record index out of range");
            const CallCandidate& chosenRec = candidates[ri];
            out.decl = chosenRec.decl;
            out.axes = chosenRec.axes;
            out.methodOwner = chosenRec.methodOwner;
            if (chosen.bound.has_value()) {
                out.boundArguments = boundArgumentNodes(*chosen.bound);
                out.hasBoundArguments = true;
            }
            if (chosenRec.templateAware) {
                out.templateArguments = resolvedTemplateArguments(actx, chosenRec.decl, out.resolution.chosen, out.resolution.bindings);
            }
        }
    }
    const bool bindingFailed = site.bindArguments() && out.bindingFailure.failed() && !out.anyCandidateBuilt;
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
        EXPECT(result.outcome.decl.isValid() && "resolveConstructorBound: chosen constructor has no DeclId ([call.single-entity-and-axes])");
    }
    return result;
}

/// Единая диагностика неуспеха bound-конструктора (`reportCallFailure`): без повторного разрешения ([fact.single-derivation]).
void reportConstructorFailure(AnalysisContext& actx, const ResolvedBoundConstructor& resolved) {
    if (!resolved.hasFailureReason() && !resolved.ambiguous()) {
        return;
    }
    const bool bindingFailed = !resolved.outcome.anyCandidateBuilt && resolved.outcome.bindingFailure.failed();
    // Число аргументов задаёт спецификация сайта (`diagnosticArgCount`) — его видит единый маппинг
    // `Failure → диагностика` (NoMatch печатает количество аргументов); привязка уже выполнена и
    // не повторяется ([fact.single-derivation]).
    const CallSite site = callSiteOfData(resolved.site);
    std::vector<CallCandidate> candidates;
    candidates.reserve(resolved.candidateSignatures.size());
    for (const TypeId sig : resolved.candidateSignatures) {
        CallCandidate c;
        c.signature = sig;
        c.axes = constructorCallAxes();
        candidates.push_back(std::move(c));
    }
    const ArgumentBindingFailure reportedFailure = bindingFailed ? resolved.outcome.bindingFailure : ArgumentBindingFailure{};
    reportCallFailure(actx, site, resolved.outcome.resolution, candidates, reportedFailure);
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
    std::vector<const AstNodeBase*> constructorDecls;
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
        CallCandidate c;
        c.signature = sig;
        c.decl = ctorDecl;
        c.axes = constructorCallAxes();
        c.templateAware = callableCandidateIsTemplateAware(reg.read(), reg.read().callables(), sig, INVALID_TYPE_ID, ctorDecl);
        set.entries.push_back(c);
        if (const AstNodeBase* declNode = actx.ctx().declNodes().find(ctorDecl)) {
            constructorDecls.push_back(declNode);
        }
        candidateSignatures.push_back(sig);
    }
    if (set.empty()) {
        return {};
    }
    const CallSubject whatSubject{CallDiagnosticForm::kConstructor, {}, ownerName};
    BoundExtensionScope boundScope(actx, constructorDecls);
    CallSite site = makeCallSite(actx, rawArgs, CallSiteSpec{range, whatSubject, expectedReturn, nullptr, /*bindArguments=*/true, /*emitDiagnostics=*/false});
    CallOutcome out = resolveCallSite(actx, site, set.entries, boundScope.provider());
    return finishConstructorResolution(std::move(out), site, std::move(candidateSignatures));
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
    std::vector<const AstNodeBase*> scopeDecls;
    for (std::size_t i = 0; i < usedDecls.size(); ++i) {
        CallCandidate c;
        c.signature = sigs[i];
        c.decl = usedDecls[i];
        c.axes = constructorCallAxes();
        c.templateAware = callableCandidateIsTemplateAware(reg, reg.callables(), sigs[i], target, usedDecls[i]);
        set.entries.push_back(c);
        if (const AstNodeBase* declNode = actx.ctx().declNodes().find(usedDecls[i])) {
            scopeDecls.push_back(declNode);
        }
    }
    BoundExtensionScope boundScope(actx, std::move(scopeDecls));
    CallOutcome out = resolveCallSite(actx, site, set.entries, boundScope.provider());
    return finishConstructorResolution(std::move(out), site, sigs);
}

} // namespace trust
