# MEMORY.md

> scope: include/pipeline/modules
> role: persistent-memory
> last_reviewed: 2026-12-10
> review_period: 30

## Architecture

Модульные юниты (`modules/modules.cpp`): `buildModuleRoot`, `runModuleUnit`, `generateModuleOutputs`,
`runCppToFile`; артефакты агрегируются ПО ПАКЕТАМ — один `<pkg>.hppt` (объединённые интерфейсы) +
один `<pkg>.cppt` (объединённые определения) на пакет (program `<stem>`, stdlib `stdlib`).
Набор модульных артефактов — `moduleArtifactSet` (`modules/artifacts.hpp`):
`{index, sourcePath, isMain, isStdlib, hasOutOfLine}`; путь — свойство пакета, не модуля.

## Facts and invariants

- **⚠ Единая проекция модульных артефактов:** `moduleArtifactSet` (`modules/artifacts.hpp`) — ЕДИНСТВЕННЫЙ
  источник состава модулей пакетов (фильтр главного/незагруженных, `isStdlib`, `hasOutOfLine`). Генерация
  (`generateModuleOutputs`) и `--emit-module-deps` читают её; второй обход модулей запрещён (R1).
- **⚠ Один TU на пакет:** тела модулей `program` дописываются в ГЛАВНЫЙ `.cppt` (`m_program_cppt_idx`,
  backend-стадия с `CppTarget::deferSave`, запись одна); тела `stdlib` — в `stdlib.cppt`. Заголовок
  агрегируется из интерфейсных проекций модулей пакета, порядок — ОБРАТНЫЙ загрузке (зависимости раньше).
  Заголовок `main` эмитится из HIR прогона и с той же таблицей представлений, что `.cppt`.
- **⚠ Модульные юниты — codegen-проекции:** `lowerModuleUnit` — ЕДИНСТВЕННАЯ точка понижения тела
  модуля (главный модуль в `generateModuleOutputs` берётся из HIR прогона); из её HIR строятся интерфейс
  (в пакетный `.hppt`) и определение (в пакетный `.cppt`). Интерфейс публикует КАЖДЫЙ модуль (в т.ч.
  declaration-only); тело в `.cppt` — только при out-of-line определениях. Header публикует РОВНО
  экспорт-набор: forward остаётся forward, полное определение в интерфейсе — полностью; определение
  из тела за forward'ом интерфейса не подставляется, а также ТЕЛА generic/comptime free-функций
  (`bodyMustBeInModuleHeader`); `ModuleHeaderProjection::publishedDeclarations` — определения, которые
  `.cppt` не повторяет (иначе redefinition), и `.cppt` начинается с `#include "<pkg>.hppt"`.
- **⚠ Заголовок — артефакт карты исходников (R40):** сохраняется тем же путём, что `.cppt`
  (`saveCppAndEmbedSourceMap`: `.mapt` рядом, байты карты в заголовок НЕ встраиваются — его
  включают клиентские TU). Пакетный заголовок делит stem со своим `.cppt` → пишется с `write_src_map=false`.
  `ModuleOutputs::headerPaths` публикует пути `<pkg>.hppt`; LSP регистрирует их для навигации в `.src`.
- **⚠ `projectModuleHeader` пропускает ЧУЖИЕ узлы** (`entry.node->module != idx` — реэкспорт): они живут
  в пакетном заголовке владельца (в СВОЁМ пакете include подавляется, в чужом — `#include "<pkg>.hppt"`).
- **⚠ Имя заголовка пакета:** program = `rootModuleHeaderPath` (`<enc(модуль-корень)>.hppt`); stdlib =
  `kStdlibPackageHeaderName` (`stdlib.hppt`). `generateModuleOutputs` — публичный: его вызывают драйвер
  `builddriver`, `--emit-cpp` и LSP; ему передают `representations` и HIR прогона (главный заголовок).
  Семантику повторно не запускаем: тело конвертирует ЗАГРУЗЧИК, `buildLoweredHir` идёт по готовым фактам.

## Relations

- `module_loader` (экспорт-набор/проекции), `transpiler` (module_emit), `toolchain` (сборка),
  `pipeline/run` (главный прогон).
