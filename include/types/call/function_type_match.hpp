#pragma once

// Совместимость ЗНАЧЕНИЙ функционального типа (`std::function<...>`): две сигнатуры
// эквивалентны, если совпадают возврат, параметры, variadic-слот и trust-бит. Формальная
// идентичность уже даёт интернирование (`getOrCreateFunctionType`), но канонически `void`
// выражается ДВУМЯ способами (INVALID = «аннотации нет» и TypeId `:Void`), поэтому сравнение
// обязано нормализовать их — иначе лямбда без `:Void` не совпала бы с `:Function<:Void,...>`.
// Единственный владелец правила — этот хедер; вторая реализация сравнения запрещена ([fact.owner]).

#include "types/type_read.hpp"
#include "types/type/data_payload.hpp"
#include "types/type_id.hpp"
#include "types/group.hpp"
#include <optional>

namespace trust {

/// Сигнатура вызываемого значения: сам функциональный тип либо pointee адреса функции
/// (указатель/ссылка). nullopt — тип не является функциональным значением.
[[nodiscard]] inline std::optional<TypeId> callableSignatureOf(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeId canonical = reg.store().desugaredTypeId(type);
    if (!typeRefOf(canonical).has_value() && reg.store().getTypeDataAs<FunctionTypeData>(canonical) != nullptr) {
        return canonical;
    }
    const TypeId pointee = reg.store().getPointeeType(canonical);
    if (pointee != INVALID_TYPE_ID && reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(pointee)) != nullptr) {
        return pointee;
    }
    return std::nullopt;
}

/// Тип рендерится как C++-декларатор указателя/ссылки на функцию (`Ret(*)(Args)` и т.п.),
/// поэтому имя переменной обязано стоять ВНУТРИ декларатора. Вложенный указатель на функцию в
/// шаблонном аргументе (`Array<Ret(*)(Args)>`) сюда не относится — имя идёт после типа.
[[nodiscard]] inline bool isFunctionPointerDeclaratorType(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canonical = reg.store().desugaredTypeId(type);
    const std::optional<RefType> rt = typeRefOf(canonical);
    if (!rt.has_value() || !isViewRefKind(*rt)) {
        return false;
    }
    return reg.store().getTypeDataAs<FunctionTypeData>(canonical) != nullptr;
}

/// Совместимы ли два функциональных значения для присваивания/передачи/возврата.
/// false — вызывающий обязан выдать явную диагностику (тихий fallback запрещён).
[[nodiscard]] inline bool functionValueTypesCompatible(const TypeReadModel& reg, TypeId lhs, TypeId rhs) {
    if (lhs == INVALID_TYPE_ID || rhs == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId lc = reg.store().desugaredTypeId(lhs);
    const TypeId rc = reg.store().desugaredTypeId(rhs);
    if (lc == rc) {
        return true;
    }
    // Closure-типы НОМИНАЛЬНЫ и существуют ТОЛЬКО у generic-лямбд (шаблонный call-оператор), поэтому
    // конверсии closure ↔ функциональное значение нет: разные замыкания несовместимы, а generic-closure
    // нельзя выразить через `std::function`.
    if (reg.store().isClosureType(lc) || reg.store().isClosureType(rc)) {
        return false;
    }
    const auto* a = reg.store().getTypeDataAs<FunctionTypeData>(lc);
    const auto* b = reg.store().getTypeDataAs<FunctionTypeData>(rc);
    if (a == nullptr || b == nullptr) {
        return false;
    }
    // Trust-контракт — часть сигнатуры: цель с контрактом требует источника с контрактом;
    // источник с контрактом можно передать в более слабую (без контракта) цель — обязательство
    // при этом не теряется, target лишь не заявляет его.
    if (isTrustedType(rc) && !isTrustedType(lc)) {
        return false;
    }
    // Void нормализуется к INVALID (каноническая форма «нет типа возврата»).
    const auto voidNormalized = [&](TypeId type) {
        if (type == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        const TypeId canonical = reg.store().desugaredTypeId(type);
        return reg.groupOf(canonical) == Group::kVoid ? INVALID_TYPE_ID : canonical;
    };
    if (voidNormalized(a->returnType) != voidNormalized(b->returnType)) {
        return false;
    }
    if (a->paramTypes.size() != b->paramTypes.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a->paramTypes.size(); ++i) {
        if (reg.store().desugaredTypeId(a->paramTypes[i]) != reg.store().desugaredTypeId(b->paramTypes[i])) {
            return false;
        }
    }
    if (voidNormalized(a->variadicType) != voidNormalized(b->variadicType)) {
        return false;
    }
    if (a->paramPackPosition != b->paramPackPosition) {
        return false;
    }
    if (a->paramPackType != INVALID_TYPE_ID || b->paramPackType != INVALID_TYPE_ID) {
        if (a->paramPackType == INVALID_TYPE_ID || b->paramPackType == INVALID_TYPE_ID ||
            reg.store().desugaredTypeId(a->paramPackType) != reg.store().desugaredTypeId(b->paramPackType)) {
            return false;
        }
    }
    return true;
}

} // namespace trust