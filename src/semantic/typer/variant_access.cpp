#include "semantic/diag.hpp"

#include "semantic/typer/variant_access.hpp"

#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/call_resolver.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/overload_call.hpp"
#include "ast/value_slots.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/type_system.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/types.hpp"
#include "diag/diag.hpp"
#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "utils/ice.hpp"
#include "utils/strings.hpp"
#include <format>
#include <span>
#include <string>
#include <vector>

namespace trust {

// Конструирование значения-варианта `Shape.Member(args)` / `Shape.Member`: член БЕЗ значения —
// АЛЬТЕРНАТИВА. ЕДИНСТВЕННЫЙ путь создания значения-варианта ([fact.owner]): неявного биндинга нет;
// значение получается явным вызовом альтернативы. Payload = тип члена (Tuple → поэлементно,
// скаляр → один аргумент, bare → без аргументов). Результат — тип варианта.
bool resolveVariantConstruction(AnalysisContext& actx, NameResolutionPass& core, Binary& n) {
    const auto* leftIdent = (n.m_left && n.m_left->kind() == ParserToken::Kind::Ident) ? n.m_left->as<IdentName>() : nullptr;
    if (leftIdent == nullptr || !leftIdent->isTypeName()) {
        return false; // не тип-уровень: значение/переменная — обычный путь
    }
    const TypeReadModel& reg = actx.registry();
    const TypeId vtype = leftIdent->resolvedTypeId;
    if (vtype == INVALID_TYPE_ID || !isVariantType(vtype, reg)) {
        return false;
    }
    auto& call = static_cast<CallExpr&>(*n.m_right);
    const std::string mname = call.m_callee ? std::string(requiredText(*call.m_callee)) : std::string();
    const auto* vd = reg.store().getTypeDataAs<VariantTypeData>(vtype);
    EXPECT(vd != nullptr && "resolveVariantConstruction: variant type must have member data");
    const VariantMemberData* member = vd->findMember(mname);
    if (member == nullptr) {
        return false; // не член варианта — обычный путь метода типа (диагностику выдаст он)
    }
    // Аргументы анализируем здесь: MemberAccess делает ранний return (общий обход детей не идёт).
    if (call.m_args) {
        for (auto& a : *call.m_args) {
            if (a) {
                core.analyzeNode(a);
            }
        }
    }
    if (ast::hasNamedArguments(call)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamed, call.range(), std::string("variant alternative constructor"));
        n.resultType = n.commonType = QualType{};
        actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    if (!member->alternative) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticVariantMember, n.range(), reg.printer().typeNameOf(vtype), mname);
        n.resultType = n.commonType = QualType{};
        actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    if (!acceptCallEllipsis(actx, call, scanCallEllipsis(call), CallEllipsisForm::kUnsupported, false, false, 1, "variant alternative constructor")) {
        n.resultType = n.commonType = QualType{};
        actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    // Параметры конструктора: элементы Tuple-payload, сам payload (скаляр) либо пусто (bare).
    std::vector<TypeId> params;
    if (member->type != INVALID_TYPE_ID) {
        const TypeId payload = reg.store().desugaredTypeId(member->type);
        if (const auto* td = reg.store().getTypeDataAs<TupleTypeData>(payload); td != nullptr) {
            for (const TupleElementData& el : td->elements) {
                params.push_back(el.type.getTypeId());
            }
        } else {
            params.push_back(member->type);
        }
    }
    TypeSystem& typeReg = actx.registry();
    const TypeId sig = typeReg.interner().getOrCreateFunctionType(vtype, params);
    const std::string vname(reg.printer().typeNameOf(vtype));
    BoundExtensionScope variantScope = BoundExtensionScope::none(actx);
    const BoundFreeExtensionProvider variantProvider = variantScope.provider();
    // Синтетическое объявление конструктора альтернативы `:Variant` (идентичность
    // детерминирована структурным кодом типа и именем альтернативы); сигнатура — обычная функция.
    const DeclId altDecl = builtinVariantAlternativeDeclId(reg.identity(), vtype, mname);
    // Запись `Callable` регистрируется ДО разрешения: кандидат — проекция записи владельца
    // ([call.single-entity-and-axes]), политика фактов читает метаданные по `DeclId`.
    CallableOverload altRecord;
    altRecord.decl = altDecl;
    altRecord.signature = sig;
    typeReg.callables().ensureOverload(std::move(altRecord));
    CallCandidateSet candidates;
    CallCandidate candidate;
    candidate.signature = sig;
    candidate.decl = altDecl;
    candidate.axes = constructorCallAxes();
    candidates.entries.push_back(candidate);
    const CallSite site = makeCallSite(actx, call, CallSiteSpec{call.range(), CallSubject{CallDiagnosticForm::kVariantAlternative, mname, vname}});
    const CallOutcome out = resolveCallSite(actx, site, candidates.entries, variantProvider);
    if (!out.resolved()) {
        n.resultType = n.commonType = QualType{};
        actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    EXPECT(out.effectiveSignature() == sig && "variant alternative: non-template constructor keeps its declared signature");
    const FinalizedCall finalized = finalizeCallSite(actx, call, out);
    EXPECT(finalized.effectiveSignature != INVALID_TYPE_ID && "variant alternative: effective signature must be materialized");
    n.resultType = n.commonType = QualType::fromTypeId(vtype);
    actx.facts().setExprType(&n, vtype);
    return true;
}

} // namespace trust