# Pipeline - Transpiler Pipeline

## Назначение

Драйвер полного конвейера компиляции: чтение исходного кода → лексический анализ → макропроцессинг → синтаксический анализ → семантический анализ → кодогенерация (C++ или LLVM). Сборку/линковку выполняет нижестоящий драйвер `builddriver` (слой `toolchain`).

## Особенности реализации

- **Полный конвейер** — единая декларативная таблица фаз `PIPELINE_PHASE_LIST` (`pipeline/run/phases.hpp`):
  ReadParse → Semantic → LowerHir → BuildMir → FlowAnalyses → Optimize → Finalize → Backends. Оркестратор
  `Pipeline::runPhases` условий реализации не содержит (порядок = порядок строк x-macro, NoWork/остановку
  решают сами фазы; гейты остановки — `PhaseRun::stopped`).
- **FrontendSteps** — публичный ЗАПРОС шагов (`ParseAST`, `Semantic`), а не описание порядка фаз.
  Бэкенды (`Cpp`, `Llvm`, `Smt`) шагами не являются — запрашиваются через `RunRequest`.
- **Backend-конвейер** — контракт `backend/stages.hpp` (value-типы `BackendRequest`/`StageOutputs {cpp, llvm, smt}`) + `pipeline/backend/backend_stage.cpp`: упорядоченная таблица стадий `Solver` → `Cpp` → `Llvm` → `Verify` → `Noop`. Список — x-macro `BACKEND_STAGE_LIST` (единственный источник `BackendKind`, имён и таблицы). Запрос стадии — target-слот (`optional<CppTarget>`/`LlvmTarget`/`SmtTarget`/`VerifyTarget`/`NoopTarget`); гейт — «запрошен хотя бы один слот». `StageOutcome::NoWork` не останавливает конвейер, `Error` останавливает при `stopOnFailure`. Артефакты стадий оркестратор переносит в `PipelineResult` (стадия не знает агрегат, R12/R39).
- **RunRequest / PipelineResult** — value-типы в `pipeline/run/types.hpp`: `steps` × `mode` × `optional<CppTarget>`/`optional<LlvmTarget>`/`optional<SmtTarget>`; результат — AST/символы/артефакты. `astNodes` — неизменённая AST (pre-lowering, её читает solver), `hirNodes` — HIR (`HirModule`: клон AST + lowering, вход бэкендов); HIR строит LowerHir-фаза (`buildLoweredHir`: buildHir → `verifyHir`). Заголовок `pipeline.hpp` не включает модульные заголовки (нет «зонтика»).
- **`Pipeline::run`** — единственная публичная точка прогона фронтенда/бэкендов; `runCppToFile`/`emitCppToStdout` и `runLlvmToFile`/`emitLlvmToStdout` — use-cases emit (артефакты). Сборка — в `builddriver`. **Один `Pipeline` — одна компиляция:** per-run владельцы создаются конструктором; AST/артефакты в классе не кешируются, результат возвращается значением (`PipelineResult`).
- **Команды CLI** — `pipeline/commands.hpp` + `commands/commands.cpp` (лексемы, solver, emit, компиляция); диспетчеризация — в `trustc.cpp` (composition root). Для `--format`/`--package`/`--extract`/completion `Pipeline` не создаётся.
- **Разбор argv** — `pipeline/cli.hpp` + `cli/cli.cpp` (`parseCommandLine`/`isSpecialExit`), arity-aware таблицы — `driver/cli.hpp`.
- **Bootstrap фронтенда** — `pipeline/dsl/dsl.hpp` + `dsl/dsl.cpp` (DSL-макросы, эффективные keywords).
- **Модульные единицы** — `pipeline/modules/modules.cpp` (`buildModuleRoot`, `runModuleUnit`, `generateModuleOutputs`, `runCppToFile`) + единая проекция набора артефактов `moduleArtifactSet` (`modules/artifacts.hpp`); `import_exports` — в `module_loader`.
- **Резолв модулей/пакетов** — `module_loader`: prefix-type пути (`\`/`\\`/`\\\`), scope root, `-I`/`--package-path`; групповой импорт разворачивается в файловые импорты; build-каталог не корень поиска.
- **Кодогенерация/emit** — C++-артефакт `backend/backend_cpp.cpp` (`emitCppArtifact`), LLVM — `backend/backend_llvm.cpp` (фасад `llvmgen`), SMT — `backend/backend_solver.cpp`; `backend/emit.{hpp,cpp}` — emit-вывод и заголовки модулей; проверка необработанных атрибутов — `backend/checks.{hpp,cpp}`.
- **Сборка** — НЕ в `pipeline`: оркестрация сборки/запуска (слой `toolchain`, Makefile/build.conf/entry; для LLVM — линковка объекта с рантайм-архивом) — в нижестоящем `builddriver`; `pipeline` производит артефакты (`.cppt`/`.hppt`, LLVM IR/объект).
- **Пути** — `pipeline/paths/paths.{hpp,cpp}` (`computeBuildDir`, `computeCpptPath`).
- **Обработка ошибок** — все ошибки проходят через `diag`, с немедленной остановкой при фатальных.
