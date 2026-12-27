#pragma once
// ЕДИНСТВЕННОЕ правило «строковый литерал с ровно одним элементом → элемент-символ своей семьи».
// Строковый литерал по умолчанию остаётся строкой; коэрция в `Char` выполняется в КОНКРЕТНОМ месте
// использования (присваивание/`:T(...)`/аргумент/оператор/возврат), где целевой тип известен.
// Не дублирует существующие владельцы фактов: вид литерала→базовый тип строки (`literalType`,
// `typer/type_inference`), элемент семьи (`TypeStore::stringElementType`), ширина кодовой единицы
// (`TargetContract::charWidthOf` по C++-имени типа — единый владелец факта [target.facts-owner]).

#include "ast/ast_nodes.hpp"
#include "semantic/typer/type_inference.hpp"
#include "target/target.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>

namespace trust {

/// Ширина кодовой единицы символьного типа (бит) — ТОЛЬКО через целевые факты `TargetContract`
/// (единый владелец ширины: char/char8_t=8, char16_t=16, char32_t=32, wchar_t — по triple).
/// nullopt — не символьный тип либо ширина не резолвится (TChar без провайдера).
[[nodiscard]] inline std::optional<unsigned> charCodeUnitBits(const TypeReadModel& reg, const TargetContract& target, TypeId charType) {
    const TypeId c = reg.store().desugaredTypeId(charType);
    if (typeGroupOf(c) != Group::kChars) {
        return std::nullopt;
    }
    const std::string_view cpp = target.typeCppFacts().cppNameOf(reg.store().cppFactsKeyOf(c));
    if (cpp.empty()) {
        return std::nullopt;
    }
    const std::optional<std::uint32_t> w = target.charWidthOf(cpp);
    if (!w.has_value()) {
        return std::nullopt;
    }
    return static_cast<unsigned>(*w);
}

/// Результат классификации строкового литерала: элемент семьи и число его кодовых единиц.
struct StringLiteralChar {
    TypeId element = INVALID_TYPE_ID;
    std::size_t count = 0;
};

/// Классифицировать строковый литерал. nullopt — kind не строковый литерал, ширина/тело не резолвятся.
[[nodiscard]] inline std::optional<StringLiteralChar> classifyStringLiteral(const Literal& lit, const TypeReadModel& reg, const TargetContract& target) {
    // Вид литерала → базовый тип строки (единый конвейер `literalType`), затем элемент семьи.
    const TypeId strType = literalType(lit, reg);
    if (strType == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeId element = reg.store().stringElementType(reg.store().desugaredTypeId(strType));
    if (element == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const std::optional<unsigned> bits = charCodeUnitBits(reg, target, element);
    if (!bits.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::size_t> count = utils::stringLiteralUnitCount(lit.text(), *bits);
    if (!count.has_value()) {
        return std::nullopt;
    }
    return StringLiteralChar{element, *count};
}

} // namespace trust