// Объявление типа-набора значений `Name ::= (...):Variant`: каждый член несёт СВОЙ тип (явная
// аннотация / тип значения / ординал), регистрируется Variant-тип и метод `count`. Домен
// variant-типов — отдельная зона: будущая рефлексия/сериализация членов расширяет только её.

#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/core/name_resolution.hpp"
#include "types/call.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/types.hpp"
#include "diag/diag.hpp"
#include "ast/token.hpp"
#include "utils/strings.hpp"
#include <string>
#include <utility>
#include <vector>

namespace trust {

void DeclAnalyzer::analyzeVariantDecl(Binary& binary_node) {
    const std::string variant_name = std::string(requiredText(*binary_node.m_left));
    TypeSystem& reg = m_actx.registry();
    const MapperRange decl_range = binary_node.range();

    auto* right = binary_node.m_right.get();
    EXPECT(right && right->kind() == ParserToken::Kind::DictLiteral && "analyzeVariantDecl: RHS must be Variant-annotated DictLiteral");
    auto& dict = static_cast<DictLiteralNode&>(*right);

    std::vector<VariantMemberData> members;
    // Единый сбор из m_body (ArgNode): тип члена - из ЯВНОЙ аннотации (m.type), иначе из
    // значения (m.value), иначе минимальный знаковый Int по позиции.
    size_t ordinal = 0;
    for (const auto& el : dict.m_body) {
        if (!el || el->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        const EnumVariantMember m = enumVariantMember(static_cast<const ArgNode&>(*el));
        TypeId mtype = INVALID_TYPE_ID;
        if (m.type) {
            auto tid = m_actx.types().resolveTypeRef(*m.type);
            if (tid.has_value()) {
                mtype = reg.read().store().desugaredTypeId(*tid);
            } else {
                // Явная аннотация типа члена не резолвится - ОШИБКА (симметрично enum), а не
                // тихий fallback на тип из значения/ординал: ниже член всё же получает тип,
                // но ошибка уже зафиксирована.
                m_actx.ctx().diag().report(Severity::Error, m.type->range(), "variant '{}': unknown member type", variant_name);
            }
        }
        if (mtype == INVALID_TYPE_ID && m.value) {
            mtype = m_actx.facts().exprType(*m.value); // тип из значения
        }
        if (mtype == INVALID_TYPE_ID) {
            mtype = intTypeForLiteral(reg, ordinal);
        }
        members.push_back(VariantMemberData{m.name, mtype});
        ++ordinal;
    }
    if (members.empty()) {
        m_actx.ctx().diag().report(Severity::Error, decl_range, "variant '{}' must have at least one member", variant_name);
        return;
    }

    const auto variant_keys = m_actx.types().typeStorageKeys(binary_node, variant_name);
    const TypeId variant_id =
        reg.registrar().registerVariantType(variant_name, std::move(members), decl_range, !binary_node.m_trust.empty(), variant_keys.front());

    if (variant_id == INVALID_TYPE_ID) {
        return;
    }
    semantic::checkDeclarationExportVisibility(m_actx, variant_id, decl_range, "variant type '" + variant_name + "'");
    m_actx.types().aliasTypeKeys(variant_id, variant_keys);

    // Биндинг имени Variant-типа в скоупе.
    if (!semantic::bindTypeName(m_actx, m_core, variant_name, variant_id, &binary_node, decl_range)) {
        return;
    }

    // Классический метод count() -> Int64 (работа с variant идёт через имя типа).
    reg.methods().addMethod(variant_id, "count", reg.interner().getOrCreateFunctionType(reg.read().getType(type::Int64), {}));
}

} // namespace trust