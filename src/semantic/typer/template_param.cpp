// Единый путь интернирования типового параметра с границей `T:Bound`:
// см. include/semantic/typer/template_param.hpp.
#include "semantic/typer/template_param.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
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

ExplicitTemplateArgBinding bindExplicitTemplateArgs(const TypeResolution& types, const FuncDecl& callee, const IdentType& ident) {
    ExplicitTemplateArgBinding out;
    const std::vector<TemplateArg>* args = ident.isTemplate() ? &*ident.templateArgs() : nullptr;
    out.provided = args != nullptr ? args->size() : 0;
    const std::vector<const TemplateParam*> binders = ast::templateBindersOf(callee);
    if (binders.empty()) {
        out.arityOk = (out.provided == 0);
        return out;
    }
    // Типовой pack — замыкающий и забирает остаток аргументов; прочие биндеры (включая
    // value-параметры) занимают ровно одну позицию.
    std::size_t minArgs = 0;
    bool hasPack = false;
    for (const TemplateParam* binder : binders) {
        if (binder->isTypePack) {
            hasPack = true;
        } else {
            ++minArgs;
        }
    }
    out.expected = minArgs;
    out.arityOk = hasPack ? (out.provided >= minArgs) : (out.provided == minArgs);
    if (!out.arityOk) {
        return out;
    }
    TypeSystem& reg = types.registry();
    std::size_t argPos = 0;
    for (const TemplateParam* binderPtr : binders) {
        const TemplateParam& binder = *binderPtr;
        if (binder.isValueTemplateParam) {
            ++argPos; // value-аргумент остаётся в AST (кодоген печатает его выражением)
            continue;
        }
        const TypeId pid = templateParamTypeId(types, reg, binder, INVALID_TYPE_ID, 0, 0);
        if (binder.isTypePack) {
            TemplateBinding binding{pid, true, {}};
            for (; argPos < out.provided; ++argPos) {
                const TemplateArg& ta = (*args)[argPos];
                const std::optional<TypeId> at = ta.node ? types.resolveTypeRef(*ta.node) : std::nullopt;
                if (!at.has_value() || *at == INVALID_TYPE_ID) {
                    out.resolved = false;
                    continue;
                }
                binding.types.push_back(getUnqualifiedType(*at));
            }
            out.bindings.push_back(std::move(binding));
            continue;
        }
        const TemplateArg& ta = (*args)[argPos++];
        const std::optional<TypeId> at = ta.node ? types.resolveTypeRef(*ta.node) : std::nullopt;
        if (!at.has_value() || *at == INVALID_TYPE_ID) {
            out.resolved = false;
            continue;
        }
        out.bindings.push_back(TemplateBinding{pid, false, {getUnqualifiedType(*at)}});
    }
    return out;
}

void appendResolvedTemplateArgs(const TypeResolution& types, TypeSystem& reg, const FuncDecl& callee, const TemplateBindings& bindings,
                                std::vector<TypeId>& out) {
    for (const TemplateParam* binder : ast::templateBindersOf(callee)) {
        if (binder->isValueTemplateParam) {
            continue;
        }
        const TypeId paramId = templateParamTypeId(types, reg, *binder, INVALID_TYPE_ID, 0, 0);
        for (const TemplateBinding& binding : bindings) {
            if (binding.param != paramId) {
                continue;
            }
            if (binding.isPack) {
                out.insert(out.end(), binding.types.begin(), binding.types.end());
            } else if (!binding.types.empty()) {
                out.push_back(binding.types.front());
            }
            break;
        }
    }
}

} // namespace trust::semantic
