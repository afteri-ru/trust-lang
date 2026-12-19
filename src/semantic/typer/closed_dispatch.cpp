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

std::vector<TypeId> castsFor(const TypeReadModel& reg, std::span<const CallArgSite> argSites, const FunctionTypeData& fd, std::size_t paramOffset) {
    std::vector<TypeId> casts;
    casts.reserve(argSites.size());
    for (std::size_t i = 0; i < argSites.size(); ++i) {
        const std::size_t pi = paramOffset + i;
        const TypeId param = pi < fd.paramTypes.size() ? fd.paramTypes[pi] : fd.variadicType;
        if (param == INVALID_TYPE_ID || argSites[i].type == INVALID_TYPE_ID || reg.identity().sameSemanticType(argSites[i].type, param)) {
            casts.push_back(INVALID_TYPE_ID);
        } else {
            casts.push_back(callArgCastTarget(reg, param));
        }
    }
    return casts;
}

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

    std::vector<CallArgSite> fullArgs;
    fullArgs.reserve(1 + argSites.size());
    fullArgs.push_back(CallArgSite{alt, nullptr, INVALID_TYPE_ID});
    fullArgs.insert(fullArgs.end(), argSites.begin(), argSites.end());

    CallArgs memberArgs;
    memberArgs.args.assign(argSites.begin(), argSites.end());
    std::vector<TypeId> methodSigs;
    MethodRef methodRef{};
    if (haveMethod) {
        methodSigs = effectiveMethodSignatures(tsys, alt, *info);
        methodRef = *info;
    }
    CallCandidateSet candidateSet =
        memberUnionExtensionCandidates(reg, haveMethod ? &methodRef : nullptr, methodSigs, reg.store().desugaredTypeId(alt),
                                       haveMethod ? methodImplicitObject(reg, info->owner, reg.store().desugaredTypeId(alt)) : ImplicitObject{},
                                       CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction}, haveMethod ? &memberArgs : nullptr, extSet, /*extArgs=*/nullptr);
    if (candidateSet.empty()) {
        return std::nullopt;
    }
    std::vector<const AstNodeBase*> boundDecls;
    if (haveMethod) {
        appendBoundDeclarations(actx, *info, boundDecls);
    }
    for (const ExtensionCandidate& candidate : extSet.entries) {
        boundDecls.push_back(candidate.declarationScope);
    }
    BoundExtensionScope scope(actx, std::move(boundDecls));
    const BoundFreeExtensionProvider provider = scope.provider();
    CallSite site;
    site.expectedReturn = expectedReturn;
    site.args.args = fullArgs;
    site.emitDiagnostics = false;
    const CallOutcome outcome = resolveCallSite(actx, site, candidateSet.entries, provider);
    if (!outcome.resolved()) {
        return std::nullopt;
    }
    const TypeId chosen = outcome.effectiveSignature();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(chosen));
    if (fd == nullptr) {
        return std::nullopt;
    }
    RuntimeDispatchAlternative out;
    out.alternative = alt;
    out.signature = chosen;
    out.axes = CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction};
    if (outcome.methodOwner != INVALID_TYPE_ID) {
        out.methodOwner = info->owner;
        out.decl = outcome.decl;
        out.resolution.setArgumentCasts(castsFor(reg, argSites, *fd, /*paramOffset=*/0));
    } else {
        out.decl = outcome.decl;
        out.resolution.setArgumentCasts(castsFor(reg, argSites, *fd, /*paramOffset=*/1));
    }
    EXPECT(out.decl.isValid() && "runtime dispatch alternative: declaration identity is missing");
    if (!out.decl.isValid()) {
        return std::nullopt;
    }
    writeCallResolutionFacts(out.resolution, outcome, callResolutionFactPolicy(reg, reg.callables(), outcome));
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
    // `match`/явному касту (R67). Ограниченный типовой параметр (`<T:Bound>`) не открыт: члены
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
        // Замкнутая иерархия классов: статическое разрешение R65 (метод/расширение на базе или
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
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(chosen->signature));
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
