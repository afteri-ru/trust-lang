// trust/io.hpp - I/O helpers for the Trust runtime.
// Delivery: package file `include/trust/io.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// The backing symbol trust::outs() is provided by the linked trust-runtime
// library (src/utils/io/io.cpp), which is why it is only forward-declared here.

#pragma once

#include <istream>
#include <ostream>
#include <string>
#include <utility>
#if __cplusplus >= 202002L
#include <format>
#endif

#include "trust/unicode.hpp"

namespace trust {

/// Глобальный stdout-поток (предоставляется trust-runtime библиотекой).
std::ostream& outs();

/// Глобальный stderr-поток (предоставляется trust-runtime библиотекой).
std::ostream& errs();

/// Читает файл `path` целиком в строку (бинарно, без перекодировки). Недоступный/нечитаемый файл —
/// `std::runtime_error` (тихого fallback нет). Реализация — в trust-runtime (`src/utils/io/io.cpp`).
/// Потребитель — генератор DFA-лексеров (сгенерированный модуль читает входной `.src` по аргументу).
std::string readFile(std::string const& path);

/// Читает одну строку из потока (до '\n', сам символ не входит). EOF/ошибка чтения —
/// `std::runtime_error` (тихого «пусто» нет). Реализация — в trust-runtime (`src/utils/io/io.cpp`).
/// Бэкенд для `fstream.getline`/`readAll`.
std::string readLine(std::istream& in);

/// Читает ОСТАТОК потока целиком (бинарно, без перекодировки). Ошибка чтения — `std::runtime_error`.
std::string readAll(std::istream& in);

/// Записывает сырые байты строки в поток (`ostream::write`). Поток в состоянии ошибки —
/// `std::runtime_error` (без молчаливого игнорирования).
void writeStream(std::ostream& out, std::string const& data);

#if __cplusplus >= 202002L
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

/// Форматирует аргументы в стиле std::format и выводит результат в stderr (trust::errs()).
/// Бэкенд для DSL-макроса `eprint(fmt, args...)` (симметрично `_print_`).
template <typename... Args>
void _eprint_(std::format_string<Args...> fmt, Args&&... args) {
    errs() << std::format(fmt, std::forward<Args>(args)...);
}

/// Широкая форматная строка для stderr (`@eprint(L"…", args...)`).
template <typename... Args>
void _eprint_(std::wformat_string<Args...> fmt, Args&&... args) {
    const std::wstring text = std::format(fmt, std::forward<Args>(args)...);
    errs() << unicode::toNarrow(std::wstring_view(text));
}
#endif // __cplusplus >= 202002L

} // namespace trust
