#pragma once

#include <cstdint>

#include "types/typekind.hpp"

namespace trust {

// `Group` объявлен в общем заголовке контракта представления `runtime/trust/type_state.hpp`
// (рядом с TypeKind),
// чтобы компилятор и рантайм использовали ОДНИ числовые коды. Здесь — классификация групп.
enum class ValueCategory : uint8_t {
    kVoid,
    kAny,
    kArithmetics,
    kStrings,
    kTensors,
    kContainers,
    kStructured,
    kCallable,
    kClasses,
    kRanges,
    kIterators,
    kDateTime,
    kAsync,
    kSync,
    kExceptions,
    kNative,
    kEllipsis,
    kCount, // must be last - number of categories
};

using CategoryMask = uint32_t;

/// Принадлежность группы категории значения — ЕДИНСТВЕННЫЙ источник (запись на `Group`).
/// `switch` без `default`: новый `Group` обязан получить строку здесь (иначе `-Wswitch` -> `-Werror`).
constexpr CategoryMask categoryMaskOf(Group g) noexcept {
    switch (g) {
    case Group::kAuto:
    case Group::kTemplateParam:
    case Group::kReftype:
    case Group::kPackExpansion:
    case Group::kTypeSets:
    case Group::kRequirements:
    case Group::kTemplateValue:
        return 0;
    case Group::kVoid:
        return 1u << static_cast<uint8_t>(ValueCategory::kVoid);
    case Group::kAny:
        return 1u << static_cast<uint8_t>(ValueCategory::kAny);
    case Group::kLogical:
    case Group::kIntegers:
    case Group::kUnsigned:
    case Group::kNumbers:
    case Group::kBFloat:
    case Group::kComplex:
    case Group::kArbitraryPrecision:
    case Group::kArithmetics:
        return 1u << static_cast<uint8_t>(ValueCategory::kArithmetics);
    case Group::kChars:
    case Group::kStrings:
        return 1u << static_cast<uint8_t>(ValueCategory::kStrings);
    case Group::kDicts:
    case Group::kContainers:
        return 1u << static_cast<uint8_t>(ValueCategory::kContainers);
    case Group::kTensors:
        return 1u << static_cast<uint8_t>(ValueCategory::kTensors);
    case Group::kStructured:
    case Group::kEnums:
    case Group::kVariants:
    case Group::kStructs:
        return 1u << static_cast<uint8_t>(ValueCategory::kStructured);
    case Group::kCallable:
        return 1u << static_cast<uint8_t>(ValueCategory::kCallable);
    case Group::kClasses:
    case Group::kClassDefs:
        return 1u << static_cast<uint8_t>(ValueCategory::kClasses);
    case Group::kRanges:
        return 1u << static_cast<uint8_t>(ValueCategory::kRanges);
    case Group::kIterators:
        return 1u << static_cast<uint8_t>(ValueCategory::kIterators);
    case Group::kDateTime:
        return 1u << static_cast<uint8_t>(ValueCategory::kDateTime);
    case Group::kAsync:
        return 1u << static_cast<uint8_t>(ValueCategory::kAsync);
    case Group::kSync:
    case Group::kAccessPolicy:
        return 1u << static_cast<uint8_t>(ValueCategory::kSync);
    case Group::kExceptions:
        return 1u << static_cast<uint8_t>(ValueCategory::kExceptions);
    case Group::kNative:
    case Group::kNativeClass:
    case Group::kDeleterPolicy:
        return 1u << static_cast<uint8_t>(ValueCategory::kNative);
    case Group::kEllipsis:
        return 1u << static_cast<uint8_t>(ValueCategory::kEllipsis);
    }
    // Значение вне перечислителя: категории нет.
    return 0;
}

constexpr bool belongsToCategory(Group g, ValueCategory c) noexcept {
    return (categoryMaskOf(g) & (1u << static_cast<uint8_t>(c))) != 0;
}

/// Трейты группы — независимые оси классификации (разные вопросы; не сливаются в один предикат).
enum class GroupTrait : uint8_t {
    kNone = 0,
    /// Не материализуется как значение: builtin-регистрация требует Data=0.
    kAbstract = 1u << 0,
    /// Provider-gate: реализации не требует.
    kMarker = 1u << 1,
    /// Участвует в проверках class-подобных типов (планировщик type-check).
    kClassLike = 1u << 2,
    /// C++-полиморфизм не виден в MethodTable: статический ответ «не подтип» может быть неверен.
    kRuntimePolymorphic = 1u << 3,
};

using GroupTraits = uint8_t;

/// Одна запись на `Group` (исчерпывающий `switch` без `default`).
constexpr GroupTraits traitsOf(Group g) noexcept {
    switch (g) {
    case Group::kAuto:
    case Group::kVoid:
    case Group::kEllipsis:
        return static_cast<GroupTraits>(GroupTrait::kMarker);
    case Group::kLogical:
    case Group::kIntegers:
    case Group::kUnsigned:
    case Group::kNumbers:
    case Group::kBFloat:
    case Group::kComplex:
    case Group::kArbitraryPrecision:
    case Group::kChars:
    case Group::kStrings:
    case Group::kDicts:
    case Group::kReftype:
    case Group::kEnums:
    case Group::kVariants:
    case Group::kAccessPolicy:
    case Group::kDeleterPolicy:
    case Group::kPackExpansion:
    case Group::kTypeSets:
    case Group::kRequirements:
        return static_cast<GroupTraits>(GroupTrait::kNone);
    case Group::kTensors:
    case Group::kContainers:
    case Group::kRanges:
    case Group::kAny:
        return static_cast<GroupTraits>(GroupTrait::kAbstract);
    case Group::kStructured:
    case Group::kCallable:
    case Group::kIterators:
    case Group::kDateTime:
    case Group::kArithmetics:
    case Group::kTemplateParam:
    case Group::kTemplateValue:
        return static_cast<GroupTraits>(GroupTrait::kAbstract) | static_cast<GroupTraits>(GroupTrait::kMarker);
    case Group::kStructs:
    case Group::kClassDefs:
        return static_cast<GroupTraits>(GroupTrait::kClassLike);
    case Group::kNativeClass:
        return static_cast<GroupTraits>(GroupTrait::kClassLike) | static_cast<GroupTraits>(GroupTrait::kRuntimePolymorphic);
    case Group::kExceptions:
        return static_cast<GroupTraits>(GroupTrait::kAbstract) | static_cast<GroupTraits>(GroupTrait::kClassLike) |
               static_cast<GroupTraits>(GroupTrait::kRuntimePolymorphic);
    case Group::kClasses:
    case Group::kAsync:
    case Group::kSync:
    case Group::kNative:
        return static_cast<GroupTraits>(GroupTrait::kAbstract) | static_cast<GroupTraits>(GroupTrait::kMarker) |
               static_cast<GroupTraits>(GroupTrait::kClassLike) | static_cast<GroupTraits>(GroupTrait::kRuntimePolymorphic);
    }
    return static_cast<GroupTraits>(GroupTrait::kNone);
}

constexpr bool hasGroupTrait(Group g, GroupTrait trait) noexcept {
    return (traitsOf(g) & static_cast<GroupTraits>(trait)) != 0;
}

constexpr bool isAbstractGroup(Group g) noexcept {
    return hasGroupTrait(g, GroupTrait::kAbstract);
}

constexpr bool isMarkerGroup(Group g) noexcept {
    return hasGroupTrait(g, GroupTrait::kMarker);
}

constexpr bool isClassLikeGroup(Group g) noexcept {
    return hasGroupTrait(g, GroupTrait::kClassLike);
}

constexpr bool isRuntimePolymorphicGroup(Group g) noexcept {
    return hasGroupTrait(g, GroupTrait::kRuntimePolymorphic);
}

// Узкая классификация машинной арифметики (целые со знаком/без знака и float), используемая
// продвижением (promotion.hpp). Это НЕ то же самое, что числовая категория: Bool/BFloat/Complex/
// ArbitraryPrecision в неё не входят. Символьные типы (kChars) в неё НЕ входят: символ — не число
// (арифметика только через явное преобразование `:Int32(ch)`), поэтому смешение символов и чисел —
// обычная несовместимость типов.
constexpr bool isArithmeticGroup(Group g) noexcept {
    return g == Group::kIntegers || g == Group::kUnsigned || g == Group::kNumbers;
}

// Абстрактная КАТЕГОРИЙНАЯ группа-умбрелла — широчайшая над ВСЕЙ своей категорией значения
// (`:Arithmetics`): `X <: :Arithmetics` для любого X числовой категории. Требует ненулевой категории
// (`categoryMaskOf != 0`), т.е. группа обозначает КАТЕГОРИЮ, а не отдельный вид. Класс-подобные
// умбреллы (`:Classes`/`:Native`) сюда НЕ входят — это метатип, не подтип значений.
[[nodiscard]] constexpr bool isCategoryUmbrellaGroup(Group g) noexcept {
    return isAbstractGroup(g) && isMarkerGroup(g) && !isClassLikeGroup(g) && categoryMaskOf(g) != 0;
}

// Числовая категория целиком (все `ValueCategory::kArithmetics`): машинная арифметика, Bool,
// BFloat, Complex и произвольная точность. Единственный владелец — эта функция.
[[nodiscard]] inline bool isNumericGroup(Group g) noexcept {
    return belongsToCategory(g, ValueCategory::kArithmetics);
}

// Скалярные группы, сравнимые встроенными операторами: числовая категория и строки.
[[nodiscard]] inline bool isComparableScalarGroup(Group g) noexcept {
    return isNumericGroup(g) || belongsToCategory(g, ValueCategory::kStrings);
}

// Группа, в которой `Data` — ИДЕНТИЧНОСТЬ семейства (символ/строка), а НЕ ширина: `kChars`
// (`Char`/`Char8`/`Char16`/`Char32`/`WChar`/`TChar`) и `kStrings` (`std::basic_string<Elem>`). Смешение
// семейств одной такой группы — ошибка типа (явная конверсия обязательна) во всех позициях
// присваивания/аргумента/литерала коллекции — единственный предикат для этих проверок.
[[nodiscard]] constexpr bool isCharStringFamilyGroup(Group g) noexcept {
    return g == Group::kChars || g == Group::kStrings;
}

// C++-integral: машинные целые (со знаком/без знака) и Bool. Символьные типы (kChars) — отдельная
// категория `Strings`, не числа: в integral-классификацию не входят.
[[nodiscard]] inline bool isIntegralGroup(Group g) noexcept {
    return g == Group::kIntegers || g == Group::kUnsigned || g == Group::kLogical;
}

// Тип значений, допускающий C-представление перечисления (`enum : underlying`): машинное целое
// со знаком/без знака (Bool — отдельная логическая группа, C-enum его не выражает).
[[nodiscard]] inline bool isCEnumValueTypeGroup(Group g) noexcept {
    return g == Group::kIntegers || g == Group::kUnsigned;
}

// Машинная арифметика либо произвольная точность (Rational/BigInteger).
[[nodiscard]] inline bool isArithmeticOrBigGroup(Group g) noexcept {
    return isArithmeticGroup(g) || g == Group::kArbitraryPrecision;
}

// Машинная арифметика и Bool (скалярные элементы с числовым представлением).
[[nodiscard]] inline bool isArithmeticOrLogicalGroup(Group g) noexcept {
    return isArithmeticGroup(g) || g == Group::kLogical;
}

// Группы с плавающей точкой (float и bfloat16).
[[nodiscard]] inline bool isFloatingGroup(Group g) noexcept {
    return g == Group::kNumbers || g == Group::kBFloat;
}

} // namespace trust
