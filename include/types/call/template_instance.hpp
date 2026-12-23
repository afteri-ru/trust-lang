#pragma once
// ЕДИНЫЙ путь CTAD для шаблонов-ТИПОВ: вывод типового аргумента из ОДНОГО аргумента-источника
// (итераторы `Iter*(c)`, view-конструкторы). Элемент итерируемого/последовательного аргумента —
// объявленный ЧЛЕН-ТИП `value_type` его определения (1:1 с C++ `Container::value_type`/
// `std::iterator_traits`); конкретные C++-типы (pair/map/…) в компиляторе НЕ упоминаются.
//
// Второго пути вывода элемента быть не должно ([fact.owner]/[fact.single-derivation]): скрытая эвристика «единственный типовой
// аргумент» расходится с объявленным протоколом контейнера и даёт элемент там, где контракта нет.
// Отсутствие `value_type` — НЕ повод для fallback: вызывающий диагностирует это на этапе АНАЛИЗАТОРА
// (fail-closed, [diag.fail-closed]/[diag.layer-matches-check]), а не отдаёт ошибку целевому C++.

#include "types/registry/structural_interner.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace trust {

/// Контрактный член-тип контейнера, задающий элемент итерации (как C++ `std::vector<T>::value_type`,
/// `std::map<K,V>::value_type`). Объявляется МОДЕЛЬЮ контейнера (`:value_type ::- …`).
inline constexpr std::string_view kIterableElementMember = "value_type";

/// Элементный тип аргумента-источника итерации — объявленный ЧЛЕН-ТИП `value_type` его определения
/// (зеркало C++-интерфейса контейнера: `std::vector<T>::value_type`, `std::map<K,V>::value_type` —
/// последний есть ШАБЛОН ОТ НЕСКОЛЬКИХ аргументов, `pair<K,V>`, и вычисляется подстановкой типовых
/// аргументов инстанса). Конкретные C++-типы (pair/map/…) в компиляторе НЕ упоминаются.
/// Для native-ШАБЛОНА член-тип объявлен на АБСТРАКТНОМ владельце (как методы) — ищем и на инстансе,
/// и на владельце. Объявление `value_type` — в МОДЕЛЯХ (`.src`), в т.ч. у ВСТРОЕННЫХ контейнеров
/// (пер-instance overlay член-типов). Отсутствие члена → INVALID: диагностирует вызывающий ([diag.fail-closed]/[diag.layer-matches-check]).
[[nodiscard]] inline TypeId iterableElementTypeOf(const TypeReadModel& reg, StructuralInterner& interner, TypeId argType) {
    if (argType == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const TypeStore& store = reg.store();
    const TypeId canonical = store.desugaredTypeId(argType);
    if (canonical == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    TypeId declared = store.declaredMemberTypeOf(canonical, kIterableElementMember);
    if (declared == INVALID_TYPE_ID) {
        const TypeId abstractOwner = store.nativeTemplateOwner(canonical);
        if (abstractOwner != INVALID_TYPE_ID) {
            declared = store.declaredMemberTypeOf(abstractOwner, kIterableElementMember);
        }
    }
    if (declared == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    // Инстанциация член-типа типовыми аргументами инстанса (для не-шаблона — как есть): `value_type`
    // может быть шаблоном от нескольких аргументов (`pair<K,V>`).
    return interner.instantiateNativeTemplateMemberType(canonical, declared);
}

/// Предусловие CTAD шаблона-типа: у шаблона ровно `argCount` объявленных типовых параметров и нет
/// value-NTTP (арность выводима позиционно). ЕДИНОЕ правило для предусловия вызова и вывода ([fact.single-derivation]).
[[nodiscard]] inline bool isPositionalCtorDeduction(const TypeStore& store, TypeId canonical, std::size_t argCount) {
    const std::vector<TypeId>& params = store.nativeTemplateParamsOf(canonical);
    if (params.size() != argCount) {
        return false;
    }
    for (const TypeId p : params) {
        if (!store.isTemplateParamType(store.desugaredTypeId(p))) {
            return false;
        }
    }
    return true;
}

/// ЕДИНЫЙ вход вывода инстанса НАТИВНОГО шаблона-типа из конструктора (`Iter*(c)`, view-конструкторы,
/// `pair(k,v)`). Арность — `isPositionalCtorDeduction` ([fact.single-derivation]). При ОДНОМ аргументе типовой аргумент — элемент
/// источника по объявленному `value_type` (`iterableElementTypeOf`; итераторы/курсоры); при N аргументах —
/// их типы по порядку (`pair(k,v)` → `pair<typeof k, typeof v>`). Иначе INVALID: диагностирует ВЫЗЫВАЮЩИЙ
/// (fail-closed [diag.fail-closed]/[diag.layer-matches-check]). Второго пути вывода нет ([fact.owner]/[fact.single-derivation]).
[[nodiscard]] inline TypeId deduceNativeTemplateCtorInstance(const TypeReadModel& reg, StructuralInterner& interner, TypeId templateId,
                                                             std::span<const TypeId> argTypes) {
    const TypeStore& store = reg.store();
    const TypeId canonical = store.desugaredTypeId(templateId);
    if (canonical == INVALID_TYPE_ID || !store.isNativeTemplateType(canonical) || !store.nativeTemplateArgs(canonical).empty()) {
        return INVALID_TYPE_ID;
    }
    if (argTypes.empty() || !isPositionalCtorDeduction(store, canonical, argTypes.size())) {
        return INVALID_TYPE_ID;
    }
    if (argTypes.size() == 1) {
        const TypeId element = iterableElementTypeOf(reg, interner, argTypes.front());
        if (element == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        return interner.getOrCreateNativeTemplateType(canonical, {element});
    }
    std::vector<TypeId> args;
    args.reserve(argTypes.size());
    for (const TypeId a : argTypes) {
        if (a == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        args.push_back(getUnqualifiedType(a));
    }
    return interner.getOrCreateNativeTemplateType(canonical, std::move(args));
}

} // namespace trust
