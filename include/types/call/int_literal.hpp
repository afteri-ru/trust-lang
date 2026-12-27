#pragma once

// Единый источник диапазонов целых литералов и соответствия ширина↔тип.
// Вынесен в types из semantic/typer/type_inference.hpp, чтобы границы целых жили в одном месте
// рядом с реестром типов (TypeSystem хранит ширину data для встроенных типов, но НЕ
// границы диапазонов и НЕ «тип по ширине»). Используется:
//   - literalType (выбор минимального вмещающего знакового Int по значению литерала);
//   - intFitsTarget / checkAssignmentNarrowing (влезает ли литерал в целевой целый тип).

#include "types/type_read.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names/type_names.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace trust {

// По грамматике '_' допустимы только между цифрами (integer {digit}([_]?{digit}+)*),
// поэтому удаление всех '_' безопасно. Единая точка: применяется ко ВСЕМ числам
// (типизация литералов, сужение, индексные проверки, размерности массива, enum-значения).
inline std::string stripDigitSeparators(std::string_view text) {
    std::string s(text);
    s.erase(std::remove(s.begin(), s.end(), '_'), s.end());
    return s;
}

// Структура результата: знак + магнитуд. Магнитуд хранится в unsigned long long (точный,
// если !exceedsUInt64); при переполнении (> UINT64_MAX) exceedsUInt64=true и magnitude
// насыщается (→ BigInteger). Этого достаточно для вывода типа (нужно лишь «влезает ли в
// знаковый Int64», а не точное сверхразрядное значение) и не тянет GMP в types-слой.
struct ParsedIntLiteral {
    bool negative = false;
    unsigned long long magnitude = 0;
    bool exceedsUInt64 = false;
};

// ЕДИНСТВЕННЫЙ разбор целочисленного литерала: `_`-разделители срезаны, знак и префикс
// разобраны, магнитуд вычислен в соответствующей базе.
// Формы базы: `0x/0X` hex, `0b/0B` binary, `0o/0O` octal. Bare-0 НЕ octal: `010` — десятичное
// 10 (современная модель; восьмеричное задаётся явно `0o`). Суффиксов `u/l/ll/z` нет — тип
// литерала выводит анализатор. false — не целочисленный литерал (пустой/не-цифра/недопустимая
// для базы цифра/префикс без цифр).
inline bool parseIntegerLiteral(std::string_view text, ParsedIntLiteral& out) noexcept {
    std::string s = stripDigitSeparators(text);
    if (s.empty()) {
        return false;
    }
    std::size_t i = 0;
    out.negative = false;
    if (s[i] == '+' || s[i] == '-') {
        out.negative = s[i] == '-';
        ++i;
    }
    if (i >= s.size()) {
        return false;
    }
    unsigned base = 10;
    if (s[i] == '0' && i + 1 < s.size()) {
        const char prefix = s[i + 1];
        if (prefix == 'x' || prefix == 'X') {
            base = 16;
            i += 2;
        } else if (prefix == 'b' || prefix == 'B') {
            base = 2;
            i += 2;
        } else if (prefix == 'o' || prefix == 'O') {
            base = 8;
            i += 2;
        }
    }
    if (i >= s.size()) {
        return false; // префикс без цифр
    }
    out.exceedsUInt64 = false;
    out.magnitude = 0;
    for (; i < s.size(); ++i) {
        const char c = s[i];
        unsigned d;
        if (c >= '0' && c <= '9') {
            d = static_cast<unsigned>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = static_cast<unsigned>(c - 'a') + 10U;
        } else if (c >= 'A' && c <= 'F') {
            d = static_cast<unsigned>(c - 'A') + 10U;
        } else {
            return false;
        }
        if (d >= base) {
            return false;
        }
        if (out.magnitude > (std::numeric_limits<unsigned long long>::max() - d) / base) {
            out.magnitude = std::numeric_limits<unsigned long long>::max();
            out.exceedsUInt64 = true;
            return true; // магнитуд > UINT64_MAX
        }
        out.magnitude = out.magnitude * base + d;
    }
    return true;
}

// ЕДИНЫЙ канонический текст целочисленного литерала — ключ value-аргумента шаблона: снимает
// `_`-разделители, префиксы базы и ведущие нули, приводя `0x4`/`0b100`/`4` к одному "4"
// (иначе `Arr<Int32,4>` и `Arr<Int32,0x4>` дали бы РАЗНЫЕ TypeId — нарушение детерминизма, [fact.identity]).
// Вырожденный сверх-uint64 случай (магнитуд невыразим точно) сохраняет stripped-текст.
inline std::string canonicalIntegerLiteral(std::string_view text) {
    ParsedIntLiteral parsed;
    if (!parseIntegerLiteral(text, parsed) || parsed.exceedsUInt64) {
        return stripDigitSeparators(text);
    }
    const std::string magnitude = std::to_string(parsed.magnitude);
    return parsed.negative ? "-" + magnitude : magnitude;
}

// Единый хелпер: неотрицательное значение литерала в unsigned long long (размерности,
// индексы, enum-значения). Отрицательное/переполнение → false. Делегирует единственному
// разбору (второго парсера чисел нет, [fact.owner]).
inline bool parseDecimalUInt(std::string_view text, unsigned long long& out) noexcept {
    ParsedIntLiteral v;
    if (!parseIntegerLiteral(text, v) || v.negative || v.exceedsUInt64) {
        return false;
    }
    out = v.magnitude;
    return true;
}

// Положительный |v| <= 2^(w-1)-1 (INTxx_MAX), отрицательный |v| <= 2^(w-1) (=|INTxx_MIN|).
// Границы из std::numeric_limits. Единый предикат для intTypeForSignedMagnitude / intFitsTarget.
inline bool fitsSignedIntMagnitude(const ParsedIntLiteral& v, uint8_t width) noexcept {
    if (v.exceedsUInt64) {
        return false; // магнитуд > UINT64_MAX - не влезает ни в один знаковый Int
    }
    const unsigned long long int64Max = static_cast<unsigned long long>(std::numeric_limits<int64_t>::max());
    const unsigned long long int64MinMag = static_cast<unsigned long long>(std::numeric_limits<int64_t>::min());
    const unsigned long long bound = v.negative ? (int64MinMag >> (64 - width)) : (int64Max >> (64 - width));
    return v.magnitude <= bound;
}

inline TypeId intTypeForWidth(const TypeReadModel& reg, uint8_t width) {
    switch (width) {
    case 8:
        return reg.getType(type::Int8);
    case 16:
        return reg.getType(type::Int16);
    case 32:
        return reg.getType(type::Int32);
    default:
        return reg.getType(type::Int64);
    }
}

// Общий core для intLiteralType (текст) и intTypeForLiteral (значение). Не помещающийся в
// знаковый Int64 (магнитуд > INT64_MAX либо |INT64_MIN| для отрицательного) → BigInteger.
inline TypeId intTypeForSignedMagnitude(const TypeReadModel& reg, const ParsedIntLiteral& v) {
    constexpr uint8_t kSignedWidths[] = {8, 16, 32, 64};
    for (const uint8_t w : kSignedWidths) {
        if (fitsSignedIntMagnitude(v, w)) {
            return intTypeForWidth(reg, w);
        }
    }
    return reg.getType(type::BigInteger);
}

inline TypeId intTypeForLiteral(const TypeReadModel& reg, unsigned long long value) {
    return intTypeForSignedMagnitude(reg, ParsedIntLiteral{false, value, false});
}

// По тексту литерала (с '_' и возможным '-') возвращает конкретный тип из реестра.
// Влезающий → минимальный знаковый Int (знак-учёт), сверхразрядный
// (магнитуд > 2^63) → BigInteger. Отрицательные литералы типизируются
// (`-5` → Int8, `-9223372036854775808` → Int64, `-9223372036854775809` → BigInteger).
// Цифры 0 и 1 НЕ выводятся как Bool: автовыведение всегда даёт целый тип (0/1 → Int8);
// Bool из числа возможен ТОЛЬКО при явной аннотации литерала `0 :Bool` / `1 :Bool`
// (см. annotatedLiteralType/typeExpr).
inline TypeId intLiteralType(const TypeReadModel& reg, std::string_view text) {
    ParsedIntLiteral v;
    if (!parseIntegerLiteral(text, v)) {
        return INVALID_TYPE_ID;
    }
    return intTypeForSignedMagnitude(reg, v);
}

} // namespace trust
