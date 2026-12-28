#pragma once

// Предикаты категории типа (после канонизации алиасов) — единый источник проверок
// «std::any / enum / variant / многомерный массив» для семантики и кодогенерации.

#include "types/type_read.hpp"
#include "types/registry/builtin_registry.hpp"
#include "types/type_subtype.hpp"
#include "types/registry/structural_interner.hpp"
#include "types/type_data.hpp"
#include "types/type/data_kind.hpp"
#include "types/names/type_names.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

namespace trust {

// Истина, если TypeId после раскрытия цепочки алиасов (канонизации) относится к
// Group::kAny (std::any). Единый источник проверки «any-операнд» для семантики
// выражений и кодогенерации (std::any_cast). INVALID_TYPE_ID → false.
inline bool isAnyType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.groupOf(id) == Group::kAny;
}

// Auto — НЕ пользовательский тип; в кодоген не попадает (инвариант). Для совместимости/overload
// ведёт себя как «неизвестно» (принимает и принимается всё, низший ранг kAnyLike).
inline bool isAutoType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.groupOf(id) == Group::kAuto;
}

// Истина, если TypeId после канонизации — встроенный Bool. Единый источник предиката «это Bool»
// (сравнение с каноническим Bool, а не с группой: группа kLogical — это именно Bool). INVALID → false.
inline bool isBoolType(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const std::optional<TypeId> boolId = reg.findType(type::Bool);
    return boolId.has_value() && reg.store().desugaredTypeId(id) == reg.store().desugaredTypeId(*boolId);
}
// Истина, если TypeId после канонизации относится к Group::kEnums (типобезопасное
// перечисление, EnumTypeData). Единый источник для семантики (резолв Color.RED / Color[k],
// типизация CompareOp) и кодогенерации (эмиссия enum-структуры и операторов). INVALID → false.
inline bool isEnumType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.groupOf(id) == Group::kEnums;
}

// Представление перечисления — ПРОИЗВОДНЫЙ факт от типа значений (не хранится в дескрипторе):
// машинное целое (знаковое/беззнаковое) → CPlain (`enum TAG : underlying`), иначе (`Bool`,
// строки, вещественные/произвольной точности, `Any`) → Wrapped (`struct : trust::Enum`).
enum class EnumRepresentation : std::uint8_t { Wrapped, CPlain };

/// ЕДИНСТВЕННОЕ вычисление представления перечисления (по типу значений владельца).
[[nodiscard]] inline EnumRepresentation enumRepresentationOf(const EnumTypeData& data, const TypeReadModel& reg) noexcept {
    return isCEnumValueTypeGroup(reg.groupOf(data.valueType)) ? EnumRepresentation::CPlain : EnumRepresentation::Wrapped;
}

/// Предикат C-представления по TypeId; не-enum/INVALID → false.
[[nodiscard]] inline bool isCRepresentationEnum(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    const auto* data = reg.store().getTypeDataAs<EnumTypeData>(canonical);
    return data != nullptr && enumRepresentationOf(*data, reg) == EnumRepresentation::CPlain;
}

// Истина, если TypeId после канонизации относится к Group::kVariants (гетерогенный вариант,
// VariantTypeData; каждый член своего типа). Единый источник для семантики (резолв Value.RED →
// тип члена) и кодогенерации (эмиссия std::variant<...>). INVALID → false.
inline bool isVariantType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.groupOf(id) == Group::kVariants;
}

// Встроенный ПРОИЗВОДНЫЙ тип: сам builtin (index <= builtinCount) ЛИБО структурный/нативный
// ИНСТАНС встроенного шаблона (`std::basic_string<Elem, Traits, Alloc>`→`:std::basic_string`, `Vector/Array/Range/Tensor`). Операторы и
// рантайм-дескриптор таких типов — ЯЗЫКОВЫЕ (примитив / Group+Data), а НЕ пользовательские объявления.
// Механизм-предикат (НЕ по конкретному семейству/строке). INVALID → false.
inline bool isBuiltinDerivedType(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = reg.store().desugaredTypeId(id);
    return reg.store().isBuiltinType(canonical) || reg.builtins().abstractBuiltinOf(canonical) != INVALID_TYPE_ID;
}

// Истина, если TypeId после канонизации — СТРУКТУРНЫЙ кортеж (`TupleTypeData`). Единый источник
// проверки «это кортеж?» рядом с isEnumType/isVariantType (второго написания в потребителях нет). INVALID → false.
inline bool isTupleType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.store().isTypeDataKind(reg.store().desugaredTypeId(id), TypeDataKind::kTuple);
}

// Истина, если TypeId — инстанциация builtin `Optional<T>`. Единый владелец проверки
// «optional-цель» для семантики и кодогенерации (второго определения нет). INVALID → false.
inline bool isOptionalInstanceType(TypeId id, const TypeReadModel& reg) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canon = reg.store().desugaredTypeId(id);
    const auto* nt = reg.store().getTypeDataAs<NativeTemplateTypeData>(canon);
    const std::optional<TypeId> base = reg.findType(type::Optional);
    return nt != nullptr && nt->templateOf != INVALID_TYPE_ID && base.has_value() &&
           reg.store().desugaredTypeId(nt->templateOf) == reg.store().desugaredTypeId(*base);
}

// Истина, если целевой тип допускает none-литерал `_` (пустое значение): `Optional<T>` и
// handle-виды, для которых таблица `RefType × операция` разрешает init-tracking (`shared/weak/unique`).
// Единый владелец правила для семантических проверок и кодогенерации (`emitValueForTarget`);
// `Void`-возврат обрабатывается отдельно позицией return.
inline bool isNoneLiteralTargetType(const TypeReadModel& reg, TypeId id) noexcept {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canon = reg.store().desugaredTypeId(id);
    const std::optional<RefType> rk = typeRefOf(getTypeKind(canon));
    return refOperationRule(rk, RefOperation::kInitTracking).allowed || isOptionalInstanceType(canon, reg);
}

// Истина, если TypeId - структурный Array-тип с НЕСКОЛЬКИМИ размерностями (`:Bool[3,4]`) ИЛИ
// элементный тип сам является массивом (вложенный `[[1,2],[3,4]]`). Многомерные массивы
// регистрируются в реестре, но генерация C++ (тензоры LibTorch) не реализована → диагностика.
/// Многомерный ФИКСИРОВАННЫЙ массив (несколько размерностей в аннотации `:T[3,4]`): C++-генерация
/// пока не поддержана (переводится в тензоры). Вложенные контейнерные элементы
/// (`Vector<Vector<T>>`, `Array<Array<T,N>,M>`) сюда НЕ входят — их кодоген эмитит рекурсивно.
inline bool isMultiDimArray(TypeId id, const TypeReadModel& reg) noexcept {
    if (!reg.store().isArrayType(id)) {
        return false;
    }
    return reg.store().arrayDimensions(id).size() > 1;
}

// Истина, если TypeId после канонизации — набор типов (Group::kTypeSets). Единый источник проверки
// «набор-значение/граница» для семантики и кодогенерации. INVALID → false.
inline bool isTypeSetType(TypeId id, const TypeReadModel& reg) noexcept {
    return id != INVALID_TYPE_ID && reg.groupOf(id) == Group::kTypeSets;
}

// Истина, если тип не даёт by-value представления (открытый член набора представления):
// INVALID (нет наблюдения), `Any` (стертый) и `Auto` (не тип). ЕДИНЫЙ предикат правила «открытости»
// для канонизатора набора (`closedUnionOf`) и классификатора уровня (`optimize`); второе
// определение этого правила запрещено ([fact.owner]/[fact.single-derivation]).
inline bool isOpenRepresentationMember(TypeId id, const TypeReadModel& reg) noexcept {
    return id == INVALID_TYPE_ID || isAnyType(id, reg) || isAutoType(id, reg);
}

} // namespace trust
