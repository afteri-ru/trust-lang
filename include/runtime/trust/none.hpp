// trust/none.hpp - рантайм-тип UNIT (`:None`): значение без полезной нагрузки.
// Delivery: package file `include/trust/none.hpp` inside share/trust/stdlib.trust (via -Istdlib/include).
// Дизайн:
//   - `:None` — зарегистрированный встроенный unit-тип (Group::kVoid). У него ЕДИНСТВЕННОЕ значение,
//     не несущее данных (аналог Rust `()`/Swift `Void`/Python `None`).
//   - `trust::None` — представление unit'а для bare-альтернативы варианта (`enum X { Empty }` в
//     Rust/Swift): альтернатива БЕЗ payload. Это отдельный C++-тип (различает bare-альтернативы по
//     индексу std::variant), но не STL-деталь (`std::monostate` в генерируемый тип не утекает).
#pragma once

namespace trust {

struct None {
    friend constexpr bool operator==(None, None) noexcept { return true; }
    friend constexpr bool operator!=(None, None) noexcept { return false; }
};

} // namespace trust