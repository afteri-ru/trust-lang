# MEMORY.md

> scope: include/location
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Header-only: примитивы позиций и идентификаторов файлов, параметризованные **тегом пространства** —
builder-space `MapperFile` vs reader-space `ReaderFile`. Используется `diag` и всеми, кто оперирует
файлами/позициями. Зоны: strong-type идентичности модуля (`ModuleIndex`) и объявления (`DeclId`: `ownerHash`
модуля + ordinal; [identity.declaration-determinism]); единая формула C++-имени модуля (encoder + `ModuleNameLookup`) — см. Facts.
Зависит только от `utils`; нижестоящих компонентов нет.

## Facts and invariants

- **`ModuleIndex` — strong type, `kInvalid` ≠ 0:** `{0}` — валидный главный модуль, поэтому
  «модуля нет» выражается только `ModuleIndex::invalid()`/`isValid()`.
- **⚠ Один encoder имени модуля:** `encodeModuleNameForIdent` (+`moduleEntryIdent`,
  `moduleEncodedName`) — тип scope входит в имя (`m_` группа, `p_` пакет), `_`→`__`; повторять
  формулу в других компонентах запрещено. `moduleEncodedName` ПУСТ для неимпортируемого юнита
  (headerless root). Имя модуля — база имени entry-функции `<enc>_main_` и модуль-уникального суффикса
  внутренних C++-имён; в C++-СИМВОЛ оно НЕ входит (ABI прозрачен относительно C++; изоляция — области имён
  программиста). ЕДИНСТВЕННЫЙ владелец имён/расширений генерируемых артефактов — здесь:
  `moduleHeaderFileName`/`translationUnitFileName` и константы `kModuleHeaderExtension` (`.hppt`),
  `kTranslationUnitExtension` (`.cppt`), `kSourceMapExtension` (`.mapt`). Заголовок пакета программы —
  `moduleHeaderFileName(<enc(модуль-корень)>)` (`<enc>.hppt`); пакет stdlib — `kStdlibPackageName` даёт
  `stdlib.hppt`/`stdlib.cppt` общей формулой. Повторять формулу/расширения вне владельца запрещено.
- **`ModuleNameLookup` — невладеющий провайдер** логического имени; реализация — `ModuleResolver`.
- **⚠ `DeclNodeIndex` (`decl_node_index.hpp`) — производный индекс `DeclId → узел`:** заполняется
  владельцем `DeclId` (`assignDeclarationIds`); хранится в `Context` один прогон, ASТ не копирует ([fact.owner]).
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
- Упаковка `uint32_t`: бит 31 — флаг выходного файла; входной файл 10 бит index (1..1023) + 21 бита
  offset (~2MB); выходной 7 бит index (0..127, ровно 128 файлов) + 24 бита offset (~16MB). Границы
  зафиксированы `static_assert`/`EXPECT`. **⚠ Выходной индекс хранится НАПРЯМУЮ** (не `index+1`):
  флаг бита 31 уже отличает валидный выходной raw от «невалидного» `raw==0`, поэтому 7 бит дают ровно
  128 выходов; входной — `index+1`.
- **⚠ Порядок `RangeType` — begin, затем end:** `operator<=>` обязан согласовываться с `operator==`
  (`(a <=> b) == 0` ⇔ `a == b`); иначе диапазоны с одинаковым началом считались бы эквивалентными при
  разных концах, и `std::sort` зависел бы от порядка входа.
- Значения — POD, передаются по значению, не владеют ничем.

