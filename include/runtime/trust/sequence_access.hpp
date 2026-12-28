// Проверяемый доступ по индексу с отрицательным отсчётом от конца (Python/Julia-стиль;
// согласовано с поведением `trust::Dict`). Границы проверяются по умолчанию (мейнстрим
// memory-safe языков: Rust/Go/Java/C#/Kotlin/Swift; C++ — исключение). Выход за диапазон —
// исключение; opt-out непроверяемого доступа — атрибут `@[inbounds@]` на операторе `[]` (semantic/typer).
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#if __cplusplus >= 202002L
#include <span>
#else
#include "stdlib/builtin/span.hpp"
#endif

namespace trust {

#if __cplusplus >= 202002L
template <class E>
using SliceView = std::span<E>;
#else
template <class E>
using SliceView = Span<E>;
#endif

// C++11 требует single-return constexpr; C++14+ допускает multi-statement (нужно для @[comptime@]).
#if __cplusplus >= 201402L
#define TRUST_SEQ_CONSTEXPR constexpr
#else
#define TRUST_SEQ_CONSTEXPR inline
#endif

/// Единая проверка индекса: отрицательный — от конца, выход за диапазон — `std::out_of_range`.
/// Возвращает неотрицательный индекс в `[0, size)`. Единственный владелец правила границ
/// (используется `seq_at` и `std::span`-доступом).
[[nodiscard]] TRUST_SEQ_CONSTEXPR std::int64_t checkedIndex(std::int64_t index, std::int64_t size) {
    const std::int64_t adjusted = index < 0 ? index + size : index;
    if (adjusted < 0 || adjusted >= size) {
        throw std::out_of_range("trust: index out of range");
    }
    return adjusted;
}

/// Единый проверяемый доступ по индексу для `Seq[i]`: отрицательный индекс считается от конца,
/// диапазон проверяется, результат — ссылка/значение элемента (`Seq::operator[]` уже безопасен
/// после проверки). Работает для std::vector/std::array/std::basic_string (builtin Array/строка)
/// и для `std::span` (view-срез).
template <class Seq>
[[nodiscard]] TRUST_SEQ_CONSTEXPR auto seq_at(Seq&& seq, std::int64_t index) -> decltype(seq[std::size_t()]) {
    const std::int64_t adjusted = checkedIndex(index, static_cast<std::int64_t>(seq.size()));
    return seq[static_cast<std::size_t>(adjusted)];
}

/// Срез-представление `seq[start..stop)` (stop — исключающий): отрицательные границы считаются
/// от конца, диапазон зажимается в `[0, size]`. Результат — невладеющий view
/// (`std::span<const Elem>` на C++20+, C++11-реализация `trust::Span<const Elem>` иначе),
/// НЕ владеет буфером `seq`.
template <class Seq>
[[nodiscard]] SliceView<const typename Seq::value_type> seq_slice(const Seq& seq, std::int64_t start, std::int64_t stop) {
    const auto n = static_cast<std::int64_t>(seq.size());
    if (start < 0) {
        start += n;
    }
    if (stop < 0) {
        stop += n;
    }
    if (start < 0) {
        start = 0;
    }
    if (stop > n) {
        stop = n;
    }
    if (stop < start) {
        stop = start;
    }
    return SliceView<const typename Seq::value_type>(seq.data() + start, static_cast<std::size_t>(stop - start));
}

} // namespace trust

#undef TRUST_SEQ_CONSTEXPR
