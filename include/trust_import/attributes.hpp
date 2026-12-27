// Каталог C++-атрибутов: единственный владелец решения «атрибут × место объявления →
// переносимый атрибут TrustLang либо причина отказа». Смысл атрибута типизирован; текст
// используется только для диагностики и справки.
#pragma once

#include <string>

namespace trust_import {

enum class CppAttributeKind {
    Virtual,
    NoDiscard,
    Deprecated,
    MaybeUnused,
    NoUniqueAddress,
    NoReturn,
    NoExcept,
    Override,
    Final,
    AlwaysInline,
    NoInline,
    Flatten,
    Hot,
    Cold,
    Used,
    Unused,
    Visibility,
    Aligned,
    Packed,
    Section,
    Likely,
    Unlikely,
    Fallthrough,
    Assume,
    CarriesDependency,
    Indeterminate,
    Other,
};

enum class AttributeCarrier {
    NativeEntity,
    NativeClassMethod,
    NativeClassField,
    NativeClassStaticField,
    NativeEnumMember,
    Parameter,
};

enum class AttributeSupport {
    Supported,
    NoTrustEquivalent,
    NotAllowedOnNative,
    Unknown,
};

struct CppAttribute {
    CppAttributeKind m_kind = CppAttributeKind::Other;
    std::string m_name;   ///< написание C++-атрибута для диагностики
    std::string m_detail; ///< аргумент/уточнение для диагностики
};

struct AttributeDecision {
    AttributeSupport m_support = AttributeSupport::Unknown;
    std::string m_trust_attribute; ///< имя TrustLang-атрибута без `@[...]`; только при Support
    std::string m_reason;          ///< человекочитаемая причина отказа
};

[[nodiscard]] AttributeDecision decideAttribute(const CppAttribute& attribute, AttributeCarrier carrier);

/// Полный перечень правил для разработчиков (`--list-attributes`).
[[nodiscard]] std::string attributeCatalogText();

} // namespace trust_import
