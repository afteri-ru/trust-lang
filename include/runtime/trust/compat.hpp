// trust/compat.hpp - C++11-совместимые метапрограммные алиасы рантайма.
// Delivery: package file `include/trust/compat.hpp` inside share/trust/stdlib.trust (via -Istdlib/include).
//
// Рантайм-заголовки обязаны компилироваться под ЦЕЛЕВОЙ стандарт от c++11 ([target.executability]): любой заявленный
// уровень стандарта должен собираться. Метапрограммные алиасы `std::*_t` (enable_if_t/conditional_t/
// decay_t/...) появились в C++14, поэтому здесь определяются СВОИ через `typename ...::type` — форма
// валидна во ВСЕХ стандартах без `#if`. Это НЕ второй владелец факта: чистый кодек имени типа.
//
// Стиль: пользоваться `trust::*_t` вместо `std::*_t` в рантайм/библиотечных заголовках.
// Для трейтов-значений (`std::X<T>::value`) алиас невозможен (переменные шаблоны — C++14);
// на низком стандарте писать `std::X<T>::value`, на высоком допустимо `std::is_same_v` — выбор
// на месте использования (двойной путь `#if __cplusplus` там, где старшая форма существенно лучше).
#pragma once

#include <type_traits>

namespace trust {

template <bool B, class T = void>
using enable_if_t = typename std::enable_if<B, T>::type;

template <bool B, class T, class F>
using conditional_t = typename std::conditional<B, T, F>::type;

template <class T>
using decay_t = typename std::decay<T>::type;

template <class T>
using remove_cv_t = typename std::remove_cv<T>::type;

template <class T>
using remove_const_t = typename std::remove_const<T>::type;

template <class T>
using remove_reference_t = typename std::remove_reference<T>::type;

template <class T>
using remove_pointer_t = typename std::remove_pointer<T>::type;

template <class T>
using add_pointer_t = typename std::add_pointer<T>::type;

namespace detail {
template <class...>
struct make_void {
    using type = void;
};
} // namespace detail

template <class... Ts>
using void_t = typename detail::make_void<Ts...>::type;

} // namespace trust
