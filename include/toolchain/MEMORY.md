# MEMORY.md

> scope: include/toolchain (public API)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Слой C++-сборки (не оркестратор) и чтения кеша `--run`: `build/` (`BuildRequest`/`BuildInputs`,
`buildEntryMainSource`, `prepareBuildInputs`, `composeBuildConf`, `writeBuildFiles`, `compileAndLink`,
`LinkPlan`/`resolveLinkPlan`), `cache/` (`runCacheValid`), `runtime/` (поиск `trust-runtime` и
toolchain-библиотек). Публичный API — `toolchain/build.hpp`/`cache.hpp`.

## Facts and invariants

- **⚠ Входы сборки вычисляются ОДИН раз** (`prepareBuildInputs` → `BuildInputs`); `composeBuildConf` —
  чистая функция; `writeBuildFiles`/`compileAndLink` принимают `BuildRequest`.
- **⚠ Кеш `--run` считается по записи, а не по исходникам:** версия + `@opts` + `@deps` (замыкание:
  архив `stdlib`, provider-пакеты, явный `--dsl`) + `файл\tmd5`; пути ОТНОСИТЕЛЬНЫЕ CWD, поэтому бинарник
  из другого каталога кеш не получает (главный файл обязан совпасть). Формат записи —
  `utils/build_record.hpp` (владелец), строка опций — `driver/codegenArgsRecord`; `toolchain` только
  читает (`runCacheValid`), пишет кодоген в шапке `.cppt`.
- **⚠ Link plan demand-driven:** извлечение пакета само link-опций не добавляет; правила и ошибки —
  контракт `package`; `kind=toolchain` ищется `locateToolchainLibrary`, `system` → `-l<name>`.
- **⚠ Стандарт целевого C++ — из контракта, не из шаблона:** `BuildRequest::cppStandard` (из
  `TargetContract::targetInfo()`) эмитится `composeBuildConf` в `build.conf`; единственный источник
  значения — `target::kDefaultCppStandard`.
- **Зависимости компонента:** `package`, `driver` (`PipelineOpts`), `utils`; НЕ `semantic`/`transpiler`/
  `ir`/`pipeline` — иначе LLVM-бэкенд тянул бы C++-компилятор.

- **Тестовая лента (toolchain):** тесты, компилирующие реальный C++ через `builddriver`, проверяют
  компиляцию как **тяжёлую фазу** (compile+link+run, гейт `%run-if-full`, `TRUST_LIT_FULL`); лёгкая
  `--emit-cpp`+`%FileCheck` кодоген-часть выполняется всегда.

## Decisions

- `PipelineOpts` берётся из `driver` (нейтральная модель опций), а не из оркестратора.

## Relations

- `package`, `driver`, `utils`, `target` (стандарт/контракт), `location`; вызывающий — `builddriver`
  (`compileProgram`, точка входа `src/trustc.cpp`), C++-стадия. `pipeline` от `toolchain` НЕ зависит
  (запрещённые/недостающие рёбра — ошибка компиляции, см. `cmake/header_view.cmake`). Детали — `build/MEMORY.md`, `runtime/MEMORY.md`.
