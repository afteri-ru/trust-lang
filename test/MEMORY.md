# MEMORY.md

> scope: test
> role: persistent-memory
> last_reviewed: 2026-12-09
> review_period: 30

## Architecture

`test/unit` — GTest-библиотека `unit_tests`; `test/lit` — lit/FileCheck-тесты компилятора;
`test/integration`, `test/package`, `test/vscode` — сквозные наборы; `test/hooks` — selftest hook-системы;
`test/build_status` — контракт обёртки сборки (каталог файлов статуса сеанса).

## Facts and invariants

- **⚠ `test/lit/lit.cfg.py` — СИМЛИНК на `_build/test/lit/lit.cfg.py`** (генерируется CMake из
  `lit.cfg.py.in`): правки в него теряются при реконфигурации. Единственный источник — `lit.cfg.py.in`.
- **⚠ `config.excludes` сравнивается по BASENAME:** имя, встречающееся в нескольких каталогах
  (`call.src`), выключило бы ВСЕ одноимённые тесты. Фрагменты без `RUN` исключаются локальным
  `lit.local.cfg` своего каталога.
- **Временные файлы — ТОЛЬКО в каталоге сборки `_build`,** остаются после тестов. Каждый тест
  использует СВОЙ фиксированный подкаталог `TEST_DATA_DIR/<suite>` и не создаёт уникальных имён
  (mkdtemp/getpid/счётчики); хелпер `trust::test::makeTestDataDir(name)` очищает каталог и возвращает путь.
- **⚠ Имена тестов:** имя файла НЕ содержит токен СВОЕГО каталога, префиксы/суффиксы, дублирующие
  предка, и не повторяет префикс операции (файлы с общим префиксом ≥2 выносятся в подкаталог по
  операции). Группировка ОДНОУРОВНЕВАЯ. Переименование требует правки self-`CHECK`, `lit.cfg.py.in`
  (`config.excludes`) и ссылок в `docs/content/ru`.
- TrustLang игнорирует строки с `#` — метки `# CHECK:` можно держать в том же файле.
- **Dev-only тесты гейтятся режимом сборки:** lit-фичи `not-release`/`release` (по
  `TRUST_ENABLE_TRACE`); в unit-тестах развилка внутри тела — `#if TRUST_TRACE_ENABLED`.
- **Регистрация тестов:** `unit_tests` — ОДИН бинарник, но в CTest делится на шарды `unit_tests_shardN`
  через `--gtest_filter` + `--gtest_shuffle` (TRUST_UNIT_SHARDS; seed — TRUST_GTEST_SEED, 0 = случайный);
  разбиение шардов (каждый сьют ровно в одном) проверяет `unit_shards_partition`/`check_shards.sh` —
  новый сьют с непокрытой первой буквой падает тестом, а не выпадает из прогона. `examples_tests` —
  bash-гарнесс с параллельным запуском примеров (EXAMPLES_PARALLEL; prime/fibonacci требуют аргументов —
  сборка+запуск); примеры без аргументов идут через `--run` ДВАЖДЫ (второй — кеш-путь `--run`).
- **⚠ Per-test пределы (НЕ бюджет):** каждый тест запускается через guard (`cmake/test_guard.sh`):
  per-test лимит времени (`timeout --kill-after`) и памяти (`prlimit --as`, `TRUST_TEST_MEMORY_LIMIT_MIB`);
  lit дополнительно получает `--timeout` (per-test). Параллелизм тестов от БЮДЖЕТА ПАМЯТИ НЕ зависит;
  от числа ЯДЕР зависит (`ctest -j` = ядра, `TRUST_TEST_JOBS` переопределяет).
- **⚠ lit: ЕДИНСТВЕННЫЙ запуск — нативная цель `lit_tests`** (не ctest-тест): ctest перехватывает
  stdout и печатает его только по завершении, поэтому lit запускается напрямую (живой вывод
  `PASS: ... (N of M)`). `run_tests` = ctest-суиты, затем цель `lit_tests`. Число воркеров —
  встроенный параллелизм lit (по умолчанию число ядер; env `LIT_MAX_WORKERS` переопределяет, CMake его не выставляет).
- **⚠ Тяжёлые lit-тесты — двухфазные:** лёгкая фаза (`--emit-cpp` + `%FileCheck`) выполняется ВСЕГДА;
  тяжёлая (compile+link+run) обёрнута `%run-if-full` (helper `test/lit/run-heavy.sh`) и гейтится `TRUST_LIT_FULL`
  (dev default OFF: helper печатает `SKIP heavy part`, тест остаётся `PASS`; release default ON, `OFF` →
  `FATAL_ERROR`). Тест целиком НЕ пропускается. Scope — только lit, `ctest`/`examples`/`integration`/
  `vscode`/`package` идут всегда.
- **Формат RUN-строки:** вывод всегда во временный файл (`> %t.out`), FileCheck читает его
  (`<%t.out`); без `2>/dev/null` (вместо этого `-q`), без пайпов и абсолютных путей; данные для Trust —
  непосредственно в файле.

## Relations

- Хуки-тесты — `test/hooks/selftest.sh` (см. `.clinerules/README.md`).
