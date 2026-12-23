#pragma once

// Синтаксическая классификация DictLiteral как ОБЪЯВЛЕНИЯ sum-типа `:Enum`/`:Variant`.
// ЕДИНЫЙ владелец правила ([fact.single-derivation]): постфикс `(...):Enum/:Variant` — объявление, префикс `:Enum(...)` —
// type-call (значение). Имя категории берётся из единственного источника `type_category`.

#include "ast/ast_nodes.hpp"
#include "types/names.hpp"

#include <cstdint>
#include <string_view>

namespace trust {

/// Вид ОБЪЯВЛЕНИЯ sum-типа по аннотации `DictLiteralNode::m_type`.
enum class EnumVariantDeclKind : std::uint8_t { None, Enum, CEnum, Variant };

/// Вид объявления `:Enum`/`:Variant` из `DictLiteralNode`. `None` — обычный словарь/кортеж,
/// либо префиксная форма `:Enum(...)`/`:Variant(...)` (type-call-значение, не объявление).
[[nodiscard]] inline EnumVariantDeclKind enumVariantDeclKindOf(const DictLiteralNode& n) noexcept {
    if (n.prefix || !n.m_type) {
        return EnumVariantDeclKind::None;
    }
    const HasText* annotation = n.m_type->as_text();
    if (annotation == nullptr) {
        return EnumVariantDeclKind::None;
    }
    const std::string_view name = annotation->text();
    if (name == type_category::Enum) {
        return EnumVariantDeclKind::Enum;
    }
    if (name == type_category::CEnum) {
        return EnumVariantDeclKind::CEnum;
    }
    if (name == type_category::Variant) {
        return EnumVariantDeclKind::Variant;
    }
    return EnumVariantDeclKind::None;
}

} // namespace trust