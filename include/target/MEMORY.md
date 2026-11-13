# MEMORY.md

> scope: include/target
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

`TargetContract` — per-run владелец целевых C++-фактов (вне языковой модели): `TargetInfo` (целевая
платформа: triple, стандарт C++, features, провайдер сборки), `DeclCppFacts`
(C++-имя/суффикс объявления), `TypeCppFacts` (`TypeId → {cppName, preprocIncludes, libs, cppTemplate}`),
`MethodDelegates` (делегаты нативных методов), таблица рантайм-символов (`runtime_symbols.hpp`).
Порт — `Context::target()`/`Context::declCppFacts()` (невладеющий, внедряет `Pipeline`). Компонент не
зависит от `types`/`ast`.

## Facts and invariants

- **⚠ `TargetInfo` — единственное представление целевой платформы (R1/R37/E20):** значения (triple/стандарт
  C++/features/провайдер) считаются ОДИН раз при создании контракта
  (`pipeline/run/target_options.hpp` → ctor `TargetContract`) и хранятся у владельца; стадии бэкенда читают
  `BackendRequest::target->targetInfo()`, сборка — `Pipeline::targetContract().targetInfo()`. Копий в
  артефактах/`PipelineOpts` нет; `kDefaultCppStandard` — единственный источник стандарта.
- **⚠ Хранилища целевых фактов НЕ очищаются `TypeSystem::reset()`:** контракт привязан к прогону
  (`Pipeline` создаёт новый `TargetContract` на каждый запуск), а не к реестру типов; `DeclId`/`TypeId`
  детерминированы, повторный прогон переписывает те же ключи. **Следствие:** провайдерские определения
  не «протекают» между запусками, т.к. каждый запуск получает свежий контракт; `reset()` реестра их не
  трогает.
- **⚠ `TypeCppFacts`/`DeclCppFacts`/`MethodDelegates` — единственные владельцы (R1):** адресация тип-фактов —
  по каноническому ключу `TypeStore::cppFactsKeyOf` (чистый предикат в `types`); seed интринсиков засевает
  `Pipeline` из `builtinCppSeed()`, `hasUser` отличает пользовательскую реализацию от seed. Строка seed с
  `cppTemplate` (например `Optional → std::optional`, `#include <optional>`) заполняет `CppTypeFacts::cppTemplate`. Читатели:
  порт кодогена `transpiler/type/TypeCppFactsView` (карта + языковые предикаты адресации) и отдельный путь
  семантики через `Context`. Второго хранилища нет.
- **⚠ Include значения-функции (`std::function`) — целевой факт контракта:** `TargetContract::functionValueIncludes()`;
  кодоген (`TypeCppFactsView::preprocIncludesOf`) читает только этот аксессор.
- **⚠ C++-кодек имени — здесь, а не в языковой модели (R37/R5):** `cppOperatorName` (написание
  `operator<sym>`) — единственная реализация C++-формата оператора. Множество операторов — `types`;
  `target` не знает `TypeId` (ребро `target→types` не вводится). Генерации суффиксов/манглинга имён
  нет: C++-имена различает C++-ABI.
- **⚠ Унификация с `:Array` — целевой предикат `TargetContract::isArrayUnifiedTemplate`:** написания
  `std::vector`/`std::array` (mutable/const представление Array) — факт C++-бэкенда (R37); `types`
  орфографию контейнеров не хранит.

## Decisions

- **`TargetContract` — контракт C++-бэкенда, а не «единственной цели навсегда»:** платформенная часть
  (`TargetInfo`: triple/features/provider) отделена от C++-фактов (`DeclCppFacts`/`TypeCppFacts`/
  `MethodDelegates`/runtime symbols). LLVM-бэкенд вводит свой контракт с тем же портом `Context::target()`;
  C++-факты он не наследует (E20/R37).
- Целевые C++-факты вынесены из `types`/`ast` в `target`: языковая модель
  целевых фактов не хранит; `types` не зависит от `target` (R34); C++-рендеринг — `transpiler`.

## Relations

- Порт: `session::Context::target()`; владелец: `pipeline::Pipeline`; читатели: `transpiler`
  (`TypeCppFactsView`), `semantic`.
