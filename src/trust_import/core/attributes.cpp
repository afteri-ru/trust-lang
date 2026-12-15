#include "trust_import/attributes.hpp"

#include "attrs/attr_builtin.hpp"

#include <array>
#include <string_view>

namespace trust_import {
namespace {

/// Правило отображения C++-атрибута в имя TrustLang-атрибута. Применимость, арность и
/// перечень встроенных атрибутов — в общей таблице `attrs` (второго каталога нет).
struct CatalogEntry {
    CppAttributeKind m_kind;
    std::string_view m_name;
    std::string_view m_trust_attribute; ///< пусто — эквивалента в языке нет
};

constexpr std::array<CatalogEntry, 26> kCatalog = {{
    {CppAttributeKind::Virtual, "virtual", "virtual"},
    {CppAttributeKind::NoDiscard, "nodiscard", "nodiscard"},
    {CppAttributeKind::Deprecated, "deprecated", "deprecated"},
    {CppAttributeKind::MaybeUnused, "maybe_unused", "maybe_unused"},
    {CppAttributeKind::NoUniqueAddress, "no_unique_address", "no_unique_address"},
    {CppAttributeKind::NoReturn, "noreturn", "noreturn"},
    {CppAttributeKind::NoExcept, "noexcept", "noexcept"},
    {CppAttributeKind::Override, "override", "override"},
    {CppAttributeKind::Final, "final", ""},
    {CppAttributeKind::AlwaysInline, "gnu::always_inline", "always_inline"},
    {CppAttributeKind::NoInline, "gnu::noinline", "noinline"},
    {CppAttributeKind::Flatten, "gnu::flatten", "flatten"},
    {CppAttributeKind::Hot, "gnu::hot", "hot"},
    {CppAttributeKind::Cold, "gnu::cold", "cold"},
    {CppAttributeKind::Used, "gnu::used", "used"},
    {CppAttributeKind::Unused, "gnu::unused", "unused"},
    {CppAttributeKind::Visibility, "gnu::visibility", "visibility"},
    {CppAttributeKind::Aligned, "gnu::aligned", "aligned"},
    {CppAttributeKind::Packed, "gnu::packed", "packed"},
    {CppAttributeKind::Section, "gnu::section", "section"},
    {CppAttributeKind::Likely, "likely", "likely"},
    {CppAttributeKind::Unlikely, "unlikely", "unlikely"},
    {CppAttributeKind::Fallthrough, "fallthrough", ""},
    {CppAttributeKind::Assume, "assume", ""},
    {CppAttributeKind::CarriesDependency, "carries_dependency", ""},
    {CppAttributeKind::Indeterminate, "indeterminate", ""},
}};

const CatalogEntry* entryFor(CppAttributeKind kind) {
    for (const CatalogEntry& entry : kCatalog) {
        if (entry.m_kind == kind) {
            return &entry;
        }
    }
    return nullptr;
}

bool trustHasAttribute(std::string_view name) {
    return !name.empty() && trust::builtinAttrRule(name) != nullptr;
}

std::string carrierList(const trust::BuiltinAttrRule& rule) {
    if (rule.m_carriers == trust::allAttrCarriers()) {
        return "all carriers (validated by owner pass)";
    }
    std::string out;
    for (unsigned index = 0; index < static_cast<unsigned>(trust::AttrCarrier::Count); ++index) {
        const auto carrier = static_cast<trust::AttrCarrier>(index);
        if ((rule.m_carriers & trust::attrCarrierBit(carrier)) == 0) {
            continue;
        }
        if (!out.empty()) {
            out += ", ";
        }
        out += trust::attrCarrierName(carrier);
    }
    return out.empty() ? "none" : out;
}

} // namespace

AttributeDecision decideAttribute(const CppAttribute& attribute, AttributeCarrier carrier) {
    AttributeDecision decision;
    const CatalogEntry* entry = entryFor(attribute.m_kind);
    if (entry == nullptr) {
        decision.m_support = AttributeSupport::Unknown;
        decision.m_reason = "unknown C++ attribute (not described by trust-import)";
        return decision;
    }
    if (attribute.m_kind == CppAttributeKind::Virtual) {
        if (carrier == AttributeCarrier::NativeClassMethod) {
            decision.m_support = AttributeSupport::Supported;
            decision.m_trust_attribute = std::string(entry->m_trust_attribute);
            return decision;
        }
        decision.m_support = AttributeSupport::NotAllowedOnNative;
        decision.m_reason = "TrustLang @[virtual] is not applicable to this declaration";
        return decision;
    }
    const bool has_equivalent = trustHasAttribute(entry->m_trust_attribute);
    decision.m_reason = has_equivalent ? "TrustLang has the attribute, but it cannot be applied to a native declaration "
                                         "(the C++ header owns the declaration; no C++ declaration is generated)"
                                       : "TrustLang has no attribute with this C++ meaning";
    decision.m_support = has_equivalent ? AttributeSupport::NotAllowedOnNative : AttributeSupport::NoTrustEquivalent;
    return decision;
}

std::string attributeCatalogText() {
    std::string text = "C++ attributes imported into TrustLang native interfaces:\n"
                       "  source attribute -> TrustLang attribute (accepted carriers)\n"
                       "  virtual -> @[virtual] (method of a native class)\n"
                       "\n"
                       "C++ attributes intentionally not carried into a TrustLang declaration:\n";
    for (const CatalogEntry& entry : kCatalog) {
        if (entry.m_kind == CppAttributeKind::Virtual) {
            continue;
        }
        text += "  ";
        text += entry.m_name;
        text +=
            trustHasAttribute(entry.m_trust_attribute) ? " — TrustLang attribute exists, but no native carrier accepts it\n" : " — no TrustLang equivalent\n";
    }
    text += "  any other attribute (clang/vendor) — unknown; reported and omitted\n"
            "\n"
            "TrustLang built-in attributes (shared attrs table):\n";
    for (const trust::BuiltinAttrRule& rule : trust::builtinAttrRules()) {
        text += "  ";
        text += rule.m_name;
        text += " [";
        text += carrierList(rule);
        text += "]\n";
    }
    text += "\nThe C++ header remains the owner of the declaration, its attributes and ABI.\n";
    return text;
}

} // namespace trust_import
