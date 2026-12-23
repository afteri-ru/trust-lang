# MEMORY.md

> scope: include/builddriver
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Драйвер сборки/запуска: `compileProgram(Pipeline&, const PipelineOpts&, MapperFile)` — оркестрация
поверх артефактов `pipeline`. Слой НИЖЕ `pipeline`/`toolchain` (линкует оба), тем самым `pipeline`
не зависит от `toolchain` ([toolchain.outside-pipeline]/[component.acyclic-graph]) и графа-цикла нет.

## Facts and invariants

- **⚠ Входы сборки вычисляются ОДИН раз:** `Pipeline::runCppToFile` + `generateModuleOutputs` дают
  `.cppt`/`.hpp`/`cpptPaths`; `toolchain::writeBuildFiles`/`compileAndLink` принимают `BuildRequest`
  (см. `toolchain/MEMORY.md`).
- **⚠ Кеш `--run` валидируется по ELF-секции** (`.debug_trust_hash`) через `toolchain::runCacheValid`;
  формат записи — `utils/build_record.hpp` (владелец формата), строку опций даёт `driver::codegenArgsRecord`.
- **⚠ Entry-имя — единственная формула** `moduleEntryIdent(Pipeline::moduleLogicalName(mainIdx))`.
- **⚠ Запуск готовой программы готовит окружение** (`toolchain::prepareRunEnvironment` до
  `runExecutable`): путь загрузчика должен быть выставлен и на кеш-пути `--run`, где компиляции нет.
- **⚠ Диагностики C++-компилятора маппятся на `.src` в ЭТОМ слое (P3-3):** `compileProgram` запрашивает
  у компилятора структурированные диагностики: GCC — JSON (`compilerSupportsJsonDiagnostics` →
  `-fdiagnostics-format=json`), clang — SARIF (`compilerSupportsSarifDiagnostics` →
  `-fdiagnostics-format=sarif -Wno-sarif-format-unstable`); `compileAndLink` вызывается с
  `printRawOutput=false`. `build/build/cpp_diagnostics` РАЗБИРАЕТ их (`parseCppDiagnosticsJson` /
  `parseCppDiagnosticsSarif`, nlohmann) — чистая зона без рендеринга; `compileProgram` ремапит позицию
  `.cppt`→`.src` через `sourcemap` (`SourceMapReader` из `.mapt`, `mappingAt`). Владелец cpp↔src —
  `sourcemap`; второй карты нет ([fact.owner]). **⚠ Карта хранит только имена/маппинги → обязателен
  `readFilesFromDisk` ДВУМЯ базами** (`.cppt` — каталог сборки, `.src` — CWD), иначе `calc_line_offset`
  возвращает 1 и ремап теряется. **⚠ Столбцы clang (SARIF) — кодовые точки UTF-8**, а не байты
  (`column_in_code_points`) → пересчёт `codepointColumnToByte` через `SourceMapReader::sourceLine`.
  Компилятор без JSON/SARIF и не-JSON/SARIF вывод (линковка/шум make) — сырой текст без парсинга;
  пустой разбор тоже даёт сырой вывод. Цепочка инстанцирования шаблонов (`children`, сообщения со
  `instantiation`) добавляет note «усилить контроль типов».

## Decisions

- Оркестрация сборки/запуска живёт в этом нижестоящем компоненте (не в `pipeline`): размещение в `driver`
  дало бы цикл `driver → pipeline → driver` ([component.acyclic-graph]).

## Relations

- `pipeline` (артефакты), `toolchain` (build/link/run cache), `driver` (опции), `package`, `session`,
  `location`, `utils`. Точка входа CLI — `src/trustc.cpp`.
