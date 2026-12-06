# MEMORY.md

> scope: include/location
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

Header-only: примитивы позиций и идентификаторов файлов, параметризованные **тегом пространства** —
builder-space `MapperFile` vs reader-space `ReaderFile`. Используется `diag` и всеми, кто оперирует
файлами/позициями. `module_index.hpp` — strong-type идентичности модуля (`ModuleIndex`, `kInvalid`);
`decl_id.hpp` — strong-type идентичности объявления (`DeclId`: `ownerHash` модуля + ordinal; R23);
`module_name.hpp` — единая формула C++-имени модуля (encoder + `ModuleNameLookup`), см. Facts.
Зависит только от `utils`; нижестоящих компонентов нет.

## Facts and invariants

- **`ModuleIndex` — strong type, `kInvalid` ≠ 0:** `{0}` — валидный главный модуль, поэтому
  «модуля нет» выражается только `ModuleIndex::invalid()`/`isValid()`.
- **⚠ Один encoder имени модуля:** `encodeModuleNameForIdent` (+`moduleEntryIdent`,
  `moduleEncodedName`) — тип scope входит в имя (`m_` группа, `p_` пакет), `_`→`__`; повторять
  формулу в других компонентах запрещено. `moduleEncodedName` ПУСТ для неимпортируемого юнита
  (headerless root). Имя модуля — только база имени заголовка `<enc>.hpp` и entry `<enc>_main_`;
  в C++-СИМВОЛ оно НЕ входит (ABI прозрачен относительно C++; изоляция — области имён программиста).
  `kBuiltinModuleArtifactSubdir` (`"builtin"`) — подкаталог сборки для артефактов stdlib-модулей;
  include-путь на него даёт build.conf, `#include` остаётся по базовому имени.
- **`ModuleNameLookup` — невладеющий провайдер** логического имени; реализация — `ModuleResolver`.
- **⚠ `DeclNodeIndex` (`decl_node_index.hpp`) — производный индекс `DeclId → узел`:** заполняется
  владельцем `DeclId` (`assignDeclarationIds`); хранится в `Context` один прогон, ASТ не копирует (R1).
  Адресация default-выражений объявления по id — только через него.
- **⚠ `DeclId`-домен — 32-битный хеш логического имени:** два РАЗНЫХ имени могут дать один
  `ownerHash`, а это молчаливое слияние ключей `DeclCppFacts` двух модулей. Коллизию проверяет
  загрузчик (`declarationOwnerHashCollision` → ICE); одинаковое имя коллизией не является.
- **`isValidModuleLogicalName` — единый валидатор логического имени модуля** (1–3 ведущих `\`,
  компоненты через `\`, строчные латинские/цифры/`_`, без пустых компонентов и краевых `_`);
  живёт здесь, чтобы `module_loader` не зависел от `syntax` ради этой проверки.
- **⚠ Headerless-программа (root без заголовка) валидируется по тому же правилу компонента:** stem
  файла проецируется в C++-идентификатор entry (`<stem>_main_`), поэтому проверяется
  `isValidModuleNameComponent` (общий владелец правила); иначе — диагностика (`InvalidProgramStem`),
  а не невалидный C++.

- **⚠ Ключевой инвариант — разные смыслы offset'ов у `Mapper*` и `Reader*`:** `Mapper*` — offset
  относительно **body** выходного файла (builder-space); `Reader*` — относительно **полного
  содержимого** (prepend + body). `packed`-представление идентично, поэтому смешение пространств
  скрыто на битовом уровне. Компилятор запрещает неявное смешение через `Tag`-маркер (кросс-теговая
  конверсия — только `explicit`-конструктор / `static_cast`).
- Упаковка `uint32_t`: бит 31 — флаг выходного файла; входной файл 9 бит index (1..511) + 22 бита
  offset (~4MB); выходной 5 бит index (1..31) + 26 бит offset (~64MB). Границы зафиксированы
  `static_assert`/`EXPECT`.
- **⚠ Порядок `RangeType` — begin, затем end:** `operator<=>` обязан согласовываться с `operator==`
  (`(a <=> b) == 0` ⇔ `a == b`); иначе диапазоны с одинаковым началом считались бы эквивалентными при
  разных концах, и `std::sort` зависел бы от порядка входа.
- Значения — POD, передаются по значению, не владеют ничем.

## Decisions

## Relations
