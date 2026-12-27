#pragma once

// Зона «факты о вызовах и параметрах»: тип аргумента сайта и непрозрачность тела. Значение аргумента
// и узел параметра по ПОЗИЦИИ — единая проекция владельца AST (`ast/value_slots.hpp`); здесь не
// дублируется. Зона не принимает решений о представлении — только собирает/проецирует факты.

#include "types/type_id.hpp"

#include <cstddef>

namespace trust {

class CallExpr;
class FuncDecl;

} // namespace trust

namespace trust::optimize {

/// Тип аргумента сайта в ПОЗИЦИИ параметра — проекция материализованного семантикой типа значения
/// (`ast::materializedValueType`); `INVALID_TYPE_ID` — аргумента/наблюдения нет. Тип НЕ хранится:
/// владелец факта — узел ([fact.owner]/[backend.no-reanalysis]).
[[nodiscard]] TypeId argumentTypeAt(const CallExpr& call, std::size_t position);

/// В теле функции есть C++-вставка (`{% ... %}`): имена внутри неё кодоген преобразует в C++-текст
/// без участия стадии, поэтому использование параметров из вставки ненаблюдаемо.
[[nodiscard]] bool bodyHasCppEmbed(const FuncDecl& body);

} // namespace trust::optimize