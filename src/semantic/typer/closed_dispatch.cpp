#include "semantic/typer/closed_dispatch.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/template_param.hpp"
#include "types/call.hpp"
#include "types/call/template_bound.hpp"
#include "types/group.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_subtype.hpp"
#include "types/type_system.hpp"

#include <algorithm>
#include <format>
#include <vector>

namespace trust::semantic {

namespace {

/// Разрешить реализацию (член типа либо type-scope расширение) для типа-альтернативы тем же
/// `resolveCall` (без диагностик — решение принимает планировщик). Кандидаты — один набор:
/// члены типа и видимые type-scope расширения; `@[supersede@]` побеждает заменяемый член.
std::optional<RuntimeDispatchAlternative> resolveAlternative(AnalysisContext& actx, TypeId alt, std::string_view memberName,
                                                             std::span<const CallArgSite> argSites, TypeId expectedReturn) {
    TypeSystem& tsys = actx.registry();
    const TypeReadModel& reg = tsys.read();
    const std::optional<MethodRef> info = reg.methods().findMethodInfo(alt, memberName);
    const bool haveMethod = info.has_value() && !info->key.isStatic && !info->entries.empty();
    ExtensionCandidateSet extSet{};
    (void)collectExtensionCandidates(actx, memberName, alt, extSet);

    CallArgs memberArgs;
    memberArgs.args.assign(argSites.begin(), argSites.end());
    std::vector<TypeId> methodSigs;
    if (haveMethod) {
        methodSigs = effectiveMethodSignatures(tsys, alt, *info);
        if (std::find(methodSigs.begin(), methodSigs.end(), INVALID_TYPE_ID) != methodSigs.end()) {
            // Неинстанцируемая сигнатура: альтернатива не покрыта — план не строится
            // (планировщик выдаст SemanticRuntimeDispatchIncomplete).
            return std::nullopt;
        }
    }
    CallArgs fullCallArgs;
    fullCallArgs.args = receiverFirstCallArgSites(alt, nullptr, argSites);
    const CallSite site =
        makeCallSite(std::move(fullCallArgs), CallSiteSpec{MapperRange{}, {}, expectedReturn, nullptr, /*bindArguments=*/false, /*emitDiagnostics=*/false});
    const MethodRef* method = haveMethod ? &*info : nullptr;
    const std::span<const TypeId> methodSigSpan = haveMethod ? std::span<const TypeId>(methodSigs) : std::span<const TypeId>{};
    const ImplicitObject implicitObject = haveMethod ? methodImplicitObject(reg, info->owner, reg.store().desugaredTypeId(alt)) : ImplicitObject{};
    // ЕДИНЫЙ путь member-формы ([call.single-resolver]/[fact.single-derivation]): тот же сборщик набора `member ∪ extension` и тот же
    // definition-site провайдер, что у обычного вызова метода.
    const CallOutcome outcome = resolveMemberExtensionCallSite(actx, site, method, methodSigSpan, reg.store().desugaredTypeId(alt), implicitObject,
                                                               dotFunctionAxes(), haveMethod ? &memberArgs : nullptr, extSet, /*extArgs=*/nullptr);
    if (!outcome.resolved()) {
        return std::nullopt;
    }
    const TypeId chosen = outcome.effectiveSignature();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(chosen));
    if (fd == nullptr) {
        return std::nullopt;
    }
    // Не-const нативная ссылка в параметре альтернативы: декларированные параметры идут с 0
    // (member) либо с 1 (free-extension: получатель — параметр 0).
    const bool memberChosen = outcome.methodOwner != INVALID_TYPE_ID;
    checkNonConstNativeRefArgumentsFrom(actx, chosen, memberChosen ? 0u : 1u, argSites.size(),
                                        [&](std::size_t i) -> const AstNodeBase* { return i < argSites.size() ? argSites[i].node : nullptr; });
    RuntimeDispatchAlternative out;
    out.alternative = alt;
    EXPECT(outcome.decl().isValid() && "runtime dispatch alternative: declaration identity is missing");
    if (!outcome.decl().isValid()) {
        return std::nullopt;
    }
    // Форма выбора альтернативы — тот же единый факт `CallSelection` ([call.single-entity-and-axes]).
    out.selection = makeCallSelection(outcome.decl(), chosen, outcome.axes, outcome.methodOwner);
    out.resolution.setArgumentCasts(buildArgumentCasts(reg, *fd, argSites.size(), outcome.methodOwner != INVALID_TYPE_ID ? 0u : 1u));
    writeCallResolutionFacts(out.resolution, outcome, callResolutionFactPolicy(reg, outcome));
    return out;
}

} // namespace

ClosedDispatchOutcome planClosedDispatch(AnalysisContext& actx, CallExpr& call, std::string_view memberName, TypeId receiverType, TypeId expectedReturn) {
    const TypeReadModel& reg = actx.registry().read();
    const TypeId canon = reg.store().desugaredTypeId(receiverType);
    if (canon == INVALID_TYPE_ID) {
        return {ClosedDispatchStatus::kNotApplicable, INVALID_TYPE_ID};
    }
    // Открытое множество: рантайм-диспетчер не генерируется — явная диагностика с отсылкой к
    // `match`/явному касту ([call.runtime-dispatch]). Ограниченный типовой параметр (`<T:Bound>`) не открыт: члены
    // известны из границы (поиск шёл по `boundViewOf`), отсутствие метода — обычная диагностика.
    const bool openTypeParam = reg.store().isTemplateParamType(canon) && boundViewOf(reg, canon) == canon;
    if (isAnyType(canon, reg) || openTypeParam) {
        actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchOpen, call.range(), memberName, reg.printer().typeNameOf(canon));
        return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
    }
    struct AltEntry {
        TypeId type{INVALID_TYPE_ID};
        std::uint32_t index{0};
    };
    RuntimeDispatchKind kind = RuntimeDispatchKind::kNone;
    std::vector<AltEntry> alternatives;
    if (isVariantType(canon, reg)) {
        const auto* vd = reg.store().getTypeDataAs<VariantTypeData>(canon);
        if (vd != nullptr) {
            for (std::size_t mi = 0; mi < vd->members.size(); ++mi) {
                const VariantMemberData& member = vd->members[mi];
                if (!member.alternative) {
                    continue;
                }
                if (member.type == INVALID_TYPE_ID) {
                    actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchUnsupported, call.range(), memberName, reg.printer().typeNameOf(canon),
                                                  std::format("variant alternative '{}' has no payload type", member.name));
                    return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
                }
                alternatives.push_back(AltEntry{member.type, static_cast<std::uint32_t>(mi)});
            }
        }
        kind = RuntimeDispatchKind::kVariant;
    } else if (isTypeSetType(canon, reg)) {
        const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(canon);
        if (set != nullptr) {
            for (std::size_t bi = 0; bi < set->branches.size(); ++bi) {
                const TypeSetBranchData& branch = set->branches[bi];
                if (branch.relation != BoundRelation::kNominal) {
                    actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchUnsupported, call.range(), memberName, reg.printer().typeNameOf(canon),
                                                  "structural branch has no runtime type set representation");
                    return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
                }
                if (branch.root != INVALID_TYPE_ID) {
                    alternatives.push_back(AltEntry{branch.root, static_cast<std::uint32_t>(bi)});
                }
            }
        }
        kind = RuntimeDispatchKind::kTypeSet;
    } else if (reg.store().isRecordType(canon) || reg.store().isNativeClassType(canon)) {
        // Замкнутая иерархия классов: статическое разрешение [call.single-resolver] (метод/расширение на базе или
        // @[virtual@]-vtable) уже определяет вызов; неявный рантайм-выбор по подтипам не
        // генерируется — явный `match`/каст или `@[virtual@]`-метод.
        if (const std::optional<std::vector<TypeId>> closed = closedSubtypesOf(reg, canon); closed.has_value() && closed->size() > 1) {
            actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchUnsupported, call.range(), memberName, reg.printer().typeNameOf(canon),
                                          "closed class hierarchy: static resolution governs; use 'match', an explicit cast, or a @[virtual@] method");
            return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
        }
    }
    if (kind == RuntimeDispatchKind::kNone) {
        return {ClosedDispatchStatus::kNotApplicable, INVALID_TYPE_ID};
    }
    if (alternatives.empty()) {
        actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchEmpty, call.range(), memberName, reg.printer().typeNameOf(canon));
        return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
    }
    if (ast::hasNamedArguments(call)) {
        actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchUnsupported, call.range(), memberName, reg.printer().typeNameOf(canon),
                                      "named arguments are not supported");
        return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
    }
    if (scanCallEllipsis(call).form != EllipsisForm::None) {
        actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchUnsupported, call.range(), memberName, reg.printer().typeNameOf(canon),
                                      "ellipsis arguments are not supported");
        return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
    }

    const std::vector<CallArgSite> argSites = collectCallArgSites(actx, call);

    RuntimeDispatchPlan plan;
    plan.kind = kind;
    TypeId resultType = INVALID_TYPE_ID;
    TypeId resultAlt = INVALID_TYPE_ID;
    for (const AltEntry entry : alternatives) {
        const TypeId alt = entry.type;
        std::optional<RuntimeDispatchAlternative> chosen = resolveAlternative(actx, alt, memberName, argSites, expectedReturn);
        if (!chosen.has_value()) {
            actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchIncomplete, call.range(), memberName, reg.printer().typeNameOf(canon),
                                          reg.printer().typeNameOf(alt));
            return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
        }
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(chosen->selection.effectiveSignature()));
        const TypeId altReturn = fd != nullptr ? fd->returnType : INVALID_TYPE_ID;
        if (resultAlt == INVALID_TYPE_ID) {
            resultAlt = alt;
            resultType = altReturn;
        } else if (!reg.identity().sameSemanticType(resultType, altReturn)) {
            actx.ctx().diag().reportError(ErrorId::SemanticRuntimeDispatchReturn, call.range(), memberName, reg.printer().typeNameOf(canon),
                                          reg.printer().typeNameOf(alt), reg.printer().typeNameOf(altReturn), reg.printer().typeNameOf(resultAlt),
                                          reg.printer().typeNameOf(resultType));
            return {ClosedDispatchStatus::kFailed, INVALID_TYPE_ID};
        }
        chosen->alternativeIndex = entry.index;
        plan.alternatives.push_back(std::move(*chosen));
    }
    call.runtimeDispatch = std::move(plan);
    return {ClosedDispatchStatus::kPlanned, resultType};
}

} // namespace trust::semantic
