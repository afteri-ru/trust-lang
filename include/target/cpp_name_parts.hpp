#pragma once

// Разбор C++-имени (namespace-сегменты + собственное имя) — общий контракт целевых имён:
// используется и семантикой (проверка достижимости export-имени), и кодогеном (эмиссия/ABI).
// Единственное место разбора `ns::sub::name` ([fact.owner]/[target.facts-owner]).

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// C++-имя, разложенное на namespace-сегменты и собственное имя сущности.
struct CppQualifiedParts {
    std::vector<std::string> namespaces;
    std::string name;
};

inline CppQualifiedParts splitCppName(std::string_view cppName) {
    CppQualifiedParts out;
    std::string_view rest = cppName;
    for (std::size_t sep = rest.find("::"); sep != std::string_view::npos; sep = rest.find("::")) {
        out.namespaces.emplace_back(rest.substr(0, sep));
        rest.remove_prefix(sep + 2);
    }
    out.name = std::string(rest);
    return out;
}

/// Строковая форма namespace-пути из сегментов (`a` + `b` → `a::b`) — для диагностик.
[[nodiscard]] inline std::string namespacePathString(const std::vector<std::string>& segments) {
    std::string path;
    for (const std::string& ns : segments) {
        path += (path.empty() ? "" : "::");
        path += ns;
    }
    return path;
}

/// C++-only имя (namespace/template), несовместимое с C-сцеплением экспорта: `std::string`,
/// `Foo<T>`. ЕДИНЫЙ предикат для функции и переменной (`@[export@]`/`@[link@]` с `extern "C"`).
[[nodiscard]] inline bool requiresCppLinkage(std::string_view cppTypeName) noexcept {
    return cppTypeName.find('<') != std::string_view::npos || cppTypeName.find("::") != std::string_view::npos;
}

/// namespace-сегменты, которые ещё нужно открыть, чтобы полное C++-имя `target` было достижимо из
/// уже открытых `openStack` (символ в `@[export(\"a::b::c\")@]` — ПОЛНОЕ C++-имя, [antipatterns.forbidden]): совпавший
/// префикс уже открыт областью (`ns:: { ... }`) и повторно не открывается. `nullopt` — `openStack`
/// не является префиксом `target`: символ недостижим из текущей области (не «глубже», а вне неё).
[[nodiscard]] inline std::optional<std::vector<std::string>> namespacesToOpenForFullName(const std::vector<std::string>& target,
                                                                                         const std::vector<std::string>& openStack) {
    if (openStack.size() > target.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < openStack.size(); ++i) {
        if (openStack[i] != target[i]) {
            return std::nullopt;
        }
    }
    return std::vector<std::string>(target.begin() + static_cast<std::ptrdiff_t>(openStack.size()), target.end());
}

} // namespace trust
