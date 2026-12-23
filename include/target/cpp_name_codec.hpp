#pragma once

// Целевой кодек C++-имени Trust-сущности ([target.facts-owner]/[fact.owner]): единственный владелец маппинга
// trust-сегментов области имён/типа в C++-идентификаторы. `target` не зависит от `types`/`ast`:
// роли сегментов и признак extension-namespace определяет языковая модель/кодоген и передаёт сюда.
//
// Extension-namespace (`Class::` — namespace, повторяющий имя типа в той же области) получает
// разделитель `$` в конце сегмента: в Trust-идентификаторах `$` нет (encodeIdent его не порождает),
// а внутренние суффиксы `$<enc>`/`$$<enc>` не имеют закрывающего `$`, поэтому отображение
// инъективно и не конфликтует с внутренними именами.

#include "utils/strings.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

enum class CppScopeSegmentRole : std::uint8_t { kNamespace, kTypeScope };

struct CppScopeSegment {
    std::string_view name;
    CppScopeSegmentRole role = CppScopeSegmentRole::kNamespace;
    bool extensionNamespace = false; ///< namespace-сегмент, совпадающий с типом в той же области
};

/// C++-идентификатор одного scope-сегмента. Extension-namespace получает `$` в конце.
[[nodiscard]] inline std::string cppScopeSegment(const CppScopeSegment& segment) {
    std::string out = utils::encodeIdent(segment.name);
    if (segment.role == CppScopeSegmentRole::kNamespace && segment.extensionNamespace) {
        out.push_back('$');
    }
    return out;
}

/// C++-путь из явных сегментов (роль и extension-признак заданы вызывающим).
[[nodiscard]] inline std::string cppScopePath(std::span<const CppScopeSegment> segments) {
    std::string out;
    for (const CppScopeSegment& segment : segments) {
        if (segment.name.empty()) {
            continue;
        }
        if (!out.empty()) {
            out += "::";
        }
        out += cppScopeSegment(segment);
    }
    return out;
}

/// C++-путь namespace-области по trust-тексту (`a::b`). Все сегменты — Namespace;
/// `isExtension(prefix, segment)` сообщает, является ли сегмент extension-namespace.
template <typename IsExtension>
[[nodiscard]] inline std::string cppNamespacePath(std::string_view trustNs, IsExtension&& isExtension) {
    std::string out;
    std::string prefix;
    std::size_t pos = 0;
    while (pos <= trustNs.size()) {
        const std::size_t sep = trustNs.find("::", pos);
        const std::string_view segment = (sep == std::string_view::npos) ? trustNs.substr(pos) : trustNs.substr(pos, sep - pos);
        if (!segment.empty()) {
            if (!out.empty()) {
                out += "::";
            }
            const bool extension = isExtension(std::string_view(prefix), segment);
            out += cppScopeSegment(CppScopeSegment{segment, CppScopeSegmentRole::kNamespace, extension});
            if (!prefix.empty()) {
                prefix += "::";
            }
            prefix += segment;
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 2;
    }
    return out;
}

/// C++-путь с ролями сегментов (roles — по сегментам namespacePath, внешний→внутренний).
/// Пустой/короткий roles означает «роль по умолчанию — Namespace».
template <typename IsExtension>
[[nodiscard]] inline std::string cppTypedScopePath(std::string_view trustNs, std::span<const CppScopeSegmentRole> roles, IsExtension&& isExtension) {
    std::string out;
    std::string prefix;
    std::size_t index = 0;
    std::size_t pos = 0;
    while (pos <= trustNs.size()) {
        const std::size_t sep = trustNs.find("::", pos);
        const std::string_view segment = (sep == std::string_view::npos) ? trustNs.substr(pos) : trustNs.substr(pos, sep - pos);
        if (!segment.empty()) {
            const CppScopeSegmentRole role = index < roles.size() ? roles[index] : CppScopeSegmentRole::kNamespace;
            const bool extension = role == CppScopeSegmentRole::kNamespace && isExtension(std::string_view(prefix), segment);
            if (!out.empty()) {
                out += "::";
            }
            out += cppScopeSegment(CppScopeSegment{segment, role, extension});
            if (!prefix.empty()) {
                prefix += "::";
            }
            prefix += segment;
            ++index;
        }
        if (sep == std::string_view::npos) {
            break;
        }
        pos = sep + 2;
    }
    return out;
}

} // namespace trust
