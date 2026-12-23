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

/// Достаточность АРНОСТИ вызова по объявленной сигнатуре ([fact.single-derivation]): variadic
/// слот или type-pack открывают хвост (проверяется только нижняя граница), фиксированная форма
/// требует точного совпадения. `minimumArgs` — минимум явно переданных позиций: `paramTypes.size()`
/// для полной арности, меньше — когда форма допускает опущенные слоты (подставленные defaults).
/// ЕДИНСТВЕННЫЙ владелец правила «арность по сигнатуре» для `types/call` и семантики вызова.
[[nodiscard]] inline bool signatureAcceptsArgCount(const FunctionTypeData& fd, std::size_t provided, std::size_t minimumArgs) noexcept {
    const bool opensTail = fd.variadicType != INVALID_TYPE_ID || fd.paramPackType != INVALID_TYPE_ID;
    if (provided < minimumArgs) {
        return false;
    }
    return opensTail || provided <= fd.paramTypes.size();
}

/// Полная арность (минимум = объявленные параметры сигнатуры).
[[nodiscard]] inline bool signatureAcceptsArgCount(const FunctionTypeData& fd, std::size_t provided) noexcept {
    return signatureAcceptsArgCount(fd, provided, fd.paramTypes.size());
}

/// Каноническая форма типа для сравнения ФОРМЫ сигнатуры: оба канонических написания `void`
/// (`INVALID` = «нет типа» и TypeId `:Void`) нормализуются к `INVALID`, алиасы раскрываются
/// (`desugaredTypeId`). ЕДИНЫЙ владелец нормализации для сравнений сигнатур ([fact.owner]).
[[nodiscard]] inline TypeId normalizedShapeType(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const TypeId canonical = reg.store().desugaredTypeId(type);
    return reg.groupOf(canonical) == Group::kVoid ? INVALID_TYPE_ID : canonical;
}

/// Точное совпадение ФОРМЫ сигнатур (возврат, параметры, variadic-слот, pack-позиция/тип).
/// ЕДИНСТВЕННЫЙ владелец сравнения формы сигнатур ([fact.owner]/[fact.single-derivation]) —
/// для структурных границ (`~~`/`~~~`/`<~~`) и точной формы требований; совместимость значений
/// (правила формы + trust-контракт) — `functionValueTypesCompatible`.
[[nodiscard]] inline bool signatureShapesEqual(const TypeReadModel& reg, TypeId lhs, TypeId rhs) {
    const auto* a = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(lhs));
    const auto* b = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(rhs));
    if (a == nullptr || b == nullptr || a->paramTypes.size() != b->paramTypes.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a->paramTypes.size(); ++i) {
        if (normalizedShapeType(reg, a->paramTypes[i]) != normalizedShapeType(reg, b->paramTypes[i])) {
            return false;
        }
    }
    if (normalizedShapeType(reg, a->returnType) != normalizedShapeType(reg, b->returnType)) {
        return false;
    }
    if (normalizedShapeType(reg, a->variadicType) != normalizedShapeType(reg, b->variadicType)) {
        return false;
    }
    if (a->paramPackPosition != b->paramPackPosition) {
        return false;
    }
    return normalizedShapeType(reg, a->paramPackType) == normalizedShapeType(reg, b->paramPackType);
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
    if (normalizedShapeType(reg, a->returnType) != normalizedShapeType(reg, b->returnType)) {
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
    if (normalizedShapeType(reg, a->variadicType) != normalizedShapeType(reg, b->variadicType)) {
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