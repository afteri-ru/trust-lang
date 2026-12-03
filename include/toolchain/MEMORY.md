# MEMORY.md

> scope: include/toolchain (public API)
> role: persistent-memory
> last_reviewed: 2026-11-22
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
- **⚠ ccache-обёртка генерируемой C++:** при наличии `ccache` в PATH make получает
  `CXX='ccache <compiler>'` (кавычки обязательны — значение one word). Отключить —
  `TRUST_TOOLCHAIN_CCACHE=0`.
- **⚠ Link plan demand-driven:** извлечение пакета само link-опций не добавляет; правила и ошибки —
  контракт `package`; `kind=toolchain` ищется `locateToolchainLibrary`, `system` → `-l<name>`.
- **⚠ Стандарт целевого C++ — из контракта, не из шаблона:** `BuildRequest::cppStandard` (из
  `TargetContract::targetInfo()`) эмитится `composeBuildConf` в `build.conf`; единственный источник
  значения — `target::kDefaultCppStandard`.
- **Зависимости компонента:** `package`, `driver` (`PipelineOpts`), `utils`; НЕ `semantic`/`transpiler`/
  `ir`/`pipeline` — иначе LLVM-бэкенд тянул бы C++-компилятор.

## Decisions

- `PipelineOpts` берётся из `driver` (нейтральная модель опций), а не из оркестратора.

## Relations

- `package`, `driver`, `utils`, `target` (стандарт/контракт), `location`; вызывающий — `builddriver`
  (`compileProgram`, точка входа `src/trustc.cpp`), C++-стадия. `pipeline` от `toolchain` НЕ зависит
  (E20/R34, `_forbidden_edges`). Детали — `build/MEMORY.md`, `runtime/MEMORY.md`.
