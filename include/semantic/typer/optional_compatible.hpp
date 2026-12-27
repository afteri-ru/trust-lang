#pragma once

// ЕДИНЫЙ владелец совместимости значения с ВНУТРЕННИМ типом `Optional<T>` (контекстная
// обёртка `Optional<T> ← T`): инициализация/присваивание/возврат и элементы литералов
// используют один предикат ([fact.owner]/[fact.single-derivation]). Числовая потеря точности проверяется отдельным
// владельцем `isLossyNumericConversion`.

#include "semantic/typer/type_inference.hpp"
#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/type/ref_conversion.hpp"
#include "types/typekind.hpp"

namespace trust {

/// Совместимость значения с ВНУТРЕННИМ типом optional-цели: exact, numeric (с последующей
/// проверкой сужения), создание ссылки из значения, либо рекурсивно для вложенного Optional.
[[nodiscard]] inline bool optionalInnerCompatible(const TypeReadModel& reg, TypeId target, TypeId source) {
    if (target == INVALID_TYPE_ID || source == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId tc = reg.store().desugaredTypeId(target);
    const TypeId sc = reg.store().desugaredTypeId(source);
    if (tc == sc) {
        return true;
    }
    if (isOptionalInstanceType(tc, reg)) {
        const auto* opt = reg.store().getTypeDataAs<NativeTemplateTypeData>(tc);
        return opt != nullptr && opt->args.size() == 1 && optionalInnerCompatible(reg, opt->args[0], source);
    }
    if (isArithmeticGroup(typeGroupOf(tc)) && isArithmeticGroup(typeGroupOf(sc))) {
        return true;
    }
    // Обе стороны — ссылочные виды: совместимость по ЕДИНОМУ правилу конверсии (ковариантный
    // upcast `shared/weak/ptr`, запрет смены оси/замка). Значение → ссылка обработано ниже.
    const bool targetRef = typeRefOf(tc).has_value();
    const bool sourceRef = typeRefOf(sc).has_value();
    if (targetRef && sourceRef) {
        return refConversionRule(reg, sc, tc).allowed;
    }
    // Создание владеющей ссылки из значения (`Optional<std::shared_ptr<T>> ← value`).
    if (targetRef && !sourceRef) {
        return true;
    }
    return false;
}

} // namespace trust
