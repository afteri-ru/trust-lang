# MEMORY.md

> scope: cmake
> role: persistent-memory
> last_reviewed: 2026-11-23
> review_period: 30

## Architecture

`cmake/` — build-хелперы, НЕ компоненты: `version`, `package` (+`trust_artifact_target`), `generate_*`,
`component`+`component_manifest`+`internal_dirs`, `dependencies`, `release_checks`/`clean_tree`, `test`,
`run_examples`, PCH (`torch_pch`), политика параллелизма (`parallelism`+`build_jobs`+`trust-build.sh.in`),
рантайм-цели (`runtime_targets`) и структурные гейты среды сборки
(`check_public_api`/`check_internal_boundary`/`check_component_deps`/`check_subdir_layout` +
`guard_common`/`guard_register`). Зоны корневого сценария: `compiler_flags` (глобальные флаги и
include-цели), `project_options` (опции/режимы/целевая матрица), `build_wrapper` (обёртка сборки и
сводка), `component`-манифесты через `components`, тесты/гейты через `testing`.

## Facts and invariants

- **⚠ Параллелизм — одна политика** (`parallelism.cmake`): `jobs = clamp(budget/1100 MiB, 1, cores)`,
  `budget = min(MemAvailable, cgroup-запас, TOTAL)`; RESERVE (3000 MiB) — только без MemAvailable.
  trust-build.sh пересчитывает при каждой сборке, `flock` ПОСЛЕ захвата; `trust-build-jobs.txt` пишут и
  сборка, и `--jobs` (не единственный писатель).
- **⚠ Файлы статуса сборки — ОДИН каталог** (`STATUS_DIR` = подкаталог каталога сборки, override
  `TRUST_BUILD_STATUS_DIR`): именованный сеанс `<name>` задаёт `<name>.{pid,status,log}`; дерево проекта и /tmp не сорятся.
- **Тест. параллелизм ОТДЕЛЬНО** (`trust_compute_test_jobs`, от БЮДЖЕТА ПАМЯТИ сборки НЕ зависит; от числа
  ЯДЕР зависит — `ctest -j` по умолчанию = ядра, `TRUST_TEST_JOBS` переопределяет);
  unit-шарды — TRUST_UNIT_SHARDS, examples — bash.
- **⚠ ccache — сгенерированный wrapper** (`_build/ccache-wrapper.sh`): `set(ENV{CCACHE_*})` при configure не
  доживает до сборки; кэш `<root>/.cache/ccache`; `torch_pch` — без обёртки; link — pass-through;
  детекция — `cmake/ccache.cmake` (+ script-probe `ccache_probe.cmake` для теста), отсутствие ccache при
  `TRUST_USE_CCACHE=ON` — WARNING (не ошибка: сборка продолжается без кэша).
- **⚠ Per-test пределы времени/памяти (НЕ бюджет)** (`cmake/test.cmake`): `trust_add_test_suite` оборачивает
  команду в `cmake/test_guard.sh` — `timeout --kill-after` + RLIMIT_AS (`prlimit --as`,
  `TRUST_TEST_MEMORY_LIMIT_MIB`); число параллельных тестов/воркеров от памяти и ядер НЕ выводится.
- **⚠ `torch_pch` только при `WITH_TORCH=ON`** (`-fno-modules`, `-fPIC`): libtorch несовместим с модулями,
  clang отвергает смешивание PCH/TU с разным PIC. Проектные TU — из явных `#include`.
- **⚠ Корневой `CMakeLists.txt` — только последовательность `include(...)`:** зоны ответственности
  (`compiler_flags`, `project_options`, `build_wrapper`, `components`, `testing`) живут в `cmake/`;
  порядок includes — контракт (version → dependencies → flags → options → helpers → wrapper → components → tests).
- **⚠ Подавление предупреждений не публикуется:** `PUBLIC_COMPILE_OPTIONS` с `-Wno-error*` запрещён
  (GN `public_configs` vs `configs`); генерируемый код warning-clean в точке генерации.
- **⚠ Мёртвых C++-модулей нет:** `include/*.cppm` запрещены/объявляются; PCM-пайплайны не поддерживаются —
  модули вводятся только штатным CMake-механизмом при реальном потребителе.
- **⚠ Манифест объявляется ОДИН раз — `trust_component(...)`**, разбирается `trust_manifest_parse`. Ловушки:
  file(READ)+резать комменты (file(STRINGS) рвёт кириллицу); в MATCHES нет `[[:space:]]`.
- **⚠ Подкаталоги — классификация `internal_dirs.cmake`** (longest-prefix по `PUBLIC_DIRS`/`INTERNAL_DIRS`;
  рекурсивны; `INCLUDE_PUBLIC` на корень запрещён). `subdir_layout_guard`: нет TU в корне `src/<c>/`, кроме
  компонентов, объявленных одно-TU в `_root_tu_by_design` (намерение, не размер); allowlist долгов не ведётся
  (исключения не допускаются). Корень `include/<c>/` — публичный интерфейс и общая архитектура (README обязателен), детали
  реализации — в internal-подкаталогах (README там не требуется).
- **⚠ В системе сборки — только проверки среды сборки** (AGENTS.md §16): `public_api_guard`,
  `internal_boundary_guard`, `component_deps_guard`, `subdir_layout_guard`, `component_kind_guard`.
  Обвязка — `guard_common.cmake`
  (`guard_components()`/`guard_include_edges()`; begin/end/violation — МАКРОСЫ). **⚠ `component_deps_guard`**:
  include-граф ↔ `target_link_libraries`, провайдер include-корня — компонент с заголовками, отклонения —
  `_known_exceptions`. Проверок архитектурных требований в сборке нет (AGENTS.md §16).
- **⚠ Все тесты — `trust_add_test_suite`** (TIMEOUT обязателен), структурные гейты — `trust_add_guard`.
  Прямой `add_test` запрещён. Исключение — lit: не ctest-тест, а нативная цель `lit_tests`
  (живой вывод lit; ctest его stdout не отдаёт).
- **⚠ `run_tests` НЕ запускать внутри фоновой сессии** (`--background`): обёртка выставляет
  `TRUST_BUILD_INNER=1`, переменная наследуется `ctest`, и самомтест обёртки получает от `--help` справку
  `cmake --build` → ложный FAIL `--help does not document named sessions`. Тесты — только форграунд
  (`timeout 900 _build/trust-build.sh --target run_tests`); фоном — сборка.
- **⚠ Сгенерированные входы компонента помечаются `GENERATED` ДО `trust_component`:** манифест не
  требует их существования на configure (bison/flex появляются на build-этапе). Разбор блока манифеста
  ищет ПЕРВЫЙ `"\n)"` в файле, поэтому property-блок перед манифестом обязан закрываться в той же
  строке (`PROPERTIES GENERATED TRUE)`), иначе конец манифеста определяется неверно.
- **⚠ `trust_artifact_target`** — единственная регистрация `package`/`deb`/`vsix` (clean-tree pre-check); тесты
  артефактов проект не пересобирают.

## Decisions

- Build-хелперы и гейты — в `cmake/`; `include/*` — только компоненты, `src/<component>/` — их TU.
- `PROJECT_INCLUDE_DIR`/`TRUST_SRC_DIR` — пути проекта; встроенные переменные CMake не переопределяются.
- Компоненты подключаются автообнаружением (`include/*/CMakeLists.txt`): порядок алфавитный, исключения —
  `trust` (первым) и пакеты `stdlib/*`.

## Relations

- `include/runtime` (`tensor_cpu`) — потребитель `torch_pch`; `test/guards` — фикстуры гейтов;
  корневой `CMakeLists.txt` — единственная точка подключения модулей.
