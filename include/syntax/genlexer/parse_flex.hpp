// Разбор описания Flex (.l) в модель LexSpec. Вход — тот же файл, что получает flex.
#pragma once

#include <string>
#include <string_view>

#include "syntax/genlexer/spec.hpp"

namespace lexgen {

/// Разбирает файл описания. Нарушение синтаксиса/контракта — SpecError с диагностикой.
[[nodiscard]] LexSpec parseFlexFile(const std::string& path);

/// То же для текста в памяти (`source_name` — для диагностик).
[[nodiscard]] LexSpec parseFlexText(std::string_view text, std::string_view source_name);

} // namespace lexgen