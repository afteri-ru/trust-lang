#pragma once

// Чтение элементов списков AST (ElementMember) — единый источник для анализаторов,
// без дублирования разбора формы позиции по месту.

#include "ast/ast_nodes.hpp"

#include <optional>
#include <string>
#include <vector>

namespace trust {

// Имя и значение элемента коллекции из m_body: ElementMember → (text, m_value), иначе сам узел — значение.
inline void collectionElementNameValue(const AstNodeBase* el, std::string& name, const AstNodeBase*& value) {
    name.clear();
    value = el;
    if (!el) {
        return;
    }
    if (el->is<ElementMember>()) {
        const auto& a = static_cast<const ElementMember&>(*el);
        name = std::string(a.text());
        value = a.m_value.get();
    }
}

// Член enum/variant из ElementMember. Безнарный член `HIGH` (пустое имя, значение-Ident):
// имя лежит в значении, само значение отбрасывается.
struct EnumVariantMember {
    std::string name;
    AstNodePtr value; // nullptr — безнарный (нет значения)
    AstNodePtr type;  // явный тип (nullptr — нет)
};

inline EnumVariantMember enumVariantMember(const ElementMember& a) {
    EnumVariantMember m;
    m.name = enumVariantMemberName(a);
    m.value = isBareEnumVariantMember(a) ? nullptr : a.m_value; // безнарный: имя взято из значения — значения нет
    m.type = a.m_type;
    return m;
}

// Обход узлов-ролей списка (Parameter/TemplateParam) в порядке объявления; позиция нужна правилам trailing-pack.
template <typename Node, typename Fn>
void forEachArgParam(const std::optional<std::vector<AstNodePtr>>& params, Fn&& fn) {
    if (!params.has_value()) {
        return;
    }
    for (std::size_t i = 0; i < params->size(); ++i) {
        const auto& node = (*params)[i];
        if (!node || !node->is<Node>()) {
            continue;
        }
        fn(static_cast<const Node&>(*node), i);
    }
}

} // namespace trust
