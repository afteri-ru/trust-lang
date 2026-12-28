// trust/enum.hpp - типобезопасное перечисление для рантайма Trust.
// Delivery: package file `include/trust/enum.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include).
// Дизайн:
//   - Enum - типобезопасное перечисление: ЕДИНЫЙ тип значений (Value) для всех членов.
//   - Шаблон `Enum<ValueT, N, Self>` предоставляет generic-логику: поле значения value, поле
//     порядкового номера (позиции) ordinal, constexpr-конструкторы, операторы сравнения
//     <,>,<=,>=,==,!=, count(), fromName()/fromValue() (поиск по таблице Self::kMembers).
//     Self - производная структура (CRTP), объявленная кодогенератором; её члены - `static const`
//     константы (`Color.RED`), определяемые out-of-class (`const c_Color c_Color::c_RED{...};`),
//     а таблица имя↔значение `static inline const Self::kMembers[N]` (C++17 inline-переменная:
//     допускает инициализацию в классе для не-литеральных типов значений) - для fromName/fromValue.
//   - СРАВНЕНИЕ ИДЁТ ПО ЗНАЧЕНИЮ ЧЛЕНА (value), а НЕ по позиции (ordinal): позиция и значение -
//     разные понятия, порядок по позиции и по значению могут разойтись при произвольных
//     значениях (RED=10, GREEN=2 → по значению RED > GREEN). Это как IntEnum: алиасы с равными
//     значениями сравниваются `==`. Требование сравнимости типа значений (напр. std::string имеет
//     `<`) - на типе Value; для несравнимых типов операторы `<` не скомпилируются.
//   - Производная структура наследует конструкторы (`using Enum::Enum`), поэтому
//     `c_Color{value, ordinal}` создаёт член из значения и позиции.
//   - Универсальное имя типа значений - вложенный алиас `Value` (аналог underlying_type);
//     тип значений может быть нечисловым (Bool/std::string/Rational/...), для совместимых
//     неоднородных членов тип выводится по общим правилам, при несовместимости - Any
//     (с предупреждением анализатора WidenAny).

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#if __cplusplus >= 201703L
#include <string_view>
#endif

#include <stdexcept> // std::runtime_error: промах поиска члена — перехватываемый исход {| ... |}

namespace trust {

// Элемент таблицы имя↔значение члена enum (для fromName/fromValue). value - значение члена,
// name - имя члена (C-строка). Таблица `Self::kMembers[N]` производной структуры хранится
// в порядке объявления (индекс = ordinal).
template <typename ValueT>
struct EnumMember {
    ValueT value;
    const char* name;
};

// Общие поисковые примитивы по таблице `EnumMember[N]` — ЕДИНСТВЕННЫЙ владелец логики поиска
// (используется и обёрткой `trust::Enum`, и helpers CPlain-перечислений; сгенерированный код
// передаёт только данные kMembers).
template <typename ValueT, std::size_t N>
std::size_t enumMemberIndexByName(const EnumMember<ValueT> (&members)[N], const char* name) noexcept {
    for (std::size_t i = 0; i < N; ++i) {
        if (std::strcmp(members[i].name, name) == 0) {
            return i;
        }
    }
    return N;
}

template <typename ValueT, std::size_t N>
std::size_t enumMemberIndexByValue(const EnumMember<ValueT> (&members)[N], ValueT v) noexcept {
    for (std::size_t i = 0; i < N; ++i) {
        if (members[i].value == v) {
            return i;
        }
    }
    return N;
}

template <typename ValueT, std::size_t N>
constexpr std::int64_t enumCount(const EnumMember<ValueT> (&)[N]) noexcept {
    return static_cast<std::int64_t>(N);
}

// CPlain-перечисление (обычный C++ enum): lookup/печать по таблице kMembers — логика ОДИН раз здесь.
template <typename E, typename ValueT, std::size_t N>
E enumFromName(const EnumMember<ValueT> (&members)[N], const std::string& name) {
    const std::size_t idx = enumMemberIndexByName(members, name.c_str());
    if (idx < N) {
        return static_cast<E>(members[idx].value);
    }
    throw std::runtime_error("trust::Enum: no member named '" + name + "'");
}

template <typename E, typename ValueT, std::size_t N>
E enumFromValue(const EnumMember<ValueT> (&members)[N], ValueT v) {
    const std::size_t idx = enumMemberIndexByValue(members, v);
    if (idx < N) {
        return static_cast<E>(members[idx].value);
    }
    throw std::runtime_error("trust::Enum: no member with the given value");
}

template <typename E, typename ValueT, std::size_t N>
std::string enumNameOf(const EnumMember<ValueT> (&members)[N], E v, const char* fallback) {
    const std::size_t idx = enumMemberIndexByValue(members, static_cast<ValueT>(v));
    return idx < N ? std::string(members[idx].name) : std::string(fallback);
}

// ValueT - тип значений членов (Color.Value); N - число членов; Self - производная структура
// (CRTP), предоставляющая `static inline const EnumMember<ValueT> kMembers[N]` и `static const`
// константы-члены.
template <typename ValueT, std::size_t N, typename Self>
struct Enum {
    using Value = ValueT; // универсальное имя типа значений (Color.Value)

    Value value{};         // значение члена (тип един для всех членов)
    std::size_t ordinal{}; // позиция члена (порядок объявления) - НЕ используется в сравнении

    constexpr Enum() = default;
    constexpr Enum(Value v, std::size_t o)
    : value(v)
    , ordinal(o) {}

    // Неявное приведение к типу значения (только для integral Value): позволяет членам
    // enum быть константными метками `case Color::RED:` (условие switch — лежащий тип
    // значения/сам enum). Для нелитеральных Value (строки/Rational) оператор отсутствует.
    template <typename V = Value, typename = typename std::enable_if<std::is_integral<V>::value>::type>
    constexpr operator V() const noexcept {
        return value;
    }

    // Сравнение ПО ЗНАЧЕНИЮ членов (value), а не по позиции (ordinal). Типобезопасность
    // (сравниваются только однотипные enum) проверяется анализатором. Операторы условно
    // доступны (C++20 requires): `==`/`!=` - если тип значений поддерживает `==`;
    // `<,>,<=,>=` - если поддерживает `<`. Для несравнимого типа значений соответствующие
    // операторы не участвуют в перегрузке → чистая ошибка «нет подходящего оператора».
#if __cplusplus >= 202002L
    // C++20: операторы условно доступны (requires) по сравнимости типа значений.
    constexpr bool operator==(const Enum& o) const
        requires requires { value == o.value; }
    {
        return value == o.value;
    }
    constexpr bool operator!=(const Enum& o) const
        requires requires { value == o.value; }
    {
        return value != o.value;
    }
    constexpr bool operator<(const Enum& o) const
        requires requires { value < o.value; }
    {
        return value < o.value;
    }
    constexpr bool operator>(const Enum& o) const
        requires requires { value < o.value; }
    {
        return value > o.value;
    }
    constexpr bool operator<=(const Enum& o) const
        requires requires { value < o.value; }
    {
        return value <= o.value;
    }
    constexpr bool operator>=(const Enum& o) const
        requires requires { value < o.value; }
    {
        return value >= o.value;
    }
#else
    // Низкий стандарт: без `requires` — безусловные операторы по значению (несравнимый тип
    // значений даст обычную C++-ошибку, что для fallback-режима приемлемо).
    constexpr bool operator==(const Enum& o) const { return value == o.value; }
    constexpr bool operator!=(const Enum& o) const { return value != o.value; }
    constexpr bool operator<(const Enum& o) const { return value < o.value; }
    constexpr bool operator>(const Enum& o) const { return value > o.value; }
    constexpr bool operator<=(const Enum& o) const { return value <= o.value; }
    constexpr bool operator>=(const Enum& o) const { return value >= o.value; }
#endif

    static constexpr std::size_t count() { return N; } // число членов

    // Печать значения (ось ДАННЫХ) — ADL-точка `printData` (единый механизм печати языковых типов,
    // trust/print_arg.hpp): имя активного члена из таблицы Self::kMembers. Строка НЕ зависит от
    // C++-имени типа → работает и для вложенного типа шаблон-владельца. Hidden friend находится ТОЛЬКО
    // по ADL (через базовый класс), поэтому структура производного типа НЕ меняется; инстанцируется
    // лениво — лишь при реальной печати.
    friend std::string printData(const Enum& e) { return std::string(Self::kMembers[e.ordinal].name); }

    // Поиск члена ПО ИМЕНИ (из таблицы Self::kMembers) → член (Self). Не найден → std::runtime_error
    // (перехватываемый {| ... |}). Не constexpr: Self::kMembers может содержать не-литеральные типы
    // (Rational), инициализируемые в рантайме; поэтому поиск выполняется во время выполнения.
    static Self fromName(const char* name) {
        const std::size_t idx = enumMemberIndexByName(Self::kMembers, name);
        if (idx < N) {
            return Self{Self::kMembers[idx].value, idx};
        }
        throw std::runtime_error(std::string("trust::Enum: no member named '") + name + "'");
    }
#if __cplusplus >= 201703L
    static Self fromName(std::string_view name) { return fromName(std::string(name).c_str()); }
#endif

    // Поиск члена ПО ЗНАЧЕНИЮ (из таблицы Self::kMembers) → член (Self). Не найден → std::runtime_error
    // (перехватываемый {| ... |}; тихого default нет - множество значений замкнуто на члены).
    static Self fromValue(Value v) {
        const std::size_t idx = enumMemberIndexByValue(Self::kMembers, v);
        if (idx < N) {
            return Self{Self::kMembers[idx].value, idx};
        }
        throw std::runtime_error("trust::Enum: no member with the given value");
    }
};

} // namespace trust
