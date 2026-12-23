# MEMORY.md

> scope: test
> role: persistent-memory
> last_reviewed: 2026-12-23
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
  per-test лимит времени (`timeout --kill-after`) и памяти (`prlimit --as`, `TRUST_TEST_MEMORY_LIMIT_MIB`,
  default 16384 — шард `unit_tests` с libtorch достигает ~9.2 GiB VA);
  lit дополнительно получает `--timeout` (per-test). Параллелизм тестов от БЮДЖЕТА ПАМЯТИ НЕ зависит;
  от числа ЯДЕР зависит (`ctest -j` = ядра, `TRUST_TEST_JOBS` переопределяет).
- **⚠ lit: ЕДИНСТВЕННЫЙ запуск — нативная цель `lit_tests`** (не ctest-тест): ctest перехватывает
  stdout и печатает его только по завершении, поэтому lit запускается напрямую (живой вывод
  `PASS: ... (N of M)`). `run_tests` = ctest-суиты, затем цель `lit_tests`. Число воркеров —
  встроенный параллелизм lit (по умолчанию число ядер; env `LIT_MAX_WORKERS` переопределяет, CMake его не выставляет).
- **⚠ Тяжёлые lit-тесты — двухфазные:** лёгкая фаза (`--emit-cpp` + `%FileCheck`) выполняется ВСЕГДА;
  тяжёлая (compile+link+run) гейтится `%run-if-full` (`lit.cfg.py.in`: ON=`eval`, OFF=notice+`:`;
  `TRUST_LIT_FULL` — dev default OFF: печатает `SKIP heavy part`, тест остаётся `PASS`; release default ON,
  `OFF` → `FATAL_ERROR`). **ВСЕ строки, зависящие от тяжёлой сборки** (запуск собранного бинаря, проверки
  его вывода, `build.conf`, `nm`, сгенерированных артефактов) обязаны быть внутри `%run-if-full` — иначе в dev
  они выполняются без сборки и тест падает. Тест целиком НЕ пропускается. Scope — только lit,
  `ctest`/`examples`/`integration`/`vscode`/`package` идут всегда.
- **Формат RUN-строки:** вывод всегда во временный файл (`> %t.out`), FileCheck читает его
  (`<%t.out`); без `2>/dev/null` (вместо этого `-q`), без пайпов и абсолютных путей; данные для Trust —
  непосредственно в файле.
- **⚠ Tensor-гарнессы детерминированы по устройству:** `run_examples.sh` и `lit.cfg.py.in`
  (`config.environment`) по умолчанию выставляют `TRUST_TENSOR_DEVICE=cpu` (явно заданный env
  сохраняется) — результат не должен зависеть от наличия/занятости GPU; ось устройств проверяют
  выделенные lit-тесты `device_auto.src`/`device_invalid.src`.
- **⚠ VSCode unit-тесты требуют локальной установки jest:** `test/vscode/CMakeLists.txt` даёт
  FATAL_ERROR на configure, если нет `extension/node_modules/.bin/jest` (инструкция: `npm ci --prefix ...`);
  тест запускает `${NODE} ${VSCODE_JEST}`, а не `npx` (без сети в рантайме, AGENTS §10).

## Relations

- Хуки-тесты — `test/hooks/selftest.sh` (см. `.clinerules/README.md`).
