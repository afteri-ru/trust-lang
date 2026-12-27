#pragma once

// Слово по позиции в тексте файла — единственная реализация для reader/writer.
// Имя раскрытия (макроса) — проекция текста буфера ([fact.owner]): отдельно не хранится.

#include "utils/strings.hpp"

#include <cstddef>
#include <string_view>

namespace trust {

/// Слово, содержащее 1-based `offset`; пусто при невалидной позиции. `@` — часть слова (имя макроса).
[[nodiscard]] inline std::string_view wordAt(std::string_view text, uint32_t offset) {
    if (offset < 1 || offset > text.size()) {
        return {};
    }
    const std::size_t pos = offset - 1;
    if (!utils::isMacroNameByte(text[pos])) {
        return {};
    }
    std::size_t start = pos;
    while (start > 0 && utils::isMacroNameByte(text[start - 1])) {
        --start;
    }
    std::size_t end = pos;
    while (end < text.size() && utils::isMacroNameByte(text[end])) {
        ++end;
    }
    return text.substr(start, end - start);
}

} // namespace trust