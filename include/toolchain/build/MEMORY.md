# MEMORY.md

> scope: include/toolchain/build (+ src/toolchain/build)
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

Входы сборки (`BuildRequest`/`BuildInputs`), build.conf (`composeBuildConf`), флаги линковки
(`composeLinkFlags` — для `--print-link-flags`), build-файлы (Makefile/`_main.cppt`/LICENSE) и запуск make
(`compileAndLink`). Кеш `--run` читает `cache/`.

## Facts and invariants

- **⚠ Входы вычисляются ОДИН раз** (`prepareBuildInputs` → `BuildInputs`): заголовки, LinkPlan,
  stdlib/packages-каталоги. `writeBuildFiles` вызывает её сам и заполняет переданный `BuildInputs`.
- **⚠ build.conf детерминирован в пределах суток:** дата — `utils::currentDate()`, не время
  (иначе повторная сборка неизменного кода меняет байты и ломает ccache/детерминизм).
- **⚠ Стандарт C++ — только из контракта:** `BuildRequest::cppStandard` (из `TargetContract`);
  шаблон Makefile `-std` НЕ содержит.
- **⚠ Линковка demand-driven:** `LinkPlan` строится из `[[link.headers]]` реально использованных
  заголовков и `@[link(...)]`; `requires` транзитивен, цикл обрывается посещённым множеством;
  логическое имя без провайдера — системная `-l<name>`.
- **⚠ stdlib материализуется в `<build>/stdlib`** (маркер `.trust-archive-md5`), provider-пакеты —
  в `<build>/packages/<stem>-<md5[0..12]>`; package-relative пути в build.conf относительны сборки.
- **⚠ Артефакты stdlib-модулей — в подкаталоге `<build>/builtin`, а `#include` — по базовому имени:**
  поэтому `SRC_MODULES` содержит ОТНОСИТЕЛЬНЫЙ каталога сборки путь (`builtin/x.cppt`, не basename),
  а `BuildRequest::moduleArtifactSubdir` (ставит `builddriver`) добавляет каталог в `-I`. Абсолютные
  пути в переносимый build.conf не запекаются.
- **⚠ Рантайм-заголовки вкомпилированы ELF-секциями в trust-runtime** и извлекаются
  `utils::readSectionFromLibrary` (владелец ELF-разбора — `utils`); пакетные заголовки не
  извлекаются, а обязаны существовать в распакованных пакетах.
- **⚠ `_main.cppt` — только многофайловый executable:** в `-fsingle-file` main-обёртка уже
  встроена транспилятором, `SRC_MAIN` в build.conf не появляется.
- **⚠ main-обёртка — ЕДИНЫЙ `buildEntryMainSource` для обоих режимов:** выделяет системные опции
  `--trust:` (в т.ч. `--trust:tensor-device=cpu|cuda[:N]` → `TRUST_TENSOR_DEVICE`) ДО аргументов программы
  (entry с параметрами — через `parseArgs`+`applySystemOptions`; entry без параметров — скан argv) и
  оборачивает вызов entry в `try/catch`: runtime-исключение печатается в stderr, код возврата 1 (без SIGABRT).
- **⚠ `-ltrust-runtime` резолвится симлинком `libtrust-runtime.*`** во временном каталоге +
  `LIBRARY_PATH`; временный каталог не попадает в build-каталог/архив. Для `--shared-lib`/
  `--link-runtime shared` симлинк указывает на PIC `trust-runtime.so`, иначе `.so` падает на relocation.
- **⚠ `-I<dir>` — это и include-путь C++-сборки:** `BuildRequest::includeDirs` (из `opts.module_paths`)
  добавляется в `CXXFLAGS` `build.conf` путём, ОТНОСИТЕЛЬНЫМ каталога сборки (легаси-заголовки).
  Внешние манифесты/`--print-link-flags` резолвят toolchain-библиотеки в конкретный файл
  (`externalLinkLibs`), а не `-l<name>` — иначе `-ltrust-runtime` не находится у потребителя.
- **⚠ Окружение запуска = `prepareRunEnvironment()`** (LD_LIBRARY_PATH для toolchain-библиотек):
  вызывается ПЕРЕД запуском сгенерированной программы, в т.ч. на кеш-пути `--run`, где
  `compileAndLink` (и его подготовка окружения) пропускается; владелец каталогов — `runtime/`.

## Decisions

- `kMakefileBuild` — шаблон Makefile (генерируется `cmake/generate_files.cmake` в
  `_build/include/toolchain/makefile_build.hpp`); политика флагов — build.conf.

## Relations

- `pipeline` (артефакты, пути, target-контракт), `package` (манифест/распаковка), `utils`
  (ELF/hash/время), `driver` (опции), `builddriver` (единственный вызывающий).