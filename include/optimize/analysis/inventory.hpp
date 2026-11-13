#pragma once

// Зона «факты о вызовах и параметрах»: позиционное значение аргумента, проекция типа аргумента,
// узел параметра, непрозрачность тела. Наблюдение параметра и сбор сайтов — зона `usage`.
// Зона не принимает решений о представлении — только собирает/проецирует факты.
//
// ⚠ Канонический аргумент — `CallExpr::boundArgs` (порядок ПАРАМЕТРОВ, материализует семантика):
// именованные/default-аргументы уже разложены по позициям. Синтаксический `m_args` читается только
// при отсутствии `boundArgs` — это НЕ второй путь вычисления, а проекция того же факта владельца.

#include "types/type_id.hpp"

#include <cstddef>

namespace trust {

class ArgNode;
class AstNodeBase;
class CallExpr;
class FuncDecl;

} // namespace trust

namespace trust::optimize {

/// Каноническое значение аргумента по ПОЗИЦИИ ПАРАМЕТРА (разворачивает обёртку `ArgNode`);
/// nullptr — позиции нет (например, хвостовой default опущен).
[[nodiscard]] const AstNodeBase* argumentValueAt(const CallExpr& call, std::size_t position);

/// Тип аргумента сайта в ПОЗИЦИИ ПАРАМЕТРА — проекция материализованного семантикой типа значения
/// (`ast::materializedValueType`); `INVALID_TYPE_ID` — аргумента/наблюдения нет. Тип НЕ хранится:
/// владелец факта — узел, повторный вызов проекции дешевле сохранённой копии (R1/R39).
[[nodiscard]] TypeId argumentTypeAt(const CallExpr& call, std::size_t position);

/// Узел параметра объявления по позиции; nullptr — позиции нет либо это не `ArgNode`.
[[nodiscard]] const ArgNode* parameterAt(const FuncDecl& fn, std::size_t index) noexcept;

/// В теле функции есть C++-вставка (`{% ... %}`): имена внутри неё кодоген преобразует в C++-текст
/// без участия стадии, поэтому использование параметров из вставки ненаблюдаемо.
[[nodiscard]] bool bodyHasCppEmbed(const FuncDecl& body);

} // namespace trust::optimize