# MEMORY.md

> scope: cmake
> role: persistent-memory
> last_reviewed: 2026-12-25
> review_period: 30

## Architecture

`cmake/` — build-хелперы, НЕ компоненты: генерация/версия/упаковка артефактов, манифест и раскладка
компонентов (`trust_component`), зависимости и вендоринг, политика параллелизма (`parallelism.cmake` —
единственный владелец формулы), тестовые обёртки и структурные гейты среды сборки. Зоны корневого
сценария (порядок `include(...)` — контракт) описаны в `Facts and invariants`.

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
  команду в `cmake/test_guard.sh.in` — `timeout --kill-after` + RLIMIT_AS (`prlimit --as`,
  `TRUST_TEST_MEMORY_LIMIT_MIB`); число параллельных тестов/воркеров от памяти и ядер НЕ выводится.
- **⚠ `torch_pch` строится всегда** (`-fno-modules`, `-fPIC`): libtorch несовместим с модулями,
  clang отвергает смешивание PCH/TU с разным PIC. Проектные TU — из явных `#include`.
- **⚠ Компилятор torch-агностичен; тензор = loader `libtrust_tensor.so` + сменные провайдер-плагины:** отдельного
  флага сборки нет. Набор torch-вариантов И их runtime-фактов владеет ЕДИНАЯ in-code X-macro таблица
  `include/runtime/providers/tensor_provider_variants.def` (её читают и сборка — `cmake/vendor_deps.cmake` /
  `TRUST_TORCH_VARIANTS` — и рантайм); версии — отдельные `TRUST_TORCH_VERSION`/`TRUST_STDEXEC_VERSION`. Архивы
  скачиваются и распаковываются ПРИ КОНФИГУРИРОВАНИИ (`execute_process` → `cmake/fetch_archive.cmake`) в
  `contrib/libtorch-<suffix>` (git-ignored; распаковка со strip верхнего `libtorch/`). `runtime_targets.cmake`: цель `tensor` (loader)
  НЕ линкует torch; плагины `tensor_torch_<suffix>` собираются по каждому объявленному варианту и линкуют
  СВОЙ libtorch. Артефакты: `libtrust_tensor.so.<TRUST_VERSION_MAJOR>` (loader) +
  `libtrust-tensor-torch-<suffix>-<TRUST_VERSION_MAJOR>.so` (+ versionless симлинк). **Единая нумерация:**
  суффикс плагина = релизная серия компилятора (TRUST_VERSION_MAJOR) — отдельного ABI-счётчика нет;
  интерфейсную раскладку валидирует `ProviderAbi::struct_size`. **Runtime-факты плагина (vendor/family/
  driver_min/runtime libtorch preload) берутся из ЕДИНОЙ таблицы** (`describe_provider`,
  `tensor_provider_select.hpp`) — ТИПИЗИРОВАННЫЕ поля (family + `driver_min`), не разбор имени; до dlopen.
  **GPU-плагин объявляет ТОЛЬКО GPU-device** (`cuda`/`roc`, БЕЗ `cpu`): он
  хард-линкует GPU-рантайм и на CPU-only машине не грузится; `cpu` — отдельный плагин (fallback). Сборка
  НЕ эмитит дескрипторов и не выбирает по приоритетам. При УПАКОВКЕ (`make_package`/`make_deb`) loader идёт
  в `lib`, плагины — РЯДОМ с исполняемыми файлами (единый бинарный каталог, БЕЗ подкаталога
  tensor-backends). Рантайм-поиск libtorch: loader предзагружает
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
- **⚠ CMake-гейт `trust_component_verify_sources` требует заявить TU и у ВЫКЛЮЧЕННЫХ компонентов:**
  при опции-гейте OFF (дефолт dev: `TRUST_BUILD_IMPORT_TOOL`, `TRUST_BUILD_LLVM_BACKEND`,
  `TRUST_BUILD_SMT_BACKEND`, `TRUST_BUILD_DAP`) условные TU заявляются `trust_claim_sources(...)`
  безусловно/в else-ветке, иначе configure падает на «ничьих» исходниках.
- **⚠ Физическая видимость include — `cmake/header_view.cmake`** (единственный владелец): у каждой цели
  `PRIVATE <build>/view/<c>` (своё дерево + публичные виды деп) и `INTERFACE <build>/public/<c>`, где
  `public/<c>/<c>/…` — только `PUBLIC_HEADERS`+`PUBLIC_DIRS`. Включение чужого internal-заголовка или
  необъявленной депы — **ошибка компиляции** (не гейт). Публичность задаётся декларацией: каталог,
  достижимый из публичных заголовков зонтика, объявляется `PUBLIC_DIRS` (declaration = reality).
  Контрактные корни (`trust_contract_include_dirs`: `include/runtime` ⇒ `trust/…`, `<build>/include`) —
  намеренно всеобщие; `INCLUDE_PUBLIC` и `trust_include_dirs` отсутствуют (тесты — «белые» потребители,
  получают корень явно). Проверка «strict-депы» не нужна: её делает компилятор.
- **⚠ Подкаталоги — классификация `internal_dirs.cmake`** (longest-prefix по `PUBLIC_DIRS`/`INTERNAL_DIRS`;
  рекурсивны). `subdir_layout_guard`: нет TU в корне `src/<c>/`, кроме компонентов с флагом `ROOT_TU`
  в СВОЁМ манифесте (намерение рядом с компонентом; центральный список отсутствует). Корень `include/<c>/` —
  публичный интерфейс и общая архитектура (README обязателен), детали реализации — в internal-подкаталогах.
- **⚠ В системе сборки — только проверки среды сборки** (AGENTS.md §16): `public_api_guard`,
  `subdir_layout_guard`, `component_kind_guard` (+ `no_module_loader_guard` — линковый тест границы).
  `internal_boundary_guard`/`component_deps_guard` отсутствуют: связь компонентов физическая
  (`header_view`), строковый include-граф и `_known_exceptions`/`_forbidden_edges` не нужны.
  Обвязка — `guard_common.cmake` (`guard_components()`; begin/end/violation — МАКРОСЫ).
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
  артефактов проект не пересобирают. **Имена артефактов — ЕДИНЫЙ ВЛАДЕЛЕЦ `cmake/package.cmake`, каждый формат
  по конвенции своей экосистемы:** `.deb` (Debian Policy, clang/LLVM) — `<package>_<TRUST_DEB_VERSION>_<arch>.deb`
  (`trust-lang-<major>`/`trust-playground-<major>`, `arch = TRUST_DEB_ARCH`), .tar.gz (Go/Prometheus/LLVM) —
  `<name>-<TRUST_VERSION>-<os>-<arch>.tar.gz`, `.vsix` (vsce; переносимое JS-расширение без платформенного
  суффикса) — `<name>-<TRUST_VERSION>.vsix` (semver = версия внутри пакета). Скрипты `*.cmake.in` берут готовые
  `TRUST_PKG_STEM`/`TRUST_PKG_ARCHIVE`/`TRUST_PKG_DEB`/`TRUST_PKG_PLAYGROUND_DEB`/`TRUST_PKG_DEB_STEM`/
  `TRUST_PKG_PLAYGROUND_DEB_STEM` (`trust_deb_stem`), формулу не пересчитывают. Цель **`dist`** — агрегат всех дистрибутивных артефактов
  (`package`+`deb`[+`vsix-trust-lang`]) в `<build>/dist` (определена только при `TRUST_BUILD_PACKAGE=ON`).
  Инвариант упаковки: loader `libtrust_tensor.so*` и ВСЕ собранные плагины
  `libtrust-tensor-torch-<suffix>-<major>.so` ОБЯЗАНЫ попасть в распределение; `make_package`/`make_deb`
  при отсутствии — FATAL (не тихий пропуск), а `check_package`/`check_deb` сверяют набор с ФАКТИЧЕСКИ
  собранным (glob `<build>/libtrust-tensor-torch-*`; второй список не ведётся) + `stdlib.trust`.
- **⚠ Раскладка дистрибутива — ЕДИНЫЙ ВЛАДЕЛЕЦ `cmake/dist_layout.cmake.in`** (Debian/LLVM-конвенция):
  реальные файлы в ОДНОМ версионированном каталоге `lib/trust-lang-<major>/{bin,lib,share}`; в
  предопределённых местах — СИМЛИНКИ с серией в имени: `bin/<exe>-<series>`,
  `share/bash-completion/completions/trustc-<series>`; doc-каталог — **РЕАЛЬНЫЙ**
  `share/doc/trust-lang-<major>/` (Debian policy §12.5) с `copyright → LICENSE` и `manual → <versioned>`.
  Провайдеры тензора — РЯДОМ с исполняемыми (единый bin, без tensor-backends). `trust_stage_dist_tree()`
  общая для tarball и deb; параметр `SELECT` (all|main|playground) — единственная точка разбиения
  payload между `.deb`: `main` — `trust-lang-<series>` (toolchain, без `trust-playground`), `playground` —
  отдельный пакет `trust-playground-<series>` (бинарник, unit/conffile, альтернатива
  `trust-playground` в его postinst/prerm; tarball = `all`). Версии — единая нумерация (каталог/суффикс плагинов/SOVERSION =
  TRUST_VERSION_MAJOR, ELF VERSION = полная). Загрузчики находят ресурсы/плагины через `/proc/self/exe`
  (симлинк → реальный exe → `<versioned>/share/trust`, плагины рядом). **Unversioned `/usr/bin/<exe>` НЕ
  поставляется файлом** (иначе серии конфликтуют за путь): в `.deb` его создаёт `update-alternatives`
  (`DEBIAN/postinst`/`prerm`, приоритет = серия; пакет называется `trust-lang-<series>` — серия в имени →
  co-installable); в tarball (вне dpkg) — простые симлинки. **Симлинка `share/trust` нет**: ресурсные
  пакеты (`*.trust`) находятся по логическому имени ОТ exe (как resource-dir LLVM); имя `*.trust` не
  версионируется (версия — каталог + `[build].toolchain`).
- **⚠ Чистота дерева сборки — цель `prune_plugin_artifacts`** (`cmake/plugin_artifacts.cmake` + `.in`): удаляет
  сиротские `libtrust-*.so*` (старая серия / снятый плагин/вариант) — иначе упаковка (glob `libtrust-*`)
  утащила бы чужой `.so`. Тест — `test/build_config`.
- **⚠ Версия deb-пакета — отдельный факт `TRUST_DEB_VERSION`** (`cmake/version.cmake`): release -> чистое
  `TRUST_VERSION_SHORT` (имя/поле `Version` релиза неизменны), dev -> `X.Y.Z~<YYYYMMDD>.<hash>` (`~`
  сортирует НИЖЕ релиза; дата из `TRUST_DATE_BUILD` без дефисов, чтобы `-` не вводил Debian-revision).
  Потребители — `cmake/package.cmake` (`trust_deb_stem`, `TRUST_PKG_DEB_STEM`/`TRUST_PKG_PLAYGROUND_DEB_STEM`):
  версия входит в имя `.deb` (`<package>_<version>_<arch>.deb`) и в control `Version:`. Имена tarball/vsix —
  по своим конвенциям от `TRUST_VERSION` (не `TRUST_DEB_VERSION`). Корректность
  dev-формы требует, чтобы `VERSION` называл разрабатываемую (ещё не выпущенную) версию — после релиза её
  поднимают к следующей. Тест контракта — `cmake/version_probe.cmake` + `test/build_config`.
- **⚠ `TRUST_LIT_FULL` (project_options) гейтит тяжёлый lit-хвост:** объявлена в `project_options.cmake`
  (не в `test/lit/CMakeLists.txt`), т.к. `lit.cfg.py` генерируется в `generate_files.cmake` ДО тестовых
  подкаталогов. Фича `full-lit-run` выдаётся при `ON`; dev default OFF (тяжёлые `UNSUPPORTED`), release
  default ON (`OFF` → `FATAL_ERROR`). Поведенческий тест подстановки — `test/build_config/selftest.sh`
  (формы подстановки зеркалят `lit.cfg.py.in`).
- **⚠ Бэкенды — runtime-плагины (`cmake/backend_targets.cmake`):** `trust_add_backend_plugin()` строит
  SHARED-плагин (PIC; проектные статические либы НЕ линкуются — символы резолвит host) в
  `<build>/backends/libtrust-<label>-<major>.so` (+ versionless симлинк `libtrust-<label>.so`; `major` =
  релизная серия); лейблы собираются в global-property `TRUST_BACKEND_PLUGIN_LABELS` (для prune);
  параметр `HOST` добавляет зависимость хоста (сборка плагина рядом с `trustc`), `trust_disable_backend_plugin()`
  убирает артефакт выключенного бэкенда. Физическая видимость include плагина — своё дерево компонента
  (`COMPONENT`) + публичные виды `TRUST_BACKEND_VIEW_COMPONENTS`/`VIEW_COMPONENTS` через `trust_component_view`
  (не общий корень `include`; [component.physical-boundary]). Загрузка —
  `pipeline/backend_loader.hpp::loadBackendPlugins()` до первого `Context`. `TRUST_BUILD_LLVM_BACKEND` /
  `TRUST_BUILD_SMT_BACKEND` (default OFF) гейтят сборку плагина и его тестов; `WITH_SOLVER` добавляет Z3 в
  SMT-плагин (иначе stub). Сирота при OFF/смене серии убирается целью `prune_plugin_artifacts`
  (`cmake/plugin_artifacts.cmake`), а не ручным `rm`. Компоненты `llvmgen`/`solver`
  header-only (INTERFACE); host-стадии `Llvm`/`Solver`/`Verify` — диспетчеры через ABI
  (`pipeline/backend/backend_abi.hpp`). Парсер манифеста читает до ПЕРВОГО `\n)`, поэтому блок `set(...)`
  перед `trust_component(...)` обязан закрываться в той же строке. При упаковке плагины идут РЯДОМ с
  исполняемыми файлами (версионированный `bin/` — `cmake/dist_layout.cmake`). LLVM-библиотека остаётся
  dependency проекта (MD5/ArrayRef/target parser вне бэкенда).

## Decisions

- Build-хелперы и гейты — в `cmake/`; `include/*` — только компоненты, `src/<component>/` — их TU.
- `PROJECT_INCLUDE_DIR`/`TRUST_SRC_DIR` — пути проекта; встроенные переменные CMake не переопределяются.
- Компоненты подключаются автообнаружением (`include/*/CMakeLists.txt`): порядок алфавитный, исключения —
  `trustc` (первым) и пакеты `stdlib/*`.

## Relations

- `include/runtime` (`tensor`) — потребитель `torch_pch`; `test/guards` — фикстуры гейтов;
  корневой `CMakeLists.txt` — единственная точка подключения модулей.
