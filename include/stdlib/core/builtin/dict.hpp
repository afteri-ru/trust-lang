// stdlib/builtin/dict.hpp - universal heterogeneous dictionary for the Trust runtime.
// Delivery: package file `include/stdlib/builtin/dict.hpp` inside share/trust/stdlib.trust
// (available via -Istdlib/include).
// Design notes:
//   - Dict is a *universal* heterogeneous 1-D container (like a tuple + struct
//     at once): each element is a (name, value) pair, where value is Any
//     (type-state + value). The element value carrier (`trust::Any`) uses, under C++17, a
//     std::variant fast-path for known categories (numbers/bool/strings/Rational) plus a std::any
//     fallback, and under C++11 a type-erased holder (detail::AnyCell) for the same categories
//     (без Rational/BigInteger — они C++17), so an element can hold a value of any type, including
//     a nested Dict.
//   - Elements are accessed by integer index (0-based; negative = from the end)
//     or by name when present (empty name = unnamed positional element).
//   - It is deliberately not the fastest container - the goal is maximum
//     universality and easy conversion to/from any concrete data type.
//   - Errors are reported with standard exceptions (std::out_of_range /
//     std::bad_any_cast) so the header stays self-contained and usable without
//     linking the trust-runtime library.

#pragma once

#include <stdexcept>

#include <complex>
#include <cstdint>
#if __cplusplus >= 202002L
#include <format>
#endif
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>
#if __cplusplus >= 201703L
#include <any>
#include <string_view>
#endif

// Носитель универсального значения (`trust::Any`) — ЕДИНЫЙ владелец ([fact.owner]) в рантайме;
// доставляется пакетом как include/trust/any.hpp. Приносит Rational/BigInteger (быстрая ветка
// variant) и единое определение контракта представления TypeId/QualType.
#include "trust/any.hpp"

namespace trust {

class Dict {
  public:
    using value_type = Any;
    using element_type = std::pair<std::string, value_type>;
    using container_type = std::vector<element_type>;
    /// Тип имени элемента в публичном API: под c++17 — `std::string_view` (без копии), под c++11 —
    /// `const std::string&` (string_view появился в C++17). Наблюдаемый контракт идентичен.
#if __cplusplus >= 201703L
    using NameRef = std::string_view;
#else
    using NameRef = const std::string&;
#endif

    Dict() = default;

    /// Создание из brace-списка пар {name, Any} (кодогенерация литерала словаря).
    /// Имя пустой строки = безымянный (позиционный) элемент.
    Dict(std::initializer_list<element_type> items)
    : m_items(items) {}

    /// Доступ по целочисленному индексу (0-базовый; отрицательный - с конца).
    value_type& at(int64_t index);
    const value_type& at(int64_t index) const;

    /// Доступ по имени элемента.
    value_type& at(NameRef name);
    const value_type& at(NameRef name) const;

    value_type& operator[](int64_t index) { return at(index); }
    const value_type& operator[](int64_t index) const { return at(index); }
    value_type& operator[](NameRef name) { return at(name); }
    const value_type& operator[](NameRef name) const { return at(name); }

    [[nodiscard]] size_t size() const noexcept { return m_items.size(); }
    [[nodiscard]] bool empty() const noexcept { return m_items.empty(); }

    /// Истинность словаря: непустой словарь «истинен» (контекст `while(dict)`/if). Explicit,
    /// чтобы избежать случайных неявных конверсий в арифметике.
    [[nodiscard]] explicit operator bool() const noexcept { return !m_items.empty(); }

    /// Добавление элемента (имя может быть пустым - позиционный элемент).
    void push_back(std::string name, value_type value) { m_items.emplace_back(std::move(name), std::move(value)); }

    /// Слияние: добор всех элементов другого словаря (копия пар «имя, значение»).
    /// Аналог `extend`/`update`/spread: `d []= ... d2` → `d.extend(d2)`. Безопасно для
    /// self-append (`d []= ... d`): при `this == &other` сначала копируем источник.
    void extend(const Dict& other) {
        if (this == &other) {
            auto copy = other.m_items;
            m_items.insert(m_items.end(), copy.begin(), copy.end());
        } else {
            m_items.insert(m_items.end(), other.m_items.begin(), other.m_items.end());
        }
    }

    void clear() noexcept { m_items.clear(); }

    /// Извлечение и удаление первого элемента (`item, dict := ... dict`). Возвращает значение
    /// первого элемента КАК НОСИТЕЛЬ `Any` — с сохранением тега типа (имя отбрасывается) — и
    /// удаляет его из словаря. Пустой словарь → std::runtime_error.
    Any pop_front() {
        if (m_items.empty()) {
            throw std::runtime_error("trust::Dict::pop_front: dict is empty");
        }
        Any first = std::move(m_items.front().second);
        m_items.erase(m_items.begin());
        return first;
    }

    /// Индекс элемента по имени (или -1, если имени нет).
    [[nodiscard]] int64_t index(NameRef name) const noexcept;
    [[nodiscard]] bool contains(NameRef name) const noexcept;

    /// Универсальные конвертеры: извлечение значения нужного типа.
    /// Несовместимый тип → std::bad_any_cast.
    template <typename T>
    [[nodiscard]] T getAs(int64_t index) const {
        return at(index).getAs<T>();
    }
    template <typename T>
    [[nodiscard]] T getAs(NameRef name) const {
        return at(name).getAs<T>();
    }

    /// Универсальное приведение словаря к простому типу: берётся первый элемент.
    /// (По аналогии с trust::Rational::GetAsInteger/GetAsNumber/GetAsString.)
    [[nodiscard]] int64_t GetAsInteger() const;
    [[nodiscard]] int64_t GetAsBoolean() const;
    [[nodiscard]] double GetAsNumber() const;
    [[nodiscard]] std::string GetAsString() const;

    bool operator==(const Dict& other) const;
    bool operator!=(const Dict& other) const { return !(*this == other); }

    // Итерация (для for-перебора и std::formatter).
    container_type::iterator begin() noexcept { return m_items.begin(); }
    container_type::iterator end() noexcept { return m_items.end(); }
    container_type::const_iterator begin() const noexcept { return m_items.begin(); }
    container_type::const_iterator end() const noexcept { return m_items.end(); }

  private:
    /// Нормализация индекса: отрицательный → с конца, выход за границы → std::out_of_range.
    static size_t normalize_index(int64_t index, size_t size) {
        int64_t n = static_cast<int64_t>(size);
        if (index < 0) {
            index += n;
        }
        if (index < 0 || index >= n) {
            throw std::runtime_error("trust::Dict: index out of range");
        }
        return static_cast<size_t>(index);
    }

    container_type m_items;
};

inline Any& Dict::at(int64_t index) {
    return m_items[normalize_index(index, m_items.size())].second;
}

inline const Any& Dict::at(int64_t index) const {
    return m_items[normalize_index(index, m_items.size())].second;
}

inline Any& Dict::at(NameRef name) {
    for (auto& e : m_items) {
        if (e.first == name) {
            return e.second;
        }
    }
    throw std::runtime_error("trust::Dict: key not found: '" + std::string(name) + "'");
}

inline const Any& Dict::at(NameRef name) const {
    for (const auto& e : m_items) {
        if (e.first == name) {
            return e.second;
        }
    }
    throw std::runtime_error("trust::Dict: key not found: '" + std::string(name) + "'");
}

inline int64_t Dict::index(NameRef name) const noexcept {
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].first == name) {
            return static_cast<int64_t>(i);
        }
    }
    return -1;
}

inline bool Dict::contains(NameRef name) const noexcept {
    return index(name) >= 0;
}

namespace detail {
#if __cplusplus >= 201703L
/// Сравнение двух std::any по значению (std::any не имеет operator==).
/// Для типов, не перечисленных ниже, значения считаются равными только при
/// совпадении type() и отсутствии значения. Универсальность - важнее полноты.
[[nodiscard]] inline bool anyEqual(const std::any& a, const std::any& b) {
    if (a.type() != b.type()) {
        return false;
    }
    if (a.has_value() != b.has_value()) {
        return false;
    }
    if (!a.has_value()) {
        return true;
    }
    const std::type_info& t = a.type();
    if (t == typeid(int)) {
        return std::any_cast<int>(a) == std::any_cast<int>(b);
    }
    if (t == typeid(int64_t)) {
        return std::any_cast<int64_t>(a) == std::any_cast<int64_t>(b);
    }
    if (t == typeid(uint64_t)) {
        return std::any_cast<uint64_t>(a) == std::any_cast<uint64_t>(b);
    }
    if (t == typeid(double)) {
        return std::any_cast<double>(a) == std::any_cast<double>(b);
    }
    if (t == typeid(bool)) {
        return std::any_cast<bool>(a) == std::any_cast<bool>(b);
    }
    if (t == typeid(std::string)) {
        return std::any_cast<std::string>(a) == std::any_cast<std::string>(b);
    }
    if (t == typeid(const char*)) {
        return std::string(std::any_cast<const char*>(a)) == std::string(std::any_cast<const char*>(b));
    }
    if (t == typeid(Dict)) {
        return std::any_cast<Dict>(a) == std::any_cast<Dict>(b);
    }
    return false; // неизвестный тип - консервативно: не равны
}
#endif // __cplusplus >= 201703L

/// Сравнение двух Any по значению: сравнение хранимой ветки напрямую
/// (числа/bool/строки - без typeid) либо «прочей» ветки. kind сравнивается отдельно
/// в Dict::operator==; здесь - только значения.
[[nodiscard]] inline bool typedEqual(const Any& a, const Any& b) {
    if (const bool* x = a.getIf<bool>()) {
        const bool* y = b.getIf<bool>();
        return y && *x == *y;
    }
    if (const int64_t* x = a.getIf<int64_t>()) {
        const int64_t* y = b.getIf<int64_t>();
        return y && *x == *y;
    }
    if (const uint64_t* x = a.getIf<uint64_t>()) {
        const uint64_t* y = b.getIf<uint64_t>();
        return y && *x == *y;
    }
    if (const double* x = a.getIf<double>()) {
        const double* y = b.getIf<double>();
        return y && *x == *y;
    }
    if (const std::string* x = a.getIf<std::string>()) {
        const std::string* y = b.getIf<std::string>();
        return y && *x == *y;
    }
    if (const std::wstring* x = a.getIf<std::wstring>()) {
        const std::wstring* y = b.getIf<std::wstring>();
        return y && *x == *y;
    }
#if __cplusplus >= 201703L
    if (const Rational* x = a.getIf<Rational>()) {
        const Rational* y = b.getIf<Rational>();
        return y && x->op_equal(*y);
    }
    if (const BigInteger* x = a.getIf<BigInteger>()) {
        const BigInteger* y = b.getIf<BigInteger>();
        return y && x->op_equal(*y);
    }
#endif
    if (const std::complex<double>* x = a.getIf<std::complex<double>>()) {
        const std::complex<double>* y = b.getIf<std::complex<double>>();
        return y && *x == *y;
    }
#if __cplusplus >= 201703L
    const std::any* x = std::get_if<std::any>(&a.storage);
    const std::any* y = std::get_if<std::any>(&b.storage);
    if (x && y) {
        return anyEqual(*x, *y);
    }
#else
    // c++11: «прочие» значения (в т.ч. вложенный Dict) хранятся ячейкой своего типа — сравниваем Dict.
    if (const Dict* x = a.getIf<Dict>()) {
        const Dict* y = b.getIf<Dict>();
        return y && *x == *y;
    }
#endif
    return false;
}

/// Форматирование значения Any в строку по его TypeKind (группе): bool → "true"/"false",
/// целые/беззнаковые → число, числа с плавающей точкой → число, строки → строка, вложенный
/// словарь → "(имя=значение, ...)". Взаимно-рекурсивно с dictToString.
[[nodiscard]] inline std::string typedValueToString(const Any& tv);

/// Форматирование Dict в строку в стиле литерала словаря: "(имя=значение, ...)". Форма
/// совпадает с литералом: каждый элемент завершается запятой, включая последний ("(a=1, b=2,)").
[[nodiscard]] inline std::string dictToString(const Dict& d) {
    std::string out = "(";
    bool first = true;
    for (const auto& kv : d) {
        if (!first) {
            out += ", ";
        }
        first = false;
        if (!kv.first.empty()) {
            out += kv.first;
            out += "=";
        }
        out += typedValueToString(kv.second);
    }
    if (!first) {
        out += ","; // завершающая запятая (литеральная форма словаря)
    }
    out += ")";
    return out;
}

[[nodiscard]] inline std::string typedValueToString(const Any& tv) {
    if (tv.isBool()) {
        return typedToInt64(tv) ? "true" : "false";
    }
    if (tv.isInteger() || tv.isUnsigned()) {
        return std::to_string(typedToInt64(tv));
    }
    if (tv.isFloat()) {
        return std::to_string(typedToDouble(tv));
    }
    if (tv.isString()) {
        return typedToStr(tv);
    }
    if (tv.isComplex()
#if __cplusplus >= 201703L
        || tv.isRational() || tv.isBigInteger()
#endif
    ) {
        return typedToStr(tv); // Rational → "num\den"; BigInteger → десятичное; Complex → "re±im i"
    }
#if __cplusplus >= 201703L
    // Вложенный Dict и открытые типы - в std::any-ветке.
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        if (a->has_value()) {
            if (a->type() == typeid(Dict)) {
                return dictToString(std::any_cast<const Dict&>(*a));
            }
            return anyToString(*a);
        }
    }
#else
    // c++11: вложенный Dict хранится ячейкой своего типа.
    if (const Dict* d = tv.getIf<Dict>()) {
        return dictToString(*d);
    }
#endif
    throw std::runtime_error("trust::Dict: element has no printable representation");
}
} // namespace detail

inline int64_t Dict::GetAsInteger() const {
    if (m_items.empty()) {
        throw std::runtime_error("trust::Dict: GetAsInteger on empty dict");
    }
    return detail::typedToInt64(m_items.front().second);
}

inline int64_t Dict::GetAsBoolean() const {
    if (m_items.empty()) {
        throw std::runtime_error("trust::Dict: GetAsBoolean on empty dict");
    }
    return detail::typedToInt64(m_items.front().second) != 0 ? 1 : 0;
}

inline double Dict::GetAsNumber() const {
    if (m_items.empty()) {
        throw std::runtime_error("trust::Dict: GetAsNumber on empty dict");
    }
    return detail::typedToDouble(m_items.front().second);
}

inline std::string Dict::GetAsString() const {
    if (m_items.empty()) {
        throw std::runtime_error("trust::Dict: GetAsString on empty dict");
    }
    return detail::typedToStr(m_items.front().second);
}

inline bool Dict::operator==(const Dict& other) const {
    if (m_items.size() != other.m_items.size()) {
        return false;
    }
    for (size_t i = 0; i < m_items.size(); ++i) {
        if (m_items[i].first != other.m_items[i].first) {
            return false;
        }
        if (m_items[i].second.type.getTypeId() != other.m_items[i].second.type.getTypeId()) {
            return false;
        }
        if (!detail::typedEqual(m_items[i].second, other.m_items[i].second)) {
            return false;
        }
    }
    return true;
}

} // namespace trust

// Специализация std::formatter для trust::Any: позволяет выводить элемент словаря
// напрямую через print/std::format без явного каста. Значение форматируется по TypeKind
// (группе) через trust::detail::typedValueToString. Декларируется за пределами namespace
// trust (специализация std-шаблона должна находиться в namespace std). `std::format` — C++20.
#if __cplusplus >= 202002L
namespace std {
template <>
struct formatter<::trust::Any> : formatter<string> {
    auto format(const ::trust::Any& tv, format_context& ctx) const { return formatter<string>::format(::trust::detail::typedValueToString(tv), ctx); }
};

// Специализация std::formatter для trust::Dict: печать целого словаря через print/std::format
// в виде литерала `(имя=значение, ...)` (как dictToString). Позволяет выводить словарь целиком
// с именами элементов - в отличие от одиночного доступа `d.name` (только значение).
template <>
struct formatter<::trust::Dict> : formatter<string> {
    auto format(const ::trust::Dict& d, format_context& ctx) const { return formatter<string>::format(::trust::detail::dictToString(d), ctx); }
};
} // namespace std
#endif // __cplusplus >= 202002L
