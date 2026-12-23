#pragma once

// OutputBuffer: буфер prepend-данных выходного C++ файла.

#include <map>
#include <set>
#include <string>
#include <string_view>

namespace trust {

struct OutputBuffer {
    // ns -> set of unique prefix strings
    std::map<std::string, std::set<std::string>> m_prefixes;
    // Непорядковый «leading» префикс, эмитится ПЕРВЫМ (до отсортированного множества m_prefixes).
    // Используется для шапки автогенерируемого файла/лицензии, чтобы они были первой строкой;
    // prependLeading() вставляет в начало — последний добавленный leading оказывается первым.
    std::string m_leading;
    // Хвостовая (postlude) секция: эмитится ПОСЛЕ тела файла. Нужна для кода, который обязан стоять
    // после ВСЕХ `namespace`-областей тела (напр. `std::formatter<T>` для типа в `ns` — специализация
    // обязана быть в глобальном `namespace std`).
    std::string m_postlude;

    void prepend(std::string_view text, std::string_view ns = "");
    void prependLeading(std::string_view text);
    void appendPostlude(std::string_view text) { m_postlude.append(text); }
    std::string build(unsigned indentSize = 4) const;
};

} // namespace trust
