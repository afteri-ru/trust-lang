#pragma once

// Разбор вывода C++-компилятора в JSON-формате (`-fdiagnostics-format=json`, GCC ≥14) в
// структурированные диагностики — вход маппинга C++→`.src` (P3-3). Зона НЕ рендерит и НЕ печатает:
// только преобразование JSON-потока компилятора в записи. Позиция привязана к сгенерированному
// `.cppt`; перевод в `.src` — отдельным шагом через `sourcemap` (владелец cpp↔src).

#include "diag/severity.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Одна разобранная диагностика C++-компилятора: позиция в сгенерированном файле + текст.
struct CppDiagnostic {
    std::string file;                   ///< путь файла как сообщил компилятор (может быть относительным)
    std::uint32_t line{0};              ///< 1-based
    std::uint32_t column{0};            ///< 1-based (байтовый столбец либо кодовые точки — см. флаг)
    Severity severity{Severity::Error}; ///< уровень из вывода компилятора
    std::string message;                ///< текст сообщения
    std::string option;                 ///< gcc-поле "option" / clang ruleId — подсказка пользователю
    /// Столбец задан в кодовых точках UTF-8 (clang SARIF) и требует пересчёта в байтовый;
    /// false — столбец уже байтовый (gcc JSON `byte-column`).
    bool column_in_code_points{false};
    std::vector<CppDiagnostic> children; ///< вложенные note-кадры (цепочка инстанцирования и т.п.)
};

/// Разбор вывода компилятора в JSON-формате. Возвращает диагностики из верхнеуровневых JSON-массивов
/// потока; посторонний текст (строки make) игнорируется. Пустой результат — не-JSON вывод.
[[nodiscard]] std::vector<CppDiagnostic> parseCppDiagnosticsJson(std::string_view compilerOutput);

/// Разбор вывода компилятора в SARIF 2.1.0 (`-fdiagnostics-format=sarif`, clang). Читает
/// `runs[0].results[]` (level/message/ruleId) и позицию `locations[0].physicalLocation` (файл из
/// `artifactLocation`, строку/столбец из `region`). Столбцы clang — кодовые точки UTF-8
/// (`column_in_code_points=true`). Пустой результат — не-SARIF вывод.
[[nodiscard]] std::vector<CppDiagnostic> parseCppDiagnosticsSarif(std::string_view compilerOutput);

} // namespace trust
