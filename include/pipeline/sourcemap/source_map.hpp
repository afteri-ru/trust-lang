// Сохранение сгенерированного .cppt, копия LICENSE и встраивание source-map + записи кеша --run в ELF-секции.
#pragma once

#include "location/location.hpp"

#include <filesystem>
#include <string>

namespace trust {

struct RunServices;

/// Сохранение .cppt + .mapt рядом + встраивание карты байтовым массивом.
/// embed_source_map=false (по умолчанию) — не встраивать карту в C++-файл
/// (сам файл `.mapt` записывается ВСЕГДА). Управляется флагом `-fsourcemap`/`-fno-sourcemap`;
/// embedded-карта нужна внешним потребителям (например trust-dap), LSP работает с картой в памяти.
/// program_record — запись кеша --run (первая строка ВСЕГДА версия компилятора). Эмитится в
/// ELF-секцию `.debug_trust_hash` ТОЛЬКО для главного файла (непустая запись); модульные
/// единицы передают пустую строку.
/// trust_options — строка фактически заданных codegen-опций (пишется в шапку `.cppt` как
/// `// trust-options: ...`, если непустая; для трассируемости, кеш не затрагивает).
/// write_src_map=false — НЕ писать отдельный `.mapt` (заголовок root-модуля делит stem с
/// главным `.cppt`, поэтому его `.mapt` перезаписал бы карту главного модуля; сама карта
/// заголовка пуста — маппинг подавлен).
bool saveCppAndEmbedSourceMap(const RunServices& services, MapperFile cpp_idx, const std::filesystem::path& cppt_path, bool verbose,
                              const std::string& program_record = {}, bool embed_source_map = false, const std::string& trust_options = {},
                              bool write_src_map = true);

} // namespace trust
