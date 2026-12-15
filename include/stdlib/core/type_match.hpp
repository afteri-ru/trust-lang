// stdlib/type_match.hpp - runtime-хелпер типовой проверки значения для оператора `~`.
// Delivery: package file `include/stdlib/type_match.hpp` inside share/trust/stdlib.trust.
//
// C++ FLOOR: C++11.

#pragma once

#include <type_traits>
#include <typeinfo>

namespace trust {

/// Типовая проверка значения для оператора `~`. Полиморфные значения - dynamic_cast (совпадает
/// тип T И подтипы); не-полиморфные - точное сравнение typeid. C++11: два SFINAE-перегруза
/// вместо `if constexpr` + `is_polymorphic_v`.
template <class T, class V, typename std::enable_if<std::is_polymorphic<V>::value, int>::type = 0>
inline bool typeMatches(const V& v) noexcept {
    return dynamic_cast<const T*>(&v) != nullptr;
}
template <class T, class V, typename std::enable_if<!std::is_polymorphic<V>::value, int>::type = 0>
inline bool typeMatches(const V& v) noexcept {
    return typeid(v) == typeid(T);
}

/// Типовая проверка ПО УКАЗАТЕЛЮ (операнд `ptr<Base>`): null-safe подтип через dynamic_cast.
template <class T, class V>
inline bool pointerTypeMatches(V* p) noexcept {
    return p != nullptr && dynamic_cast<const T*>(p) != nullptr;
}

} // namespace trust
