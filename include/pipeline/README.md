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
- **Backend-конвейер** — контракт `backend/stages.hpp` + `backend/backend_stage_id.hpp` (value-типы `BackendRequest`/`StageOutputs {cpp, llvm, smt}`; общий исход шага `StageOutcome` — `run/outcome.hpp`; per-domain контракты — `*_backend_contract.hpp`) + `pipeline/backend/backend_stage.cpp`: упорядоченная таблица стадий `Solver` → `Cpp` → `Llvm` → `Verify` → `Noop`. Список — x-macro `BACKEND_STAGE_LIST` (единственный источник `StageId`, имён, вида тела/исполнителя/capability, тела `run`, prepare-хука и предиката запроса). Запрос стадии — предикат по `BackendRequest` (`slotRequested` — свой слот; `solverRequested` — `smt || verify`); гейт — «запрошен хотя бы один слот». Запрошенная стадия всегда требует HIR; `StageOutcome::NoWork` не останавливает конвейер, `Error` останавливает. Артефакты стадий оркестратор перемещает в `PipelineResult::artifacts` (композиция; стадия не знает агрегат, [layer.owner-transfer]/[backend.no-reanalysis]). Тело инструментальной стадии — единый вход плагина `BackendAbi::runStage(StageId, …)` ([backend.boundary-by-tool]); host-строка несёт трамплин `runInstrumentStage`. Стадия запрашивает capability (контракт), поставщик capability разрешается реестром. Host-подготовка запроса стадии (данные семантики/путей/политики записи) — prepare-хук строки (`prepareCppStage`/`prepareVerifyStage`, контекст `StagePrepareContext`); оркестратор доменных ветвлений не содержит.
- **RunRequest / PipelineResult** — value-типы в `pipeline/run/types.hpp`: `steps` × `mode` × `optional<CppTarget>`/`optional<LlvmTarget>`/`optional<SmtTarget>`; результат — AST/символы/артефакты. `astNodes` — неизменённая AST (pre-lowering, её читает solver), `hirNodes` — HIR (`HirModule`: клон AST + lowering, вход бэкендов); HIR строит LowerHir-фаза (`buildLoweredHir`: buildHir → `verifyHir`). Заголовок `pipeline.hpp` не включает модульные заголовки (нет «зонтика»).
- **`Pipeline::run`** — единственная публичная точка прогона фронтенда/бэкендов; `runCppToFile`/`emitCppToStdout` и `runLlvmToFile`/`emitLlvmToStdout` — use-cases emit (артефакты). Сборка — в `builddriver`. **Один `Pipeline` — одна компиляция:** per-run владельцы создаются конструктором; AST/артефакты в классе не кешируются, результат возвращается значением (`PipelineResult`).
- **Команды CLI** — `pipeline/commands.hpp` + `commands/commands.cpp` (лексемы, solver, emit, компиляция); диспетчеризация — в `trustc.cpp` (composition root). Для `--format`/`--package`/`--extract`/completion `Pipeline` не создаётся.
- **Разбор argv** — `pipeline/cli.hpp` + `cli/cli.cpp` (`parseCommandLine`/`isSpecialExit`), arity-aware таблицы — `driver/cli.hpp`.
- **Bootstrap фронтенда** — `pipeline/dsl/dsl.hpp` + `dsl/dsl.cpp` (DSL-макросы, эффективные keywords).
- **Модульные единицы** — `pipeline/modules/modules.cpp` (`buildModuleRoot`, `lowerModuleUnit`, `generateModuleOutputs`, `runCppToFile`) + единая проекция набора артефактов `moduleArtifactSet` (`modules/artifacts.hpp`); заголовки пакетов (пути + имена) и резолвер — единственный владелец `PackageHeaders`/`packageHeaders`/`packageHeaderNameOf` (`modules/artifacts.hpp`); эмиссия каждого пакета (program/stdlib) идёт единым путём `emitPackage` (различия — данными спецификации); `import_exports` — в `module_loader`.
- **Резолв модулей/пакетов** — `module_loader`: prefix-type пути (`\`/`\\`/`\\\`), scope root, `-I`/`--package-path`; групповой импорт разворачивается в файловые импорты; build-каталог не корень поиска.
- **Кодогенерация/emit** — тела стадий-инструментов живут в плагинах ([backend.boundary-by-tool]): C++ — `backend_plugins/cpp_plugin.cpp`,
  SMT (стадия `Solver`) — `backend_plugins/smt_plugin.cpp`, LLVM — `backend_plugins/llvm_plugin.cpp`. Запрос
  стадии — предикат таблицы (`slotRequested` / `solverRequested`; `Solver` нужен и для `Verify` и всегда
  заполняет `StageOutputs::smt`); host держит host-стадию `Verify` (`backend/backend_verify.cpp`), которая
  потребляет план `Solver` и вызывает `SmtOps::solverRun` через переданный плагин; `Noop` — host-стаб.
  C++-вывод (проекция заголовка + пакетная эмиссия `.hppt`/`.cppt`) — в C++-плагине (`CppCodegenOps::generatePackage`);
  host поставляет разрешённые семантикой данные (`buildCppHeaderInput` — свободная функция `modules/artifacts`),
  пути и данные политики записи (`CppTarget::programRecord`/`codegenArgsRecord`/`entryFunctionName`, [backend.no-reanalysis]/[artifacts.source-map]/[backend.boundary-by-tool]).
  Операции плагинов доступны через `BackendRegistry::tryOps<T>` (`SmtOps` — `solverRun`/`solverName`).
  Валидация ABI — чистая `validateBackendDescriptor` (для найденного-но-отклонённого плагина реестр
  хранит причину — `failureReason`); запись текстовых артефактов — `backend/artifact_writer.hpp`; emit-вывод —
  `run/emit_output.{hpp,cpp}`. Загрузчик — `BackendRegistry`/`loadBackendPlugins(registry, dirs)` (процесс-дефолт
  `backendRegistry()` + инъектируемый в `Pipeline`), `BackendBootstrap` — RAII до первого `Context`;
  оркестратор получает реестр явно, `BackendServices` его не несёт.
- **Сборка** — НЕ в `pipeline`: оркестрация сборки/запуска (слой `toolchain`, Makefile/build.conf/entry; для LLVM — линковка объекта с рантайм-архивом) — в нижестоящем `builddriver`; `pipeline` производит артефакты (`.cppt`/`.hppt`, LLVM IR/объект).
- **Пути** — `pipeline/paths/paths.{hpp,cpp}` (`computeBuildDir`, `computeCpptPath`).
- **Обработка ошибок** — все ошибки проходят через `diag`, с немедленной остановкой при фатальных.
