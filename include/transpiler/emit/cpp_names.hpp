#pragma once

// Единая проекция trust-имени в C++-имя для кодогена ([fact.owner]/[target.facts-owner]): построение namespace-пути
// с ролями/extension-признаком через целевой кодек `target/cpp_name_codec.hpp`. Scope-aware
// предикат «сегмент совпадает с пользовательским типом в той же области» принадлежит `types`.

#include "target/cpp_name_codec.hpp"
#include "types/type_read.hpp"
#include "utils/strings.hpp"

#include <string>
#include <string_view>

namespace trust {

/// Абсолютный trust-путь namespace-области: `enclosing` + непустые сегменты `nsText`.
/// Нужен extension-предикату при вложенных namespace-блоках (`A:: { C:: ... }` → `A::C`).
[[nodiscard]] inline std::string absoluteTrustNamespacePath(std::string_view enclosing, std::string_view nsText) {
    std::string out(enclosing);
    std::size_t pos = 0;
    while (pos <= nsText.size()) {
        const std::size_t sep = nsText.find("::", pos);
        const std::string_view segment = (sep == std::string_view::npos) ? nsText.substr(pos) : nsText.substr(pos, sep - pos);
        if (!segment.empty()) {
            if (!out.empty()) {
                out += "::";
            }
            out += segment;
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 2;
    }
    return out;
}

/// C++-путь namespace-области с учётом extension-namespace-сегментов (`Class::` → `Class$`).
/// `enclosingTrustNs` — абсолютный trust-путь уже открытых namespace-блоков (для вложенных).
[[nodiscard]] inline std::string namespaceCppPath(const TypeReadModel& reg, std::string_view trustNs, std::string_view enclosingTrustNs = {}) {
    return cppNamespacePath(trustNs, [&reg, enclosingTrustNs](std::string_view prefix, std::string_view segment) {
        std::string parent(enclosingTrustNs);
        if (!prefix.empty()) {
            if (!parent.empty()) {
                parent += "::";
            }
            parent += prefix;
        }
        return reg.hasCppTypeInScope(parent, segment);
    });
}

/// C++-имя trust-сущности по (возможно квалифицированному) trust-имени:
/// `ns::f` → `ns::f`, `ns::Class::f` → `ns::Class::f`, `::f` → `f`.
[[nodiscard]] inline std::string qualifiedCppName(const TypeReadModel& reg, std::string_view trustName) {
    std::string_view qualified = trustName;
    if (qualified.rfind("::", 0) == 0) {
        qualified.remove_prefix(2); // глобальная область `::f`
    }
    const std::size_t sep = qualified.rfind("::");
    if (sep == std::string_view::npos) {
        return utils::cppIdent(qualified);
    }
    return namespaceCppPath(reg, qualified.substr(0, sep)) + "::" + utils::cppIdent(qualified.substr(sep + 2));
}

} // namespace trust
