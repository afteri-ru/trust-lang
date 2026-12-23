# MEMORY.md

> scope: include/pipeline/backend (+ src/pipeline/backend)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Подкаталог `pipeline/backend` (PUBLIC_DIRS; host-таблица/prepare не для плагинов): value-контракт бэкенда (`backend.hpp`: идентичность/capability,
`StageContext` backend-нейтрален, `BackendServices`, `BackendRequest`/`StageOutputs`) и per-domain
контракты (`cpp_backend_contract.hpp`, `smt_backend_contract.hpp`, `llvm_backend_contract.hpp`,
`verify_backend_contract.hpp`). Идентичность стадий/раннер — `backend_stage_id.hpp` (`StageId` из
`BACKEND_STAGE_LIST`, `StageRunner`; включают и плагины). Host-таблица `stages.hpp` (строка несёт
`bodyKind`/`executor`/`capability`/тело `run`/prepare/`needsMir`/предикат запроса; оркестратор
`runBackendStages(stages, registry, services, req, out, prepare)`), host-подготовка `backend_prepare.{hpp,cpp}`
(`StagePrepareContext`, `prepareCppStage`/`prepareVerifyStage`), реализации host-стадий (`Verify`,
`Noop`), трамплин `runInstrumentStage` и запись текстовых артефактов (`artifact_writer`). Вывод
инструментов и C++-проекция заголовка живут в плагинах ([backend.boundary-by-tool]). Общий исход шага конвейера
`StageOutcome` — `pipeline/run/outcome.hpp` (один для фаз и стадий).

**Бэкенды — runtime-плагины:** `libtrust-cpp.so`, `libtrust-llvm.so`, `libtrust-smt.so` (dlopen).
Идентичность — `BackendId` (`BACKEND_PLUGIN_LIST`: label/display/selectable/`BackendOpsKind`, [antipatterns.forbidden]);
capability — `BACKEND_CAPABILITY_LIST(M)` (`BackendCapability`, поставщик разрешается реестром:
`SmtSolver → Smt`). Единый символ входа плагина — `trust_backend_plugin_info()`
(`TRUST_BACKEND_PLUGIN_ENTRY(Id, fill)`; дескриптор различается полем `id`).
Дескриптор `BackendAbi{abiMajor, structSize, abiRevision, abiFingerprint, id, runStage, roleOps}`;
fingerprint строится из списка `BACKEND_ABI_PAYLOAD_TYPES` (только пересекающие ABI типы; внутренние
типы плагинов не входят) и `kBackendAbiRevision`; проверка — чистая `validateBackendDescriptor`
(major → structSize → abiRevision → fingerprint → id → roleOps по виду → наличие `runStage` iff
плагин владеет инструментальными стадиями). Виды внестадийных операций — единый список
`BACKEND_OPS_KIND_LIST(M)` (`backend.hpp`), из него разворачиваются `BackendOpsKind`, поля
`BackendRoleOps`, специализации `backendOps<T>` и `validRoleOps`. Ролевые таблицы типизированы и
читаются `backendOps<T>(abi)` / `BackendRegistry::tryOps<T>`.
`CppCodegenOps` — один вход `generatePackage` (проекция заголовка + пакетная эмиссия);
`SmtOps` — `solverRun` + `solverName` (версия исполнителя — факт плагина, не host-макрос).
Загрузчик — `backend_plugin.{hpp,cpp}`: `BackendRegistry` (процесс-дефолт `backendRegistry()` +
инъектируемый в `Pipeline`), `loadBackendPlugins(registry, dirs)`, `BackendBootstrap` (RAII до первого
`Context`: заморозка реестра диагностик). Поиск: `$TRUST_BACKEND_PATH` → `<exe>/backends` → `<exe>/`;
файл `libtrust-<label>.so` (формула — `backendPluginFileName`) + версионированный `libtrust-<label>-<major>.so`.

## Facts and invariants

- **⚠ Две оси идентичности:** `BackendId` (плагин) и `StageId` (шаг конвейера) — разные множества;
  связь many-to-many, единственный источник — поля `executor`/`capability` строки стадии. Объединять запрещено.
- **⚠ Классификация стадии — данные строки:** `StageBodyKind` (`Instrument`/`HostDomain`/`HostStub`),
  `executor` (плагин-исполнитель тела), `capability` (контракт, требуемый host-стадии). Никакой
  дискриминации по адресу функции.
- **⚠ Единый вход тела стадии ([backend.boundary-by-tool]):** `BackendAbi::runStage(StageId, …)`; инструментальные строки
  вызывают `runInstrumentStage` → `plugin->runStage(kind, …)`, `Verify` — `runVerifyStage` (capability
  `SmtSolver` → `SmtOps`), стаб `Noop` — `runNoopStage` (без плагина). Compile-time инварианты —
  `validBackendStageTable`.
- **⚠ Состояние загрузки — факт реестра:** `BackendRegistry` хранит причину отказа загрузки
  (`failureReason`); единый fail-closed отчёт — `reportUnavailable`/`tryOps<T>`:
  для present-but-invalid `the X backend is not available: <причина>`, для отсутствующего файла —
  `the X backend is not available (libtrust-X.so was not loaded)`. Ошибки загрузчика печатает
  `loadBackendPlugins` (единая точка), а не `loadOne`.
- **⚠ Единый список видов операций:** новый вид добавляется одной строкой `BACKEND_OPS_KIND_LIST(M)`
  (`enum`, поле `BackendRoleOps`, `backendOps<T>`, `validRoleOps`).
- **⚠ `Verify` потребляет план `Solver`:** `Solver` запрашивается по `smt || verify`, всегда
  заполняет `StageOutputs::smt` (включая `NoWork`); `Verify` не пересоздаёт план; имя инструмента в
  отчёте берётся из плагина-поставщика (`backendLabel(plugin->id)`), не из зашитого `BackendId`.
- **⚠ Хост-подготовка стадии — prepare-хук строки ([pipeline.declarative]/[backend.no-reanalysis]/[artifacts.source-map]):** `runBackendStages` до тела вызывает
  `stage.prepare(StagePrepareContext&, BackendRequest&)`; C++-подготовка (заголовки пакетов, резолвер,
  `mainHeaderInput`, `entryFunctionName`, `programRecord`, `codegenArgsRecord`, публикация
  `m_program_cppt_idx`) и Verify-подготовка (путь/хеш сертификата) живут в `prepareCppStage`/`prepareVerifyStage`,
  не в `runBackendsPhase`. Хранилище подготовленных данных — `StagePrepareContext` (время жизни — фаза `Backends`).
- **⚠ Граница [backend.no-reanalysis]/[backend.boundary-by-tool] (C++-вывод):** семантику (экспортные записи + определения, forward→definition)
  разрешает host (`buildCppHeaderInput` — свободная функция `modules/artifacts`) и передаёт данными
  (`CppHeaderInput`); C++-политику (проекция заголовка, body-in-header, пакетная эмиссия) применяет плагин
  (`generatePackage`; стадия `Cpp` — главный TU). Host владеет путями, output-записями и данными
  политики записи (`CppTarget::programRecord`/`codegenArgsRecord`/`entryFunctionName`, [artifacts.source-map]); плагин их не вычисляет.
- **⚠ Запись артефактов — host-сервисы ([artifacts.source-map]/[backend.boundary-by-tool]):** `saveCppAndEmbedSourceMap` (mapped C++/заголовки)
  и `writeTextArtifact(path, text, label)` (`.smt2`/`.smt2.map`/сертификат); плагины файлов сами не пишут.
- **⚠ Целевые C++-факты** (`DeclCppFacts`) — владелец `TargetContract`; плагин пишет их через
  write-сервис `BackendServices::mutableTargetFacts` (нужен проекции заголовка); чтение — `RunServices::declCppFacts()`.
- **⚠ Один путь к факту в стадии:** `TargetContract` — только `RunServices::target()` (в `StageContext` поля нет);
  имя модуля — только `RunServices::moduleResolver()`; слоты запроса — `BackendRequest::requireSlot<&BackendRequest::...>()`
  / `slotOrNull<...>()`.
- **⚠ Реестр бэкендов — явная зависимость оркестратора:** `Pipeline` хранит `const BackendRegistry&`
  (composition root может инъектировать свой; default — `backendRegistry()`); `runBackendStages`
  получает реестр явно, а `BackendServices` его НЕ содержит (плагин не резолвит чужие плагины);
  единый вход получения capability — `BackendRegistry::tryOps<T>` (печатает и возвращает nullptr).
- **⚠ Границы заголовков:** `backend.hpp` (value-контракт + per-domain контракты), `backend_stage_id.hpp`
  (идентичность стадий/раннер — включают плагины), `backend_abi.hpp` (ABI плагинов), `stages.hpp` +
  `backend_prepare.hpp` (host-таблица/prepare — плагины не включают), `backend_loader.hpp` — публичная точка
  bootstrap хоста. Включения плагинов физически ограничены view своего компонента + публичных видов деп
  (`cmake/backend_targets.cmake`: `COMPONENT`/`VIEW_COMPONENTS`, [component.physical-boundary]).
- **⚠ Закрытые явные слоты** `BackendRequest`/`StageOutputs` — осознанное решение (type-safety;
  открытая форма — отдельный проект при реальном 4-м бэкенде). `RunRequest` (пользовательский запрос)
  и `BackendRequest` (разрешённые запросы стадий) — разные слои.
- **⚠ ABI плагинов — внутренний C++ ABI одной сборки/версии компилятора ([representation.versioned-with-compiler]):** STL-типы и символы
  host пересекают `dlopen`-границу; `PackageHeaderResolver` — плоский callback (`ctx + fn`), без
  `std::function`. Любое изменение состава/семантики payload-типов поднимает `kBackendAbiRevision`.
- **⚠ Чек-лист нового бэкенда:** `BACKEND_PLUGIN_LIST`, строка `BACKEND_STAGE_LIST` (c `StageBodyKind`/
  `executor`/`capability`/prepare), слоты `BackendRequest`/`StageOutputs`, `fill*Abi` (`abi.runStage`) +
  `TRUST_BACKEND_PLUGIN_ENTRY`, `trust_add_backend_plugin` (`COMPONENT`/`VIEW_COMPONENTS`), lit `REQUIRES`,
  тесты валидатора/стадий, MEMORY/README.
- **⚠ Нет обязательного бэкенда:** отсутствие запрошенного плагина — fail-closed диагностика ([diag.fail-closed]),
  не ICE. `abiMajor` = релизная серия; раскладка ловится `structSize` + `abiRevision` + `abiFingerprint`.

## Relations

- `transpiler` (`Cpp`), `solver` (`Solver`/`SmtOps`), `verify` (`Verify`), `ir` (HIR/MIR),
  `pipeline/run`, `pipeline/modules`, `target`, `session` (`RunServices`), `driver`.
