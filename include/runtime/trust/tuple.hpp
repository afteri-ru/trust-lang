// trust/tuple.hpp - рантайм-тип СТРУКТУРНОГО кортежа (`:Tuple`).
// Delivery: package file `include/trust/tuple.hpp` inside share/trust/stdlib.trust (via -Istdlib/include).
// Дизайн:
//   - `trust::Tuple<Ts...>` — РЕАЛЬНЫЙ рантайм-тип (не alias к std::tuple): собственный тип владеет
//     элементным хранилищем (std::tuple, как `trust::Variant` владеет std::variant) и предоставляет
//     ЕДИНЫЙ generic-слой доступа/создания (`get`/`make`/`makeTuple`). Кодоген структурных кортежей
//     эмитит именно `trust::Tuple`, поэтому C++-представление кортежа унифицировано на уровне рантайма.
//   - Создание значения — ТОЛЬКО фабрика `make`/`makeTuple` (единый путь, аналог trust::Variant::make).
//   - std-интероп (`std::tuple_size`/`std::tuple_element` + ADL `get`) сохранён, чтобы structured
//     bindings и стандартные алгоритмы работали с `trust::Tuple`.
#pragma once

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

#include "trust/compat.hpp"

namespace trust {

template <class... Ts>
struct Tuple {
    using Storage = std::tuple<Ts...>;

    Storage values;

    Tuple() = default;

    /// Единственный путь создания значения-кортежа (аналог trust::Variant::make).
    template <class... Args>
    static Tuple make(Args&&... args) {
        return Tuple(Storage(std::forward<Args>(args)...));
    }

    /// Конструктор из ПОЭЛЕМЕНТНЫХ аргументов (нужен фабрике альтернативы варианта:
    /// `trust::Variant<...>::make<I>(payloadArgs...)` конструирует tuple-payload на месте).
    /// Условие через SFINAE (не C++20 `requires`) — совместимо с низким целевым стандартом.
    template <class... Args,
              trust::enable_if_t<(sizeof...(Args) > 0 && sizeof...(Args) == sizeof...(Ts) && (std::is_constructible<Ts, Args>::value && ...)), int> = 0>
    Tuple(Args&&... args)
    : values(std::forward<Args>(args)...) {}

    static constexpr std::size_t size() noexcept { return sizeof...(Ts); }

    template <std::size_t I>
    decltype(auto) get() & noexcept {
        return std::get<I>(values);
    }
    template <std::size_t I>
    decltype(auto) get() const& noexcept {
        return std::get<I>(values);
    }
    template <std::size_t I>
    decltype(auto) get() && noexcept {
        return std::get<I>(std::move(values));
    }

    // Преобразующие конструкторы (tuple-like), как у std::tuple: принимают `Tuple<U...>` и
    // `std::tuple<U...>` с конвертируемыми элементами (напр. `Tuple<int8_t,...>` из makeTuple(int,...)).
    // Условие — через SFINAE (не C++20 `requires`) для совместимости с низким целевым стандартом.
    template <class... Us, trust::enable_if_t<(sizeof...(Us) == sizeof...(Ts) && (std::is_constructible<Ts, const Us&>::value && ...)), int> = 0>
    Tuple(const Tuple<Us...>& other)
    : values(other.values) {}
    template <class... Us, trust::enable_if_t<(sizeof...(Us) == sizeof...(Ts) && (std::is_constructible<Ts, Us>::value && ...)), int> = 0>
    Tuple(Tuple<Us...>&& other)
    : values(std::move(other.values)) {}
    template <class... Us, trust::enable_if_t<(sizeof...(Us) == sizeof...(Ts) && (std::is_constructible<Ts, const Us&>::value && ...)), int> = 0>
    Tuple(const std::tuple<Us...>& other)
    : values(other) {}
    template <class... Us, trust::enable_if_t<(sizeof...(Us) == sizeof...(Ts) && (std::is_constructible<Ts, Us>::value && ...)), int> = 0>
    Tuple(std::tuple<Us...>&& other)
    : values(std::move(other)) {}
};

/// ADL-доступ к элементу (const/не-const/rvalue) — единая форма для `trust::get<I>`.
template <std::size_t I, class... Ts>
decltype(auto) get(Tuple<Ts...>& t) noexcept {
    return t.template get<I>();
}
template <std::size_t I, class... Ts>
decltype(auto) get(const Tuple<Ts...>& t) noexcept {
    return t.template get<I>();
}
template <std::size_t I, class... Ts>
decltype(auto) get(Tuple<Ts...>&& t) noexcept {
    return std::move(t).template get<I>();
}

/// Фабрика кортежа (аналог std::make_tuple): типы элементов декаются.
template <class... Args>
auto makeTuple(Args&&... args) {
    return Tuple<std::decay_t<Args>...>::make(std::forward<Args>(args)...);
}

} // namespace trust

namespace std {

template <class... Ts>
struct tuple_size<trust::Tuple<Ts...>> : integral_constant<size_t, sizeof...(Ts)> {};

template <size_t I, class... Ts>
struct tuple_element<I, trust::Tuple<Ts...>> : tuple_element<I, tuple<Ts...>> {};

} // namespace std