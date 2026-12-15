# MEMORY.md

> scope: cmake
> role: persistent-memory
> last_reviewed: 2026-12-15
> review_period: 30

## Architecture

`cmake/` — build-хелперы, НЕ компоненты: `version`, `package` (+`trust_artifact_target`), `generate_*`,
`component`+`component_manifest`+`internal_dirs`, `dependencies`, `vendor_deps`+`fetch_archive` (CMake-fetch
тяжёлых вендоренных зависимостей: libtorch-варианты/stdexec), `release_checks`/`clean_tree`, `test`,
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
- **⚠ `torch_pch` строится всегда** (`-fno-modules`, `-fPIC`): libtorch несовместим с модулями,
  clang отвергает смешивание PCH/TU с разным PIC. Проектные TU — из явных `#include`.
- **⚠ Компилятор torch-агностичен; тензор = loader `libtrust_tensor.so` + сменные backend-плагины:** отдельного
  флага сборки нет. Набор torch-вариантов И их runtime-фактов владеет ЕДИНАЯ in-code X-macro таблица
  `include/runtime/backends/tensor_backend_variants.def` (её читают и сборка — `cmake/vendor_deps.cmake` /
  `TRUST_TORCH_VARIANTS` — и рантайм); версии — отдельные `TRUST_TORCH_VERSION`/`TRUST_STDEXEC_VERSION`. Архивы
  скачиваются и распаковываются ПРИ КОНФИГУРИРОВАНИИ (`execute_process` → `cmake/fetch_archive.cmake`) в
  `contrib/libtorch-<suffix>` (git-ignored; распаковка со strip верхнего `libtorch/`). `runtime_targets.cmake`: цель `tensor` (loader)
  НЕ линкует torch; плагины `tensor_torch_<suffix>` собираются по каждому объявленному варианту и линкуют
  СВОЙ libtorch. Артефакты: `libtrust_tensor.so.<TRUST_VERSION_MAJOR>` (loader) +
  `libtrust_tensor_torch_<suffix>.so.<TRUST_TENSOR_BACKEND_ABI_MAJOR>` (variant в базовом имени, версия
  плагинного ABI в SONAME — ОТДЕЛЬНАЯ от версии компилятора/R48). **Runtime-факты плагина (vendor/family/
  driver_min/runtime libtorch preload) берутся из ЕДИНОЙ таблицы** (`describe_backend`,
  `tensor_backend_select.hpp`) — ТИПИЗИРОВАННЫЕ поля (family + `driver_min`), не разбор имени; до dlopen.
  **GPU-плагин объявляет ТОЛЬКО GPU-device** (`cuda`/`roc`, БЕЗ `cpu`): он
  хард-линкует GPU-рантайм и на CPU-only машине не грузится; `cpu` — отдельный плагин (fallback). Сборка
  НЕ эмитит дескрипторов и не выбирает по приоритетам. При УПАКОВКЕ (`make_package`/`make_deb`) loader идёт
  в `lib`, плагины — в `<prefix>/share/trust/tensor-backends`. Рантайм-поиск libtorch: loader предзагружает
  runtime-libs (RTLD_GLOBAL) из каталогов `TRUST_TENSOR_PATH` + стандартных путей ДО `dlopen`; dev-путь в
  релиз НЕ зашивается (build RPATH — относительный `$ORIGIN` к fetched-дереву, install — `$ORIGIN`).
  `capabilities` artifact'а НЕ объявляются (`resolveLinkPlan`: kind="toolchain" доступен ⟺ найден
  `libtrust_tensor.so`).
- **⚠ `dependencies` объявляет `trust_stdexec` (INTERFACE, SYSTEM):** std::execution (P2300) reference
  implementation NVIDIA/stdexec, вендоренный в `contrib/stdexec` (пин `v0.11.0`, тем же CMake-механизмом
  `cmake/vendor_deps.cmake`),
  т.к. целевой тулчейн ещё не даёт `std::execution`. Отсутствие вендоринга — FATAL_ERROR конфигурации.
  Потребитель — `trust-runtime` (`src/runtime/thread_pool_engine.cpp`, исполнитель `ThreadPool`); в
  `trust-runtime` линкуется `trust_stdexec` + `Threads::Threads` (`find_package(Threads)` в `dependencies`).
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
  артефактов проект не пересобирают. Цель **`dist`** — агрегат всех дистрибутивных артефактов
  (`package`+`deb`[+`vsix-trust-lang`]) в `<build>/dist` (определена только при `TRUST_BUILD_PACKAGE=ON`).
  Инвариант упаковки: loader `libtrust_tensor.so*` и ВСЕ объявленные плагины
  `libtrust_tensor_torch_<suffix>.so.<abi>` ОБЯЗАНЫ попасть в архив (`lib/`, `share/trust/tensor-backends/`)
  и в deb (`usr/lib/`, `usr/share/trust/tensor-backends/`); `make_package`/`make_deb` при отсутствии —
  FATAL (не тихий пропуск), а `check_package`/`check_deb` пиннят ТОЧНЫЙ набор вариантов
  (`TRUST_PKG_EXPECTED_PLUGINS` из `TRUST_TORCH_VARIANTS`) + `stdlib.trust` (единственный пакет stdlib).
- **⚠ Версия deb-пакета — отдельный факт `TRUST_DEB_VERSION`** (`cmake/version.cmake`): release -> чистое
  `TRUST_VERSION_SHORT` (имя/поле `Version` релиза неизменны), dev -> `X.Y.Z~git<YYYYMMDD>.<hash>` (`~`
  сортирует НИЖЕ релиза; дата из `TRUST_DATE_BUILD` без дефисов, чтобы `-` не вводил Debian-revision).
  Потребители — `make_deb`/`check_deb` (имя файла и `Version:`); tarball/vsix не затрагиваются. Корректность
  dev-формы требует, чтобы `VERSION` называл разрабатываемую (ещё не выпущенную) версию — после релиза её
  поднимают к следующей. Тест контракта — `cmake/version_probe.cmake` + `test/build_config`.
- **⚠ `TRUST_LIT_FULL` (project_options) гейтит тяжёлый lit-хвост:** объявлена в `project_options.cmake`
  (не в `test/lit/CMakeLists.txt`), т.к. `lit.cfg.py` генерируется в `generate_files.cmake` ДО тестовых
  подкаталогов. Фича `full-lit-run` выдаётся при `ON`; dev default OFF (тяжёлые `UNSUPPORTED`), release
  default ON (`OFF` → `FATAL_ERROR`). Script-проба `cmake/lit_cfg_probe.cmake` рендерит шаблон для
  поведенческого теста `test/build_config`.
- **⚠ `TRUST_BUILD_LLVM_BACKEND` (project_options, default OFF) гейтит нативный LLVM-бэкенд:** манифест
  `llvmgen` объявлен ВСЕГДА (`component_kind_guard`: `KIND library` требует непустой `SOURCES`;
  `verify_sources` требует заявки TU). При OFF не строятся `trust_llvm` (LLVM/Clang) и `trust_llvm_rt`,
  пропускается `find_package(Clang)`, а `llvmgen_lib` линкует `trust_llvm` и `codegen.cpp` компилируется как
  ПУСТОЙ TU (`#ifdef TRUST_HAS_LLVM_BACKEND`) — только при ON. Стадия `Llvm` (`BACKEND_STAGE_LIST`)
  остаётся в контракте и подменяется fail-closed stub-TU (`src/pipeline/backend/backend_llvm_stub.cpp`,
  БЕЗ `llvmgen`-include — иначе `component_deps_guard` видит фантомное ребро pipeline→llvmgen из-за
  текстового сканирования). CLI (`src/pipeline/cli/cli.cpp`, `#ifndef TRUST_HAS_LLVM_BACKEND`) отвергает
  `--backend=llvm`/`--emit-llvm`. Парсер манифеста читает до ПЕРВОГО `\n)`, поэтому `trust_claim_sources`
  не должен предшествовать `trust_component(...)`. LLVM-библиотека остаётся dependency (MD5/ArrayRef/target
  parser вне бэкенда).

## Decisions

- Build-хелперы и гейты — в `cmake/`; `include/*` — только компоненты, `src/<component>/` — их TU.
- `PROJECT_INCLUDE_DIR`/`TRUST_SRC_DIR` — пути проекта; встроенные переменные CMake не переопределяются.
- Компоненты подключаются автообнаружением (`include/*/CMakeLists.txt`): порядок алфавитный, исключения —
  `trustc` (первым) и пакеты `stdlib/*`.

## Relations

- `include/runtime` (`tensor`) — потребитель `torch_pch`; `test/guards` — фикстуры гейтов;
  корневой `CMakeLists.txt` — единственная точка подключения модулей.
