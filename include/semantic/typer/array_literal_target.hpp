#pragma once

// ЕДИНЫЙ владелец правила «литерал-массив совместим с целевым контейнерным типом»
// (`Vector<Elem>` / `Array<Elem,N>`): форма (строгая длина Array, заполнители) и рекурсивно
// элементы. Используется и материализатором (ContainerTyper, с записью типов и диагностикой),
// и ранжированием перегрузок (проверка кандидата без побочных эффектов и диагностик).

#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "semantic/typer/optional_compatible.hpp"
#include "semantic/typer/type_inference.hpp"
#include "types/type_data.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "types/group.hpp"
#include "types/type_id.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_read.hpp"
#include "types/type_subtype.hpp"
#include "types/type/numeric_conversion.hpp"
#include "types/typekind.hpp"

#include <cstddef>
#include <string_view>
#include <vector>

namespace trust::semantic {

/// Совместим ли скалярный элемент-значение с целевым элементом-типом (для литерала-массива):
/// та же каноническая идентичность; целочисленный литерал, влезающий в целую цель; числовое
/// расширение в ту же группу. Без побочных эффектов/диагностик.
[[nodiscard]] inline bool arrayElementValueCompatible(const TypeReadModel& reg, const AstNodeBase* value, TypeId sourceType, TypeId targetElem) {
    // `_` (none-литерал) в элементе контейнера: пустое значение допустимо только для цели-
    // обёртки (`Optional`/`shared`/`weak`/`unique`); для значения — ошибка (fail-closed).
    if (value != nullptr && isNoneMarker(value) && targetElem != INVALID_TYPE_ID) {
        return isNoneLiteralTargetType(reg, targetElem);
    }
    if (sourceType == INVALID_TYPE_ID || targetElem == INVALID_TYPE_ID) {
        return true; // тип уже диагностирован/неизвестен — решает кодоген/другая зона
    }
    const TypeId sc = reg.store().desugaredTypeId(sourceType);
    const TypeId tc = reg.store().desugaredTypeId(targetElem);
    if (sc == tc) {
        return true;
    }
    // Ковариантность ссылок (`shared<Derived>`→`shared<Base>`, `weak`, `ptr`) — ТОТ ЖЕ единый
    // владелец `isCovariantRefConversion`, что и в присваивании/аргументе/возврате ([fact.owner]/[fact.single-derivation]).
    if (isCovariantRefConversion(reg, sc, tc)) {
        return true;
    }
    // Контекстная обёртка `Optional<T> ← значение`, совместимое с T (та же, что в инициализации):
    // `Vector<Optional<Int32>> := [1,]`. Потеря точности числовой конверсии — отдельный владелец.
    const auto* dstOptional = reg.store().getTypeDataAs<NativeTemplateTypeData>(tc);
    if (dstOptional != nullptr && dstOptional->templateOf != INVALID_TYPE_ID && dstOptional->args.size() == 1 &&
        reg.store().desugaredTypeId(dstOptional->templateOf) == optionalBaseType(reg)) {
        const TypeId inner = dstOptional->args[0];
        if (!optionalInnerCompatible(reg, inner, sc) || isLossyNumericConversion(reg, sc, inner)) {
            return false;
        }
        return value == nullptr || value->kind() != ParserToken::Kind::IntLiteral || reg.groupOf(inner) != Group::kIntegers ||
               intFitsTarget(requiredText(*value), getTypeKind(reg.store().desugaredTypeId(inner)));
    }
    // Строковый литерал (статическая длительность) → невладеющий view-тип с capability static_view:
    // безопасно (буфер живёт всю программу) и constexpr-пригодно (comptime-таблицы).
    if (value != nullptr && value->kind() == ParserToken::Kind::StrChar && reg.store().isStaticViewType(tc)) {
        return true;
    }
    if (value != nullptr && value->kind() == ParserToken::Kind::IntLiteral) {
        const Group tg = reg.groupOf(tc);
        if ((tg == Group::kIntegers || tg == Group::kUnsigned) && intFitsTarget(requiredText(*value), getTypeKind(tc))) {
            return true;
        }
        return false;
    }
    const Group sg = reg.groupOf(sc);
    const Group tg = reg.groupOf(tc);
    if (value != nullptr && value->kind() == ParserToken::Kind::FloatLiteral && isFloatingGroup(tg)) {
        return true; // вещественный литерал принимает тип целевой вещественной группы
    }
    const bool numS = sg == Group::kIntegers || sg == Group::kUnsigned || sg == Group::kNumbers;
    const bool numT = tg == Group::kIntegers || tg == Group::kUnsigned || tg == Group::kNumbers;
    if (numS && numT && sg == tg && typeDataOf(getTypeKind(sc)) <= typeDataOf(getTypeKind(tc))) {
        return true;
    }
    return false;
}

/// Количество явных элементов-значений литерала-массива (без многоточия).
[[nodiscard]] inline std::size_t arrayLiteralExplicitCount(const DictLiteralNode& node) {
    std::size_t count = 0;
    for (const auto& el : node.m_body) {
        if (el && el->is<ElementMember>() && static_cast<const ElementMember&>(*el).m_value) {
            ++count;
        }
    }
    return count;
}

/// Совместим ли литерал-массив `node` с целевым контейнерным типом `targetType` (без записи фактов
/// и диагностик). Строгая длина `Array<Elem,N>` без явного заполнителя (`... expr ...`/`...`);
/// вложенные литералы проверяются рекурсивно к элементному типу цели.
[[nodiscard]] inline bool arrayLiteralTargetCompatible(const TypeReadModel& reg, const DictLiteralNode& node, TypeId targetType) {
    if (targetType == INVALID_TYPE_ID || !reg.store().isArrayType(targetType)) {
        return false;
    }
    const TypeId targetElem = reg.store().arrayElementType(targetType);
    if (targetElem == INVALID_TYPE_ID) {
        return false;
    }
    const bool targetIsVector = reg.store().isVectorType(targetType);
    const auto& targetDims = reg.store().arrayDimensions(targetType);
    const EllipsisInfo ell = scanArrayEllipsis(node);
    std::size_t capacity = 0;
    if (!targetIsVector) {
        if (targetDims.empty() || targetDims.size() > 1) {
            return false;
        }
        capacity = static_cast<std::size_t>(targetDims.front());
    }
    if (ell.form != EllipsisForm::None) {
        if (ell.form == EllipsisForm::Spread) {
            return false; // spread не материализуется цепочкой target-directed
        }
        if (targetIsVector) {
            return false; // число позиций Vector неизвестно — заполнитель невыразим
        }
        if (!ell.isLast || ell.count != 1 || ell.explicitCount > capacity) {
            return false;
        }
        if (ell.form == EllipsisForm::Repeat && ell.explicitCount == 0) {
            return false;
        }
        return true;
    }
    if (!targetIsVector) {
        if (arrayLiteralExplicitCount(node) != capacity) {
            return false;
        }
    }
    for (const auto& el : node.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        const auto& arg = static_cast<const ElementMember&>(*el);
        if (!arg.m_value) {
            continue;
        }
        if (arg.m_value->kind() == ParserToken::Kind::ArrayInit) {
            if (!reg.store().isArrayType(targetElem)) {
                return false;
            }
            if (!arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*arg.m_value), targetElem)) {
                return false;
            }
            continue;
        }
        const TypeId src = arg.resultType.getTypeId();
        if (!arrayElementValueCompatible(reg, arg.m_value.get(), src, targetElem)) {
            return false;
        }
    }
    return true;
}

} // namespace trust::semantic
