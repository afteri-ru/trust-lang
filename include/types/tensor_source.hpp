// types/tensor_source.hpp - ЕДИНСТВЕННЫЙ владелец решения «какой источник допустим при
// инициализации тензора» (объявленные языковые конверсии строка/Dict/Range -> Tensor и Tensor -> Tensor).
// Используется и семантикой (проверка совместимости в checkAssignmentNarrowing), и кодогеном
// (выбор именованной фабрики провайдера в emitValueForTarget) — второго пути вычисления этого
// факта нет ([fact.owner]/[fact.single-derivation]). Живёт в `types`, потому что это чистая функция над типами, а `semantic`
// и `transpiler` — независимые компоненты, оба зависящие от `types`.
#pragma once

#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

namespace trust {

/// Вид источника ОБЪЯВЛЕННОЙ языковой конверсии в тензор.
enum class TensorSourceKind {
    Other,  ///< не тензор/строка/словарь/диапазон — конверсия запрещена (диагностика)
    Tensor, ///< источник-тензор: совместимость по dtype/статической форме
    Str,    ///< строковое семейство (`kStrings`) -> коды символов (фабрика провайдера `fromString`)
    Dict,   ///< словарь -> рекурсивная структура (фабрика провайдера `fromDict`)
    Range,  ///< диапазон -> последовательность элементов (фабрика провайдера `fromRange`)
};

/// Классификация источника по его типу. `sourceType` — тип значения в исходной позиции.
[[nodiscard]] inline TensorSourceKind tensorSourceKindOf(const TypeReadModel& reg, TypeId sourceType) {
    if (sourceType == INVALID_TYPE_ID) {
        return TensorSourceKind::Other;
    }
    const TypeId canonical = reg.store().desugaredTypeId(sourceType);
    if (reg.store().isTensorLike(canonical)) {
        return TensorSourceKind::Tensor;
    }
    const Group group = reg.groupOf(sourceType);
    if (group == Group::kStrings) {
        return TensorSourceKind::Str;
    }
    if (group == Group::kDicts) {
        return TensorSourceKind::Dict;
    }
    if (reg.store().isRangeType(canonical)) {
        return TensorSourceKind::Range;
    }
    return TensorSourceKind::Other;
}

/// Именованная C++-фабрика провайдера для источника-конверсии; nullptr — фабрики нет
/// (источник-тензор эмитится как есть, `Other` недопустим).
[[nodiscard]] constexpr const char* tensorSourceFactory(TensorSourceKind kind) noexcept {
    switch (kind) {
    case TensorSourceKind::Str:
        return "fromString";
    case TensorSourceKind::Dict:
        return "fromDict";
    case TensorSourceKind::Range:
        return "fromRange";
    case TensorSourceKind::Tensor:
    case TensorSourceKind::Other:
        return nullptr;
    }
    return nullptr;
}

/// Вид ОБРАТНОЙ объявленной конверсии: тензор-ИСТОЧНИК → строковое/словарное значение.
enum class TensorReverseKind {
    None,     ///< не конверсия (источник не тензор либо цель не строка/словарь)
    ToString, ///< rank-1 тензор кодов → строка семейства (`trust::tensorToBasicString`)
    ToDict,   ///< форма тензора → вложенный `Dict` (`trust::tensorToDict`)
};

/// Классификация обратной конверсии по типу источника-тензора и группе ЦЕЛИ. ЕДИНЫЙ владелец
/// решения «тензор → строка/словарь» (общий для семантики и кодогена, [fact.owner]/[fact.single-derivation]).
[[nodiscard]] inline TensorReverseKind tensorReverseKindOf(const TypeReadModel& reg, TypeId sourceType, TypeId targetType) {
    if (sourceType == INVALID_TYPE_ID || targetType == INVALID_TYPE_ID) {
        return TensorReverseKind::None;
    }
    if (!reg.store().isTensorLike(reg.store().desugaredTypeId(sourceType))) {
        return TensorReverseKind::None;
    }
    const Group targetGroup = reg.groupOf(targetType);
    if (targetGroup == Group::kStrings) {
        return TensorReverseKind::ToString;
    }
    if (targetGroup == Group::kDicts) {
        return TensorReverseKind::ToDict;
    }
    return TensorReverseKind::None;
}

} // namespace trust
