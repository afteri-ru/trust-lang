// Форматирование времени — единая точка для шапок артефактов и предопределённых макросов.
#pragma once

#include <ctime>
#include <string>
#include <string_view>

namespace trust::utils {

/// Время `timestamp` в локальной зоне по формату `strftime`. Размер буфера подбирается по факту;
/// формат, не поместившийся в предел, — FAULT (обрезанная строка не является результатом).
[[nodiscard]] std::string formatTimestamp(std::time_t timestamp, std::string_view format);

/// Текущая дата ("%Y-%m-%d") — стабильная в пределах суток шапка генерируемых файлов
/// (иначе повторные сборки неизменного кода теряли бы ccache-кэш и байт-детерминизм артефактов).
[[nodiscard]] std::string currentDate();

/// Единая строка-шапка генерируемого артефакта: проект, версия компилятора (build-id) и дата.
/// Единственный владелец формата шапки (используется `.cppt` и заголовком модуля `.hppt`, P-9).
[[nodiscard]] std::string generatedFileBanner(std::string_view version);

/// Шапка сгенерированного C++-файла: баннер, строка `// trust-options: <options>` (только при
/// непустой записи опций) и завершающая пустая строка. Единственный владелец формата (`.cppt`/`.hppt`).
[[nodiscard]] std::string generatedCppPreamble(std::string_view version, std::string_view optionsRecord);

} // namespace trust::utils
