#pragma once

// Материализация целей НЕЯВНЫХ конверсий аргументов: решение принимает семантика
// (по УЖЕ выбранной сигнатуре), кодоген только печатает. Устраняет повторный вывод
// приведения из FunctionTypeData в эмиттерах (semantic ↔ codegen не расходятся).

#include "ast/ast_nodes.hpp"

#include <vector>

namespace trust {

class Context;
struct FunctionTypeData;

/// Кросс-семейный аргумент вызова (Char/Str<Element>) при РАЗРЕШЁННОЙ сигнатуре — ошибка типа:
/// семейства одной группы (`kChars`/`kStrings`) не преобразуются неявно. Позиция проверки — слот
/// `boundArgs` (порядок параметров; default-слоты пропускаются — их тип задан объявлением).
void checkArgumentFamilyMismatch(Context& ctx, const CallExpr& call, const FunctionTypeData& fd);

/// Заполняет `CallExpr::argCasts` (порядок `boundArgs`/`m_args`) и `Binary::argCasts`
/// (member - правый операнд, free - левый+правый) по выбранным сигнатурам
/// (`resolvedSignature`/`resolvedOperator.signature`). INVALID_TYPE_ID в слоте = без приведения
/// (Any/INVALID-параметр); для Binary тип параметра записывается всегда (кодоген приводит).
/// Контракт: эмиттеры печатают приведение по этим слотам и не выводят его из сигнатуры.
void materializeArgCasts(std::vector<AstNodePtr>& roots, Context& ctx);

} // namespace trust
