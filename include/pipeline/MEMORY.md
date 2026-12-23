# MEMORY.md

> scope: include/pipeline (public API)
> role: persistent-memory
> last_reviewed: 2026-12-23
> review_period: 30

## Architecture

Оркестратор компиляции — ЕДИНАЯ декларативная таблица фаз `PIPELINE_PHASE_LIST` (`run/phases.hpp`):
ReadParse → Semantic (ядро → `materializeArgCasts` → provider-gate → `verifyTypedAst`) → LowerHir
(`buildHir`→`verifyHir`) → BuildMir (`buildMir`→`verifyFlowModule`) → FlowAnalyses (DA → dependent; hotness
read-model) → Optimize → Finalize → Backends (`BACKEND_STAGE_LIST`). Оркестратор `runPhases` условий
реализации НЕ содержит. Прогон — `RunRequest` → `PipelineResult`; файлы артефактов пишет только
`Pipeline` и только по непустому target-пути (пустой — артефакт в памяти, LSP/playground). Сборку/линковку
C++ `pipeline` НЕ выполняет: он производит `.cppt`/`.hppt`, а `toolchain` вызывает `builddriver`
([toolchain.outside-pipeline]/[component.acyclic-graph]). Публичный API — `pipeline.hpp` (umbrella), `cli.hpp`, `commands.hpp`.

Подкаталоги `pipeline/*/` несут свои `MEMORY.md`; раскладка публичного API — `pipeline.hpp` (umbrella).

## Facts and invariants

- **⚠ Один `.hppt` + один `.cppt` на ПАКЕТ компиляции:** `generateModuleOutputs` эмитит ОБЪЕДИНЁННЫЕ
  интерфейсы и определения модулей по ПАКЕТАМ — program (main + пользовательские модули: `<stem>.hppt`/
  `<stem>.cppt`) и stdlib (все stdlib-модули: `stdlib.hppt`/`stdlib.cppt`). Признак пакета — `ModuleLoader::isStdlibModule`.
  Тела пользовательских модулей дописываются в ГЛАВНЫЙ индекс (`m_program_cppt_idx`, эмитируется backend-стадией
  с `CppTarget::deferSave`), запись — одна (`saveCppAndEmbedSourceMap` с host-подготовленными
  record/args в `CppTarget`); stdlib-тела —
  в `stdlib.cppt`. Заголовки агрегируются из проекций модулей, порядок — ОБРАТНЫЙ загрузке (зависимости раньше
  зависимых); заголовок main эмитится из HIR ПРОГОНА и с ТОЙ ЖЕ таблицей представлений, что `.cppt` (иначе
  рассинхрон C++-типа спец. параметра). Сайты импорта включают заголовок ТОЛЬКО кросс-пакетно;
  собственный `.cppt` пакета начинается с `#include "<pkg>.hppt"`. Сборка (`builddriver`/`SRC`/`SRC_MODULES`) и LSP читают `ModuleOutputs`.
- **⚠ Провайдер-гейт на уровне ВКЛЮЧЕНИЯ (stdlib):** C++-проекция заголовка с `suppressedDecls` НЕ публикует
  объявление типа stdlib-модуля, если тип не используется программой; подавленный узел остаётся в
  `publishedDeclarations` (его `.cppt`-тело не повторяется, `isPublishedByHeader`), но НЕ идёт в
  `headerNodes`/`headerDeclIds` — значит его `@[include@]`/C++-класс не эмитятся. Множество
  `suppressedDecls` вычисляет `generateModuleOutputs` (`computeSuppressedStdlibDecls`): SEED — типы из HIR
  програмного пакета (`collectTypesInAst`, публичный API `semantic/analysis_api.hpp`), замыкание по
  `forEachTypeChild` до неподвижной точки. Так c++17-зависимые builtin-носители (`builtin/bignum`/`rational`)
  не просачиваются в агрегированный заголовок, пока их тип не использован ([target.facts-owner]/[target.executability]); заголовок наследования
  на использование берёт сам `.cppt` программы.
- **⚠ Активный пул строк прогона — на всё время жизни `Pipeline`** (`m_stringsScope`, включая ctor и
  `loadDslMacros` вне `run`): тексты/доки прогона принадлежат `Context::strings()`, процессный пул не
  задействован ([pipeline.process-owner]).
- **⚠ Единый источник порядка фаз — `PIPELINE_PHASE_LIST`** (как `BACKEND_STAGE_LIST` для бэкендов);
  `FrontendSteps` — публичный ЗАПРОС (биты), не описание порядка. Гейты остановки фронтенда владеют
  фазы (детали — `run/MEMORY.md`).
- **⚠ При `errorCount>0` semantic/transpile после ParseAST НЕ запускаются;** `Optimize`/HIR также не
  строятся (стадия работает только на достоверном представлении). Фиктивные in-memory источники
  помечаются префиксом `@`.
- **⚠ `checkExportedGenericDeclarations` — пост-проход Pipeline:** exported generic без тела и без
  определения в ТОМ ЖЕ модуле — ошибка Trust, а не отложенная ошибка C++.
- **⚠ `PipelineResult::strings` — владение текстами:** `shared_ptr<StringInterner>` разделяется с
  AST/HIR/`SemanticModel`, держит тексты валидными после разрушения `Context`.
- **⚠ Один `Pipeline` — одна компиляция:** `run()` повторно запрещён (`m_hasRun` + `EXPECT`); per-run
  владельцы (`TargetContract`, `SourceMapWriter`, `ModuleLoader`) создаются конструктором и не
  сбрасываются вместе с `TypeSystem`.
- **⚠ Фронтенд цельно-программный, кеша разбора/семантики нет:** повторный `--run` коротко замыкается
  `tryRunCached` (ELF-секция `.debug_trust_hash`, драйвер `builddriver`). Персистентная сериализация
  интерфейсов (P3) не реализуется.
- **⚠ Артефакты стадий публикует оркестратор:** `backend::StageOutputs` — value-контракт (`cpp`/`llvm`/`smt`);
  `PipelineResult` владеет им полем `artifacts` (композиция, не копирование полей); стадия не знает про
  `PipelineResult` ([layer.owner-transfer]/[backend.no-reanalysis]).
- **⚠ Декомпозиция:** `pipeline.hpp` — только value-типы + forward declarations; встраиваемые ассеты —
  байтовые массивы (`.inc` из `cmake/embed_assets.cmake`), стандартный C++ ([target.executability]).
- **⚠ Компилятор C++ и build-каталог драйвера (I-02/P-09/I-01):** при отсутствии `--compiler` компилятор
  выбирается АВТОВЫБОРОМ (`$CXX`/`$TRUST_CXX` → запечённый компилятор toolchain, если существует → PATH
  `clang++`/`g++`/`c++` → версии `clang++-N`/`g++-N`; `pip/cli/cli.cpp::resolveCppCompiler`). Пустой
  результат в реальной сборке — диагностика `no C++ compiler found` (builddriver; эмиссия build-каталога/
  флагов линковки компилятора не требует). Каталог сборки по умолчанию — `<src>/.trust`; read-only
  дерево исходников откатывается в записываемый кэш (`utils::resolveCacheDir`, без `terminate`).
- **Тестовая лента (pipeline):** e2e-тесты, компилирующие реальный C++, двухфазны — лёгкая `--emit-cpp`
  + `%FileCheck` (всегда) и тяжёлая compile+link+run, гейтится `%run-if-full` (`TRUST_LIT_FULL`). Сам `pipeline`
  C++ не компилирует ([toolchain.outside-pipeline]/[component.acyclic-graph]); тяжёлую фазу выполняет `toolchain`.

## Relations

- `semantic`, `transpiler`, `ir`, `solver`, `module_loader`, `symbols`, `driver`, `package`, `formatter`;
  диспетчеризация команд — `trustc.cpp`. НЕ зависит от `toolchain` ([toolchain.outside-pipeline]/[component.acyclic-graph]). Детали — `run|backend|modules`.
