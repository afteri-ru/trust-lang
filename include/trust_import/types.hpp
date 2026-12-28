// Отображение C++-типов в trust-типы. Единственный владелец правила отображения: второй таблицы
// нет ([fact.owner]). Невыразимый тип — отсутствие результата; вызывающий формирует диагностику и пропускает
// сущность (тихий fallback запрещён).
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace trust_import {

/// Отображение C++-типа. `explicitPointer` отличает уже оформленный указатель (`@[reftype(ptr)@]`)
/// от простого имени типа: строка результата уже содержит атрибут.
[[nodiscard]] std::optional<std::string> trustTypeOf(std::string_view cpp_type);

/// Тип параметра: ссылка выражается видом `ref`, указатель — `ptr`.
[[nodiscard]] std::optional<std::string> trustParamTypeOf(std::string_view cpp_type);

/// Тип члена (поле класса): тот же указатель, что и для параметра.
[[nodiscard]] std::optional<std::string> trustFieldTypeOf(std::string_view cpp_type);

} // namespace trust_import