# MEMORY.md

> scope: include/toolchain/build (+ src/toolchain/build)
> role: persistent-memory
> last_reviewed: 2026-11-23
> review_period: 30

## Architecture

Входы сборки (`BuildRequest`/`BuildInputs`), build.conf (`composeBuildConf`), build-файлы
(Makefile/`_main.cppt`/LICENSE) и запуск make (`compileAndLink`). Кеш `--run` читает `cache/`.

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
- **⚠ Рантайм-заголовки вкомпилированы ELF-секциями в trust-runtime** и извлекаются
  `utils::readSectionFromLibrary` (владелец ELF-разбора — `utils`); пакетные заголовки не
  извлекаются, а обязаны существовать в распакованных пакетах.
- **⚠ `_main.cppt` — только многофайловый executable:** в `-fsingle-file` main-обёртка уже
  встроена транспилятором, `SRC_MAIN` в build.conf не появляется.
- **⚠ `-ltrust-runtime` резолвится симлинком `libtrust-runtime.*`** во временном каталоге +
  `LIBRARY_PATH`; временный каталог не попадает в build-каталог/архив.
- **⚠ Окружение запуска = `prepareRunEnvironment()`** (LD_LIBRARY_PATH для toolchain-библиотек):
  вызывается ПЕРЕД запуском сгенерированной программы, в т.ч. на кеш-пути `--run`, где
  `compileAndLink` (и его подготовка окружения) пропускается; владелец каталогов — `runtime/`.

## Decisions

- `kMakefileBuild` — шаблон Makefile (генерируется `cmake/generate_files.cmake` в
  `_build/include/toolchain/makefile_build.hpp`); политика флагов — build.conf.

## Relations

- `pipeline` (артефакты, пути, target-контракт), `package` (манифест/распаковка), `utils`
  (ELF/hash/время), `driver` (опции), `builddriver` (единственный вызывающий).