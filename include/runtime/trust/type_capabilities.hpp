#pragma once
// C++-поддержка интерфейсных ограничений (`<K <~ :IComparable>`/`:IEquatable>`): detection-трейты
// на C++11 (без concepts), чтобы не поднимать минимальный стандарт std-контейнеров. Кодоген эмитит
// `static_assert(trust::is_less_comparable<K>::value, ...)` на КАЖДОЕ инстанцирование native-шаблона
// с интерфейсной границей — вторая (делегированная) проверка контракта, а не источник истины ([fact.delegated]).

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

// Тип Hash-функтора вызываем с ключом K (фактический параметр контейнера, а не `std::hash<K>`).
template <class H, class K, class = void>
struct is_hash_invocable : std::false_type {};

template <class H, class K>
struct is_hash_invocable<H, K, decltype(void(std::declval<const H&>()(std::declval<const K&>())))> : std::true_type {};

// Функтор-компаратор/равенство вызываем с двумя ключами K (фактический параметр Compare/KeyEq).
template <class H, class K, class = void>
struct is_less_invocable : std::false_type {};

template <class H, class K>
struct is_less_invocable<H, K, decltype(void(std::declval<const H&>()(std::declval<const K&>(), std::declval<const K&>())))> : std::true_type {};

template <class H, class K, class = void>
struct is_eq_invocable : std::false_type {};

template <class H, class K>
struct is_eq_invocable<H, K, decltype(void(static_cast<bool>(std::declval<const H&>()(std::declval<const K&>(), std::declval<const K&>()))))> : std::true_type {
};

} // namespace trust
