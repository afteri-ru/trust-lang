// Единый путь интернирования типового параметра с границей `T:Bound`:
// см. include/semantic/typer/template_param.hpp.
#include "semantic/typer/template_param.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "ast/token_type.hpp"
#include "semantic/core/type_resolver.hpp"
#include "semantic/typer/type_set.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/type_subtype.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "types/typekind.hpp"

#include <optional>
#include <string>
#include <vector>

namespace trust::semantic {

namespace {

/// Ветки inline-набора из узла: члены разрешены (`parseTypeSetMembers`), знак '-' приписывает
/// подтип последней ветке. Пусто/N-веток с невалидным членом — сборка невозможна (INVALID у вызывающего).
std::optional<std::vector<TypeSetBranchData>> inlineSetBranches(const TypeResolution& types, const Sequence& node) {
    const std::vector<TypeSetMemberSpec> members = parseTypeSetMembers(node, types);
    std::vector<TypeSetBranchData> branches;
    if (node.isConjunctGroup) {
        // ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)`: одна ветка; первый элемент — root, прочие — conjuncts.
        std::vector<TypeId> patterns;
        BoundRelation relation = BoundRelation::kNominal;
        for (std::size_t i = 0; i < members.size(); ++i) {
            const TypeSetMemberSpec& member = members[i];
            TypeId pattern = INVALID_TYPE_ID;
            if (member.typeNode != nullptr && member.typeNode->kind() == ParserToken::Kind::DictLiteral) {
                const std::optional<TypeId> requirement = requirementTypeOfPattern(types, nullptr, static_cast<DictLiteralNode&>(*member.typeNode));
                if (!requirement.has_value()) {
                    return std::nullopt;
                }
                pattern = *requirement;
            } else if (member.typeNode != nullptr && member.type != INVALID_TYPE_ID) {
                pattern = member.type;
            } else {
                return std::nullopt;
            }
            if (i == 0) {
                relation = member.relation;
            }
            patterns.push_back(pattern);
        }
        if (patterns.empty()) {
            return std::nullopt;
        }
        TypeSetBranchData branch{patterns.front(), {}, relation};
        branch.conjuncts.assign(patterns.begin() + 1, patterns.end());
        branches.push_back(std::move(branch));
    } else {
        for (const TypeSetMemberSpec& member : members) {
            if (member.typeNode != nullptr && member.typeNode->kind() == ParserToken::Kind::DictLiteral) {
                // Ветка-ОБРАЗЕЦ требований к ПОЛЯМ: интернируем требование (и TypeId — на узел для кодогена).
                const std::optional<TypeId> requirement = requirementTypeOfPattern(types, nullptr, static_cast<DictLiteralNode&>(*member.typeNode));
                if (!requirement.has_value()) {
                    return std::nullopt;
                }
                branches.push_back(TypeSetBranchData{*requirement, {}, BoundRelation::kFields});
                continue;
            }
            if (member.typeNode == nullptr || member.type == INVALID_TYPE_ID) {
                return std::nullopt;
            }
            if (member.isMinus) {
                if (branches.empty()) {
                    return std::nullopt;
                }
                branches.back().excluded.push_back(member.type);
            } else {
                branches.push_back(TypeSetBranchData{member.type, {}, member.relation});
            }
        }
        if (branches.empty()) {
            return std::nullopt;
        }
    }
    // Некорректный набор не материализуем: дубль/пересечение головных типов уже отвергнуты
    // валидатором (объявление диагностировано), а интернер обязан получать только корректный набор.
    const TypeReadModel& reg = types.registry().read();
    for (const TypeSetBranchData& branch : branches) {
        // Структурная ветка требует образец-запись; невалидный образец не материализуется
        // (объявление уже диагностировано валидатором).
        if (isStructuralRelation(branch.relation)) {
            const TypeId root = reg.store().desugaredTypeId(branch.root);
            const bool isRequirement = reg.store().getTypeDataAs<RequirementTypeData>(root) != nullptr;
            // Системные интерфейсы-core (`:IComparable`/`:IEquatable`) — допустимый структурный образец
            // (стандартная функциональность на intrinsic-операторах); обычный образец — record.
            if (!isRequirement && !isSystemInterfaceType(root, reg) && !reg.store().isRecordType(root)) {
                return std::nullopt;
            }
        }
    }
    for (std::size_t i = 0; i < branches.size(); ++i) {
        for (std::size_t j = i + 1; j < branches.size(); ++j) {
            // Несравнимость/уникальность головных типов — только среди НОМИНАЛЬНЫХ веток:
            // структурная ветка цепочки не образует.
            const bool bothNominal = branches[i].relation == BoundRelation::kNominal && branches[j].relation == BoundRelation::kNominal;
            if (bothNominal && (branches[i].root == branches[j].root || isSubtypeOf(reg, branches[i].root, branches[j].root) ||
                                isSubtypeOf(reg, branches[j].root, branches[i].root))) {
                return std::nullopt;
            }
        }
    }
    return branches;
}

/// Граница `T:Bound` из узла аннотации: набор как есть, одиночный тип-класс — одно-веточный набор
/// (единый вид проверки членства). INVALID - аннотация не разрешилась либо форма не поддержана.
TypeId boundTypeOf(const TypeResolution& types, const AstNodeBase& node) {
    const TypeId asSet = annotationTypeSetId(types, node);
    if (asSet != INVALID_TYPE_ID) {
        return asSet;
    }
    if (node.kind() != ParserToken::Kind::TypeName) {
        return INVALID_TYPE_ID;
    }
    TypeSystem& reg = types.registry();
    const std::optional<TypeId> resolved = types.resolveTypeRef(node);
    if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    return reg.interner().getOrCreateTypeSetType("", {TypeSetBranchData{getUnqualifiedType(reg.read().store().desugaredTypeId(*resolved)), {}}});
}

} // namespace

TypeId annotationTypeSetId(const TypeResolution& types, const AstNodeBase& typeNode) {
    TypeSystem& reg = types.registry();
    if (typeNode.kind() == ParserToken::Kind::TypeName) {
        const std::optional<TypeId> resolved = types.resolveTypeRef(typeNode);
        if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        // Уже набор (`:combi`) - граница им и является (не оборачивать в набор наборов).
        const TypeId canal = reg.read().store().desugaredTypeId(*resolved);
        return typeGroupOf(canal) == Group::kTypeSets ? canal : INVALID_TYPE_ID;
    }
    if (typeNode.kind() != ParserToken::Kind::TypeSet) {
        return INVALID_TYPE_ID;
    }
    const std::optional<std::vector<TypeSetBranchData>> branches = inlineSetBranches(types, static_cast<const Sequence&>(typeNode));
    if (!branches.has_value()) {
        return INVALID_TYPE_ID;
    }
    return reg.interner().getOrCreateTypeSetType("", *branches);
}

bool isTypeSetParam(const TypeReadModel& reg, TypeId param) {
    if (param == INVALID_TYPE_ID) {
        return false;
    }
    const auto* data = reg.store().getTypeDataAs<TemplateParamTypeData>(reg.store().desugaredTypeId(param));
    return data != nullptr && data->name == kTypeSetParamName;
}

std::optional<TypeId> valueTemplateParamType(const TypeResolution& types, const TemplateParam& binder) {
    if (!binder.m_type || binder.m_type->kind() != ParserToken::Kind::TypeName) {
        return std::nullopt;
    }
    const std::optional<TypeId> resolved = types.resolveTypeRef(*binder.m_type);
    if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeReadModel& reg = types.registry().read();
    const TypeId unqualified = getUnqualifiedType(*resolved);
    const TypeId canonical = reg.store().desugaredTypeId(unqualified);
    // Только ФУНДАМЕНТАЛЬНЫЙ встроенный тип (НЕ алиас): алиас (`:Integer`→`Int64`, `:Byte`→`UInt8`,
    // `:Double`→`Float64`, …) — это существующий идиом ГРАНИЦЫ (числовая граница проецируется в
    // C++-концепт по группе), а не тип значения параметра.
    if (canonical != unqualified) {
        return std::nullopt;
    }
    const Group group = reg.groupOf(canonical);
    // КОНКРЕТНЫЙ встроенный значимый тип (числа/логический/символ) — это значение параметра;
    // набор/класс/структура остаются типовым параметром `T:Bound`.
    if (group == Group::kIntegers || group == Group::kUnsigned || group == Group::kNumbers || group == Group::kLogical || group == Group::kChars) {
        return canonical;
    }
    return std::nullopt;
}

TypeId templateParamTypeId(const TypeResolution& types, TypeSystem& reg, const TemplateParam& binder, TypeId owner, uint32_t depth, uint32_t index) {
    TypeId bound = INVALID_TYPE_ID;
    if (binder.m_type) {
        bound = boundTypeOf(types, *binder.m_type);
    }
    return reg.interner().getOrCreateTemplateParamType(requiredText(binder), owner, depth, index, bound);
}

} // namespace trust::semantic
