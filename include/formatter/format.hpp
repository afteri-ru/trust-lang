#pragma once

#include "driver/project_config.hpp"

#include <string>
#include <string_view>

namespace trust {
class Parser;
}

namespace trust::formatter {

/// Результат форматирования.
struct FormatResult {
    bool ok = false;   ///< успех (в т.ч. лексический успех; семантика не проверяется)
    std::string text;  ///< отформатированный текст (валиден при ok)
    std::string error; ///< текст ошибки (непусто при !ok)
};

/// Форматирует исходный текст Trust.
/// sourceName — имя источника (для лексера/диагностики, например "@input" или путь файла).
/// parser — парсер, в контексте которого уже загружен DSL. Форматтер подписывается на
///          Macro::on_macro_kind, прогоняет parser.ParseWithSource (макросы DSL/source/module
///          регистрируются, классификация собирается in-stream по позиции), затем делает свой
///          сырой проход для раскладки (токены + комментарии).
/// Возвращает отформатированный текст. При лексической ошибке возвращает ok=false.
FormatResult format(std::string_view source, const std::string& sourceName, const config::FormatOptions& opts, Parser& parser);

/// Форматирует файл по пути. При неудаче чтения/лексики возвращает ok=false и error.
FormatResult formatFile(const std::string& path, const config::FormatOptions& opts = {});

} // namespace trust::formatter

