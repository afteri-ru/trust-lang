# MEMORY.md

> scope: include/pipeline/modules
> role: persistent-memory
> last_reviewed: 2026-12-01
> review_period: 30

## Architecture

Модульные юниты (`modules/modules.cpp`): `buildModuleRoot`, `runModuleUnit`, `generateModuleOutputs`,
`runCppToFile`; из HIR одного модуля строятся оба артефакта — `<enc>.hppt` и `.cppt`.
Набор модульных артефактов — `moduleArtifactSet` (`modules/artifacts.hpp`).

## Facts and invariants

- **⚠ Единая проекция модульных артефактов:** `moduleArtifactSet` (`modules/artifacts.hpp`) — ЕДИНСТВЕННЫЙ
  источник набора `.hppt`/`.cppt` (фильтр главного/незагруженных, формулы путей, `hasOutOfLineDefinitions`).
  Генерация (`generateModuleOutputs`) и `--emit-module-deps` читают её; второй обход модулей запрещён (R1).
- **⚠ Артефакты stdlib-модулей — в подкаталоге сборки:** признак `loader.isStdlibModule` (scopeRoot ==
  корень stdlib) кладёт `.hppt`/`.cppt` модуля в `kBuiltinModuleArtifactSubdir` (`builtin/`), убирая
  builtin-файлы из корня программы. `#include` остаётся по БАЗОВОМУ имени; доступность даёт include-путь
  `-Ibuiltin` (build.conf). Владелец признака «модуль из stdlib» — `ModuleLoader`.
- **⚠ Модульные юниты — codegen-проекции:** `lowerModuleUnit` — ЕДИНСТВЕННАЯ точка понижения тела
  модуля; из её HIR строятся ОБА артефакта — `<enc>.hppt` и `.cppt`. Заголовок получает КАЖДЫЙ модуль
  (в т.ч. declaration-only), `.cppt` — только при out-of-line определениях. Header публикует РОВНО
  экспорт-набор: forward остаётся forward, полное определение в интерфейсе — полностью; определение
  из тела за forward'ом интерфейса не подставляется, а также ТЕЛА generic/constexpr free-функций
  (`bodyMustBeInModuleHeader`); `HeaderArtifact::publishedDeclarations` — определения, которые `.cppt`
  не повторяет (иначе redefinition), и `.cppt` начинается с `#include` своего заголовка.
- **⚠ Заголовок — артефакт карты исходников (R40):** сохраняется тем же путём, что `.cppt`
  (`saveCppAndEmbedSourceMap`: `.src_map` рядом, байты карты в заголовок НЕ встраиваются — его
  включают клиентские TU). `ModuleOutputs::headerPaths` публикует пути `<enc>.hppt`; LSP регистрирует
  их для навигации из заголовка в `.src` владельца.
- **⚠ `emitModuleHeader` пропускает ЧУЖИЕ узлы** (`entry.node->module != idx` — реэкспорт): они живут в
  заголовке владельца, а в `.hppt` фасада попадают umbrella-`#include` заголовков владельцев.
- **⚠ Имя `.hppt` = `moduleHeaderFileName(moduleEncodedName(moduleLogicalName(idx)))`;** `modulePath()` — путь ФС, для формулы
  не годится (encoder вернёт пусто ⇒ EXPECT). `generateModuleOutputs` — публичный: его вызывают
  драйвер `builddriver`, `--emit-cpp` и LSP (иначе `#include` клиента не разрешается). Семантику повторно не
  запускаем: тело конвертирует ЗАГРУЗЧИК, `buildLoweredHir` идёт по готовым фактам главного прогона.

## Relations

- `module_loader` (экспорт-набор/проекции), `transpiler` (module_emit), `toolchain` (сборка),
  `pipeline/run` (главный прогон).
