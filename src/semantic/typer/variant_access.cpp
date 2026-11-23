#include "semantic/typer/variant_access.hpp"

#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/overload_call.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/type_system.hpp"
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
// АЛЬТЕРНАТИВА. ЕДИНСТВЕННЫЙ путь создания значения-варианта (R1): неявного биндинга нет;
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
    if (!member->alternative) {
        actx.ctx().diag().report(Severity::Error, n.range(), "variant '{}': member '{}' is a type-level constant, not an alternative value",
                                 reg.printer().typeNameOf(vtype), mname);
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
    const std::vector<TypeId> argTypes = callArgTypes(actx, call);
    const std::string vname(reg.printer().typeNameOf(vtype));
    const std::string what = std::format("variant alternative '{}.{}'", vname, mname);
    const OverloadResolution r = resolveCallOverload(actx, std::span<const TypeId>(&sig, 1), argTypes, call.range(), what);
    if (r.chosen == INVALID_TYPE_ID) {
        n.resultType = n.commonType = QualType{};
        actx.facts().setExprType(&n, INVALID_TYPE_ID);
        return true;
    }
    // Эффективная сигнатура — владелец материализации целей приведения аргументов (argCasts).
    call.resolvedSignature = sig;
    n.resultType = n.commonType = QualType::fromTypeId(vtype);
    actx.facts().setExprType(&n, vtype);
    return true;
}

} // namespace trust