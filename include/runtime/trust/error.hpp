// trust/error.hpp - базовый ТИПИЗИРОВАННЫЙ класс ошибки TrustLang (C++-представление).
// Delivery: package file `include/trust/error.hpp` inside share/trust/stdlib.trust
// (available via -Istdlib/include). `@stdlib/error.hpp` включает этот заголовок.
//
// `trust::Error` НАСЛЕДУЕТ `std::runtime_error`, поэтому ловится и trust-блоком `{| ... |}` /
// `catch(e:std::runtime_error)`, и `catch(e:Error)`, и C++ `catch(std::runtime_error&)`. Оператор
// `%| x |%` (DSL `throw`) бросает значение КАК ЕСТЬ — тип сохраняется. Пользовательские ошибки
// наследуют `Error` (Sass-ошибки и т.п.).
//
// C++ FLOOR: C++11.

#pragma once

#include <stdexcept>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#if __cplusplus >= 202002L
#include <format>
#endif

namespace trust {

/// Базовый класс типизированных ошибок: сообщение (`message()` = `what()`) и числовой код (`code()`).
class Error : public std::runtime_error {
  public:
    Error()
    : std::runtime_error("error") {}

    explicit Error(std::string message, std::int32_t code = 0)
    : std::runtime_error(std::move(message))
    , m_code(code) {}

    /// Текст ошибки (то же, что `std::exception::what`).
    [[nodiscard]] std::string message() const { return std::string(what()); }
    /// Числовой код ошибки.
    [[nodiscard]] std::int32_t code() const noexcept { return m_code; }

  private:
    std::int32_t m_code = 0;
};

} // namespace trust

#if __cplusplus >= 202002L
namespace std {

/// `@print("{}", e)` для пойманного `Error` печатает `what()`.
template <>
struct formatter<trust::Error, char> : formatter<std::string_view, char> {
    template <class FormatContext>
    auto format(const trust::Error& value, FormatContext& ctx) const {
        return formatter<std::string_view, char>::format(std::string_view(value.what()), ctx);
    }
};

} // namespace std
#endif
