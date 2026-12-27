// Отображение имён: C++-квалифицированное имя -> trust-имя. Единственное правило проекта —
// trust-имя совпадает с C++-именем, иначе нативный класс превращается в номинальную обёртку
// (проверено: `Cls ::= %ns::Cls {...}` даёт обёртку, а `ns::Cls ::= %ns::Cls {...}` — чистый импорт).
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace trust_import {

/// Сегменты пространств имён C++-имени: `a::b::C` -> {"a","b","C"}.
[[nodiscard]] std::vector<std::string> splitQualifiedName(std::string_view qualified_name);

/// Последний сегмент квалифицированного имени.
[[nodiscard]] std::string shortName(std::string_view qualified_name);

/// Имя сущности, пригодное для вывода в TrustLang: непустое и без зарезервированных префиксов
/// (`__`, `_` + заглавная буква) — такие имена в C++ зарезервированы и импорту не подлежат.
[[nodiscard]] bool isImportableName(std::string_view trust_name);

/// Логический путь модуля по пути заголовка: `mylib.hpp` -> `trust_mylib`.
[[nodiscard]] std::string modulePathForHeader(std::string_view header_path);

/// Заголовок модуля TrustLang (`\trust_mylib;` — с ведущей обратной косой).
[[nodiscard]] std::string moduleHeaderLine(std::string_view module_path);

} // namespace trust_import