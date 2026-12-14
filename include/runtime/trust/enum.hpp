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
//     значениями сравниваются `==`. Требование сравнимости типа значений (напр. StrChar имеет
//     `<`) - на типе Value; для несравнимых типов операторы `<` не скомпилируются.
//   - Производная структура наследует конструкторы (`using Enum::Enum`), поэтому
//     `c_Color{value, ordinal}` создаёт член из значения и позиции.
//   - Универсальное имя типа значений - вложенный алиас `Value` (аналог underlying_type);
//     тип значений может быть нечисловым (Bool/StrChar/Rational/...), для совместимых
//     неоднородных членов тип выводится по общим правилам, при несовместимости - Any
//     (с предупреждением анализатора WidenAny).

#pragma once

#include <cstddef>
#include <cstring>
#include <string>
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
        for (std::size_t i = 0; i < N; ++i) {
            if (std::strcmp(Self::kMembers[i].name, name) == 0) {
                return Self{Self::kMembers[i].value, i};
            }
        }
        throw std::runtime_error(std::string("trust::Enum: no member named '") + name + "'");
    }
#if __cplusplus >= 201703L
    static Self fromName(std::string_view name) { return fromName(std::string(name).c_str()); }
#endif

    // Поиск члена ПО ЗНАЧЕНИЮ (из таблицы Self::kMembers) → член (Self). Не найден → std::runtime_error
    // (перехватываемый {| ... |}; тихого default нет - множество значений замкнуто на члены).
    static Self fromValue(Value v) {
        for (std::size_t i = 0; i < N; ++i) {
            if (Self::kMembers[i].value == v) {
                return Self{Self::kMembers[i].value, i};
            }
        }
        throw std::runtime_error("trust::Enum: no member with the given value");
    }
};

} // namespace trust
