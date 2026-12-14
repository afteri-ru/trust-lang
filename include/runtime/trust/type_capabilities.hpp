#pragma once
// C++-поддержка интерфейсных ограничений (`<K <~ :IComparable>`/`:IEquatable>`): detection-трейты
// на C++11 (без concepts), чтобы не поднимать минимальный стандарт std-контейнеров. Кодоген эмитит
// `static_assert(trust::is_less_comparable<K>::value, ...)` на КАЖДОЕ инстанцирование native-шаблона
// с интерфейсной границей — вторая (делегированная) проверка контракта, а не источник истины (R4).

#include <functional>
#include <type_traits>
#include <utility>

namespace trust {

// Тип поддерживает `a < b` (упорядоченность): intrinsic у встроенных, объявленный operator< у прочих.
template <class T, class = void>
struct is_less_comparable : std::false_type {};

template <class T>
struct is_less_comparable<T, decltype(void(std::declval<const T&>() < std::declval<const T&>()))> : std::true_type {};

// Тип поддерживает `a == b` (равенство).
template <class T, class = void>
struct is_equality_comparable : std::false_type {};

template <class T>
struct is_equality_comparable<T, decltype(void(std::declval<const T&>() == std::declval<const T&>()))> : std::true_type {};

// Тип хешируем: `std::hash<T>{}(x)` выразимо.
template <class T, class = void>
struct is_hashable : std::false_type {};

template <class T>
struct is_hashable<T, decltype(void(std::declval<std::hash<T>>()(std::declval<const T&>())))> : std::true_type {};

} // namespace trust
