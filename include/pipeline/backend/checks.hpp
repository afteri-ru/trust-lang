// Пост-проверки AST в конвейере (признак обработки атрибутов).
#pragma once

#include "ast/ast_nodes.hpp"

#include <vector>

namespace trust {

struct RunServices;

/// Проверяет, что у каждого атрибута установлен признак обработки анализатором или
/// кодогенератором; иначе выдаёт -Wunhandled-attr на severity из опций.
void reportUnhandledAttributes(const RunServices& services, const std::vector<AstNodePtr>& roots);

/// Проверяет операнды возбуждения (`%| x |%`) и пустую неименованную передачу:
///   - если тип операнда `throw` — не исключение (не `:Error`/`:std::exception` и не их наследник),
///     выдаёт `-Wthrow-not-exception` (значение бросается КАК ЕСТЬ — dynamic type не сохранится,
///     `catch(e:MyErr)` не сработает);
///   - если неименованная передача не несёт значения (`%| _ |%`), выдаёт `-Wempty-throw`
///     (возбуждение без значения невыразимо; для проброса — `%|%`).
/// Severity каждой — из опций.
void reportThrowNotException(const RunServices& services, const std::vector<AstNodePtr>& roots);

} // namespace trust
