// trust/io.hpp - I/O helpers for the Trust runtime.
// Delivery: package file `include/trust/io.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// The backing symbol trust::outs() is provided by the linked trust-runtime
// library (src/utils/io/io.cpp), which is why it is only forward-declared here.

#pragma once

#include <format>
#include <ostream>
#include <string>
#include <utility>

#include "trust/unicode.hpp"

namespace trust {

/// Глобальный stdout-поток (предоставляется trust-runtime библиотекой).
std::ostream& outs();

/// Форматирует аргументы в стиле std::format и выводит результат в trust::outs().
/// Бэкенд для DSL-макроса `print(fmt, args...)`. Имя `_print_` (а не `print`) выбрано,
/// чтобы тело макроса `print(...)` не пересекалось с нативным именем в replacement.
template <typename... Args>
void _print_(std::format_string<Args...> fmt, Args&&... args) {
    outs() << std::format(fmt, std::forward<Args>(args)...);
}

/// Широкая форматная строка (`@print(L"…", args...)`): форматирование в std::wstring, затем
/// перекодировка в UTF-8 единым кодеком перед выводом в char-поток.
template <typename... Args>
void _print_(std::wformat_string<Args...> fmt, Args&&... args) {
    const std::wstring text = std::format(fmt, std::forward<Args>(args)...);
    outs() << unicode::toNarrow(std::wstring_view(text));
}

} // namespace trust
