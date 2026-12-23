#pragma once

// Зона «диагностика представления»: точки эмиссии. Уровень и его словарь — `level.hpp`;
// причина не хранится в факте — сообщается сразу в зоне, где установлена ([write-point-check]).
// Текст нейтрален к целевому языку: C++-форма набора (`std::variant<...>`) принадлежит транспилятору,
// диагностика её не дублирует. `trust::Any` — имя рантайм-носителя (общее для бэкендов).
// Реализация — `report.cpp`: интерфейсы зон не тянут `diag`/`<format>`.

#include "location/location.hpp"
#include "optimize/analysis/level.hpp"

#include <string_view>

namespace trust {

class DiagnosticEngine;
class Options;

} // namespace trust

namespace trust::optimize {

/// Аудит «представление шире concrete» без политики: применяется, когда решение стадия принять
/// не может (жёсткое ограничение) либо наблюдений нет. Порог `arg-type-limit` к таким случаям НЕ
/// применяется ([write-point-check]: политика — только к решениям стадии). `Concrete` — сообщать нечего.
void reportWidenAudit(DiagnosticEngine& diag, const Options& options, MapperRange range, ReprLevel level, std::string_view why);

/// ЕДИНАЯ точка сообщения о решении: audit `arg-type-widen` + политика `arg-type-limit`
/// (порог превышен). `Concrete` — сообщать нечего. Возвращает факт превышения порога, чтобы
/// вызывающий не переоценивал `exceeds` повторно.
[[nodiscard]] bool reportRepresentation(DiagnosticEngine& diag, const Options& options, MapperRange range, ReprLimit limit, ReprLevel level,
                                        std::string_view why);

/// Причина `arg-wide-arg` в точке аргумента (вызывается только при превышении порога).
void reportWideArgument(DiagnosticEngine& diag, const Options& options, MapperRange range, std::string_view argumentTypeName);

} // namespace trust::optimize