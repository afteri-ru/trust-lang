#pragma once

// Материализация целей НЕЯВНЫХ конверсий аргументов: решение принимает семантика
// (по УЖЕ выбранной сигнатуре), кодоген только печатает. Устраняет повторный вывод
// приведения из FunctionTypeData в эмиттерах (semantic ↔ codegen не расходятся).

#include "ast/ast_nodes.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <vector>

namespace trust {

class Context;
struct FunctionTypeData;

/// Цель приведения аргумента к типу параметра (единое правило для всех форм вызова и плана
/// рантайм-выбора): параметр `:Any` сохраняется (носитель с точным trust-тегом), `Auto` (внутренний
/// sentinel «не выведен»), тип замыкания и невалидный параметр — без приведения (INVALID).
[[nodiscard]] TypeId callArgCastTarget(const TypeReadModel& reg, TypeId param);

/// Единый сборщик целей приведения аргументов сайта вызова по выбранной сигнатуре ([fact.single-derivation]):
/// слот i (позиция аргумента) берёт параметр `paramOffset + i` (хвост — `variadicType`);
/// цель — `callArgCastTarget`. Один владелец правила для `CallExpr`/`DictLiteralNode` и
/// альтернатив рантайм-плана; представление identity-слота (сам тип цели) едино.
[[nodiscard]] std::vector<TypeId> buildArgumentCasts(const TypeReadModel& reg, const FunctionTypeData& fd, std::size_t argCount, std::size_t paramOffset = 0);

/// Кросс-семейный аргумент вызова (Char/std::basic_string<Element>) при РАЗРЕШЁННОЙ сигнатуре — ошибка типа:
/// семейства одной группы (`kChars`/`kStrings`) не преобразуются неявно. Позиция проверки — слот
/// `boundArguments` (порядок параметров; default-слоты пропускаются — их тип задан объявлением).
void checkArgumentFamilyMismatch(Context& ctx, const CallExpr& call, const FunctionTypeData& fd);

/// Проверка одного аргумента/значения по умолчанию относительно типа параметра: семейная
/// совместимость и коэрция односимвольного строкового литерала в элемент-символ.
void checkArgumentFamilyMismatchForValue(Context& ctx, const AstNodeBase* value, TypeId param, std::size_t argNumber, bool fromDefault);

/// Заполняет `CallResolution::argumentCasts` (порядок `boundArguments`/`m_args`)
/// (member - правый операнд, free - левый+правый) по выбранным сигнатурам
/// (`selection.effectiveSignature`). INVALID_TYPE_ID в слоте = без приведения
/// (Any/INVALID-параметр); для Binary тип параметра записывается всегда (кодоген приводит).
/// Контракт: эмиттеры печатают приведение по этим слотам и не выводят его из сигнатуры.
void materializeArgCasts(std::vector<AstNodePtr>& roots, Context& ctx);

} // namespace trust
