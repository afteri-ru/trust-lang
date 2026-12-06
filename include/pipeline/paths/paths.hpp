// Расчёт путей build-каталога и генерируемого .cppt. Без зависимости от оркестратора.
#pragma once

#include "driver/options.hpp"

#include <cstddef>
#include <filesystem>
#include <string_view>

namespace trust {

/// build_dir = temp_dir (если задан) или <каталог исходника>/.trust/<stem>
/// (для --run — <cwd>/.trust/<stem>).
std::filesystem::path computeBuildDir(const PipelineOpts& opts);

/// cppt_path = build_dir / <input_stem>.cppt — агрегированный `.cppt` ПАКЕТА программы
/// (main + пользовательские модули): один TU на пакет.
std::filesystem::path computeCpptPath(const PipelineOpts& opts);

/// Путь агрегированного `.cppt` ПАКЕТА stdlib (все stdlib-модули, один TU): `build_dir/stdlib.cppt`.
std::filesystem::path computeStdlibCpptPath(const PipelineOpts& opts);

/// Путь агрегированного ЗАГОЛОВКА пакета stdlib (объединённые интерфейсы stdlib-модулей):
/// `build_dir/stdlib.hppt`.
std::filesystem::path computeStdlibHpptPath(const PipelineOpts& opts);

/// Путь публичного заголовка ГЛАВНОГО (неимпортируемого root) модуля, он же ЗАГОЛОВОК ПАКЕТА
/// программы (объединённые интерфейсы main + пользовательских модулей): `build_dir / <enc>.hppt`,
/// где `<enc>` — кодированное имя модуля-корня (`<stem>`). Допускает headerless root.
std::filesystem::path rootModuleHeaderPath(const std::filesystem::path& buildDir, std::string_view logicalName);

} // namespace trust
