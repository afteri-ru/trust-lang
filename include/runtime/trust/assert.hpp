// trust/assert.hpp - runtime error helpers for the Trust runtime.
// Delivery: package file `include/trust/assert.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// The backing symbols trust::errs() and trust::utils::backtraceString() are
// provided by the linked trust-runtime library (src/utils/io/io.cpp and
// src/utils/proc/backtrace.cpp), which is why they are only forward-declared here.

#pragma once

#include <cstdlib>
#include <ostream>
#include <string>
#if __cplusplus >= 201703L
#include <string_view>
#endif
#if __cplusplus >= 202002L
#include <format>
#endif

namespace trust {

/// Глобальный stderr-поток (предоставляется trust-runtime библиотекой).
std::ostream& errs();

namespace utils {
/// Стек вызовов (предоставляется trust-runtime библиотекой).
std::string backtraceString(int max_frames);
} // namespace utils

// Готовое сообщение БЕЗ плейсхолдеров: кодоген overflow-check/деления эмитит именно эту форму
// (`trust::formatMessage("file", line, "text")`), поэтому `std::format` (C++20) не требуется.
// Перегрузка доступна с C++17 (ниже — форма на `std::string`) и не конфликтует с шаблонной форматной
// формой: при отсутствии аргументов форматирования нешаблонная перегрузка выигрывает разрешение.
#if __cplusplus >= 201703L
inline std::string formatMessage(std::string_view file, int line, std::string_view msg) {
    std::string_view fname = file;
    if (auto pos = file.rfind('/'); pos != std::string_view::npos) {
        fname = file.substr(pos + 1);
    }
    std::string result;
    result.reserve(fname.size() + msg.size() + 24);
    result.append(fname);
    result.push_back(':');
    result.append(std::to_string(line));
    result.append(": ");
    result.append(msg);
    return result;
}
#else
inline std::string formatMessage(const std::string& file, int line, const std::string& msg) {
    std::string fname = file;
    if (auto pos = file.rfind('/'); pos != std::string::npos) {
        fname = file.substr(pos + 1);
    }
    return fname + ":" + std::to_string(line) + ": " + msg;
}
#endif

#if __cplusplus >= 202002L
/// Форматирует диагностическое сообщение с префиксом "файл:строка:". Требует `std::format` (C++20).
template <typename... Args>
std::string formatMessage(std::string_view file, int line, std::format_string<Args...> fmt, Args&&... args) {
    std::string_view fname = file;
    if (auto pos = file.rfind('/'); pos != std::string_view::npos) {
        fname = file.substr(pos + 1);
    }
    return std::format("{}:{}: {}", fname, line, std::format(fmt, std::forward<Args>(args)...));
}
#endif // __cplusplus >= 202002L

/// Проверка утверждения/завершение (единая точка abort для assert/verify и ручного abort).
/// Вызывается ТОЛЬКО при провале условия через short-circuit `cond || _abort_(...)`
/// в макросе: печатает сообщение вида `file:line: expr` в trust::errs() (и, если trace == true,
/// стек вызовов) и завершает процесс БЕЗ core-dump (std::_Exit(EXIT_FAILURE)).
/// `expr` - текст сообщения; для форматной формы `@assert(cond, 'fmt', args...)` это результат
/// `std::format(fmt, args...)`, вычисляемый в точке вызова.
/// `[[noreturn]]` и возврат `bool` нужны, чтобы использовать её как правый операнд `||`
/// (при ложном cond вызов происходит, при истинном - short-circuit пропускает вызов).
[[noreturn]] inline bool _abort_(const char* file, int line, const std::string& expr, bool trace = true) {
    const char* fname = file;
    for (const char* p = file; *p != '\0'; ++p) {
        if (*p == '/') {
            fname = p + 1;
        }
    }
    errs() << fname << ":" << line << ": " << expr << "\n";
    if (trace) {
        errs() << utils::backtraceString(3) << std::flush;
    }
    // Завершение БЕЗ core-dump: std::abort() порождает SIGABRT и (при ulimit -c) core-файл.
    // _Exit не запускает деструкторы/atexit, но вся диагностика уже выведена (std::cerr
    // небуферизован), а код возврата ненулевой (завершение «по ошибке»).
    std::_Exit(EXIT_FAILURE);
}

} // namespace trust
