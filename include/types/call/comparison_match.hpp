#pragma once

// Совместимость операндов ВСТРОЕННОГО сравнения — языковое отношение над типами ([fact.owner]/[fact.single-derivation]),
// общее для выражений и `match`. Единственный владелец правила: сравнимы только скаляры
// одной числовой категории либо ОДИН канонический тип; не-скалярные группы не судятся
// (у них свои пути — пользовательские операторы/структурные проверки).

#include "types/group.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <string_view>

namespace trust {

/// Операнды встроенного сравнения совместимы (иначе конструкция невыразима в C++ и доходила
/// бы до компилятора C++). Ошибочный операнд (INVALID) не порождает каскад; `:Any` принимается.
inline bool comparisonOperandsCompatible(const TypeReadModel& reg, TypeId lt, TypeId rt) {
    if (lt == INVALID_TYPE_ID || rt == INVALID_TYPE_ID) {
        return true; // операнд уже ошибочен — без каскада
    }
    if (isAnyType(lt, reg) || isAnyType(rt, reg)) {
        return true;
    }
    const Group lg = reg.groupOf(lt);
    const Group rg = reg.groupOf(rt);
    if (!isComparableScalarGroup(lg) || !isComparableScalarGroup(rg)) {
        return true; // не скалярная группа — не наш случай
    }
    if (isNumericGroup(lg) && isNumericGroup(rg)) {
        return true;
    }
    return reg.store().desugaredTypeId(lt) == reg.store().desugaredTypeId(rt);
}

/// ВСТРОЕННЫЙ тип предоставляет системный оператор-требование INTRINSIC (правило языка —
/// единственный владелец сравнений/равенства, см. `comparisonOperandsCompatible`). Это НЕ
/// требование user-операнда (C++: у встроенных типов оператор intrinsic); класс-интерфейс
/// (`_lt_`/`_eq_`) сравнивается с типом, а наличие intrinsic-оператора определяет ЭТА функция.
/// `std::string`/прочие объявленные операторы сюда не входят — их находит общий путь разрешения
/// операторов (делегируется вызывающим).
inline bool typeSatisfiesIntrinsicOperator(const TypeReadModel& reg, TypeId type, std::string_view dunder) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const Group g = reg.groupOf(type);
    const bool charOrString = isCharStringFamilyGroup(g);
    if (dunder == "_lt_" || dunder == "_le_" || dunder == "_gt_" || dunder == "_ge_") {
        // Комплексные числа не упорядочены (у `std::complex` нет `<`).
        return (isNumericGroup(g) && g != Group::kComplex) || charOrString;
    }
    if (dunder == "_eq_" || dunder == "_ne_") {
        return isNumericGroup(g) || charOrString;
    }
    return false;
}

/// Имя члена-ВОЗМОЖНОСТИ «хешируемость» (интерфейс `:IHashable`): требуемый метод `hash`.
/// Не оператор (в `kImplementedOperators` его нет) — отдельная языковая возможность встроенных.
inline constexpr std::string_view kHashCapabilityMember = "hash";

/// ВСТРОЕННАЯ хешируемость по ГРУППЕ: машинная арифметика (integers/unsigned/numbers), Bool и
/// символьные/строковые семейства хешируемы целевым `std::hash`; Complex/BFloat/ArbitraryPrecision —
/// нет (нужен явный член). Единственный владелец классификации ([type.role-in-typeid]-допустимое сравнение по группе);
/// объявленный `hash`-член пользовательского типа — забота `MethodTable`, не этого предиката.
inline bool typeIsBuiltinHashable(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const Group g = reg.groupOf(type);
    return isArithmeticGroup(g) || g == Group::kLogical || belongsToCategory(g, ValueCategory::kStrings);
}

/// Истина, если TypeId (после канонизации) — СИСТЕМНЫЙ интерфейс-core (`:IComparable`/`:IEquatable`).
/// Ядро знает их как встроенные маркеры (стандартная функциональность на intrinsic-операторах);
/// сравнение с инстанцируемым типом идёт общим путём (см. template_bound). INVALID → false.
inline bool isSystemInterfaceType(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId c = reg.store().desugaredTypeId(id);
    const auto matches = [&](std::string_view name) {
        const TypeId marker = reg.store().builtinIdByName(name);
        return marker != INVALID_TYPE_ID && c == reg.store().desugaredTypeId(marker);
    };
    return matches(type_category::IComparable) || matches(type_category::IEquatable);
}

} // namespace trust