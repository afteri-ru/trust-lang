#include "semantic/diag.hpp"

// Объявление типа-набора значений `Name ::= (...):Variant`: каждый член несёт СВОЙ тип (явная
// аннотация / тип значения / ординал), регистрируется Variant-тип и метод `count`. Домен
// variant-типов — отдельная зона: будущая рефлексия/сериализация членов расширяет только её.

#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/core/name_resolution.hpp"
#include "types/call.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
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
    if (!semantic::checkTypeNameConflictsWithNamespace(m_actx, variant_name, decl_range)) {
        return;
    }

    auto* right = binary_node.m_right.get();
    EXPECT(right && right->kind() == ParserToken::Kind::DictLiteral && "analyzeVariantDecl: RHS must be Variant-annotated DictLiteral");
    auto& dict = static_cast<DictLiteralNode&>(*right);

    std::vector<VariantMemberData> members;
    // Единый сбор из m_body (ElementMember). Член СО значением (`name[=value]`) — константа-член (тип из
    // аннотации/значения/ординала). Член БЕЗ значения — АЛЬТЕРНАТИВА значения (payload = аннотированный
    // тип, INVALID — альтернатива без payload).
    size_t ordinal = 0;
    for (const auto& el : dict.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        const EnumVariantMember m = enumVariantMember(static_cast<const ElementMember&>(*el));
        // Атрибуты члена: единая матрица применимости (объявление — ElementMember; тип-аннотация — TypeUsage).
        semantic::checkSumMemberAttributes(m_actx, el);
        // Разрешённый тип аннотации члена (payload для альтернативы / тип значения константы-члена).
        TypeId annType = INVALID_TYPE_ID;
        if (m.type) {
            annType = semantic::resolveSumMemberAnnotationType(m_actx, *m.type, "variant", variant_name);
        }
        if (!m.value) {
            members.push_back(VariantMemberData{m.name, annType, /*alternative=*/true, {}});
        } else {
            TypeId mtype = annType;
            if (mtype == INVALID_TYPE_ID) {
                mtype = m_actx.facts().exprType(*m.value); // тип из значения
            }
            if (mtype == INVALID_TYPE_ID) {
                mtype = intTypeForLiteral(reg, ordinal);
            }
            // Значение константы-члена — единственный владелец реестр ([fact.owner]). Литеральный текст читается
            // здесь; нелитеральное значение оставляем пустым (диагностику «не реализовано» даёт кодоген).
            std::string vtext;
            if (const HasText* vt = m.value->as_text()) {
                vtext = std::string(vt->text());
            }
            members.push_back(VariantMemberData{m.name, mtype, /*alternative=*/false, std::move(vtext)});
        }
        ++ordinal;
    }
    if (members.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticVariantMust, decl_range, variant_name);
        return;
    }

    const auto variant_keys = m_actx.types().typeStorageKeys(binary_node, variant_name);
    const TypeId variant_id =
        reg.registrar().registerVariantType(variant_name, std::move(members), decl_range, !binary_node.m_trust.empty(), variant_keys.front());
    if (variant_id != INVALID_TYPE_ID && binary_node.visibility == AstNodeBase::Visibility::Protected) {
        reg.registrar().markProtected(variant_id);
    }
    semantic::materializeTypeScopeRoles(m_actx, variant_id);

    if (variant_id == INVALID_TYPE_ID) {
        return;
    }
    semantic::checkDeclarationExportVisibility(m_actx, variant_id, decl_range, "variant type '" + variant_name + "'");
    (void)semantic::finalizeSumTypeName(m_actx, m_core, variant_id, variant_keys, binary_node, decl_range, variant_name);
}

} // namespace trust