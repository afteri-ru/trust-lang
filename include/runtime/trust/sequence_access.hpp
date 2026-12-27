// Проверяемый доступ по индексу с отрицательным отсчётом от конца (Python/Julia-стиль;
// согласовано с поведением `trust::Dict`). Границы проверяются по умолчанию (мейнстрим
// memory-safe языков: Rust/Go/Java/C#/Kotlin/Swift; C++ — исключение). Выход за диапазон —
// исключение; opt-out непроверяемого доступа — атрибут `@[inbounds@]` на операторе `[]` (semantic/typer).
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace trust {

// C++11 требует single-return constexpr; C++14+ допускает multi-statement (нужно для @[comptime@]).
#if __cplusplus >= 201402L
#define TRUST_SEQ_CONSTEXPR constexpr
#else
#define TRUST_SEQ_CONSTEXPR inline
#endif

/// Единая проверка индекса: отрицательный — от конца, выход за диапазон — `std::out_of_range`.
/// Возвращает неотрицательный индекс в `[0, size)`. Единственный владелец правила границ
/// (используется `seq_at` и view-типами `Span`).
[[nodiscard]] TRUST_SEQ_CONSTEXPR std::int64_t checkedIndex(std::int64_t index, std::int64_t size) {
    const std::int64_t adjusted = index < 0 ? index + size : index;
    if (adjusted < 0 || adjusted >= size) {
        throw std::out_of_range("trust: index out of range");
    }
    return adjusted;
}

/// Единый проверяемый доступ по индексу для `Seq[i]`: отрицательный индекс считается от конца,
/// диапазон проверяется, результат — ссылка/значение элемента (`Seq::operator[]` уже безопасен
/// после проверки). Работает для std::vector/std::array/std::basic_string (built-in Array/Str)
/// и для `trust::TSeqView` (view-срез).
template <class Seq>
[[nodiscard]] TRUST_SEQ_CONSTEXPR auto seq_at(Seq&& seq, std::int64_t index) -> decltype(seq[std::size_t()]) {
    const std::int64_t adjusted = checkedIndex(index, static_cast<std::int64_t>(seq.size()));
    return seq[static_cast<std::size_t>(adjusted)];
}

/// View-срез над непрерывной последовательностью (Rust `&v[a..b]`/Go `s[a:b]`): представление
/// (указатель на начало + длина), НЕ владеющее буфером. C++-представление `Array`/`Str`-среза.
template <class Elem>
class TSeqView {
  public:
    using value_type = Elem;

    TSeqView() = default;
    TSeqView(const Elem* data, std::size_t size) noexcept
    : m_data(data)
    , m_size(size) {}

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }
    [[nodiscard]] const Elem* data() const noexcept { return m_data; }

    /// Элемент по индексу (`[]`/`at`): безопасен после проверки в `seq_at`.
    [[nodiscard]] constexpr const Elem& operator[](std::size_t index) const noexcept { return m_data[index]; }

    [[nodiscard]] const Elem* begin() const noexcept { return m_data; }
    [[nodiscard]] const Elem* end() const noexcept { return m_data + m_size; }

  private:
    const Elem* m_data = nullptr;
    std::size_t m_size = 0;
};

/// Срез-представление `seq[start..stop)` (stop — исключающий): отрицательные границы считаются
/// от конца, диапазон зажимается в `[0, size]`. Результат НЕ владеет буфером `seq`.
template <class Seq>
[[nodiscard]] TSeqView<typename Seq::value_type> seq_slice(const Seq& seq, std::int64_t start, std::int64_t stop) {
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
    return TSeqView<typename Seq::value_type>(seq.data() + start, static_cast<std::size_t>(stop - start));
}

} // namespace trust

#undef TRUST_SEQ_CONSTEXPR
