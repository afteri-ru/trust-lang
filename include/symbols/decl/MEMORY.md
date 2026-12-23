# MEMORY.md

> scope: include/symbols/decl
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

`DeclarationRegistry` (записи объявлений), `ModuleSurface` (экспорт-поверхность), `ModuleContext`,
`NameResolver` (резолв и видимость).

## Facts and invariants

- **⚠ Экспорт-поверхность:** только объявления МОДУЛЬНОГО уровня с квалифицированным ключом (функция/
  тип/анонимный блок не входят), ключ не `FilePrivate` и `key.module` пуст/равен модулю. Реэкспорт —
  только `m_reExported`, ТРАНЗИТИВЕН; `hasNamespace` учитывает оба набора.
- **⚠ forward→определение типа — отдельный путь:** `isForwardDeclaration` считает TypeDecl
  определением, поэтому `declareOrComplete` тип не завершает; `completeTypeDeclaration` обновляет
  записи скоупа с тем же TypeId и поверхность. `isExportImplementation` клиенту не публикуется.
- **⚠ Полнота сущности — производный факт символа, НЕ узла:** вид определения (`body`/`forwardedTo`/
  `Forward`/`_`) — свойство AST-узла; «у сущности есть определение» получается слиянием редеклараций
  (`DeclResult::Completed` заменяет представителя). Цепочка редеклараций (`previous`) намеренно НЕ вводится:
  авторитет решения — регистрация, а AST клонируется/пересоздаётся.
- **⚠ Default-владелец при `Completed`:** `CallableParamInfo::defaultsDecl` перегруженной записи берётся
  из FORWARD-объявления (оно владеет выражениями), а не только `hasDefault` — C++-default/аксессор
  эмитится в прототипе, определение его не повторяет.
- **⚠ Канон объявления — факт ЭТОЙ зоны, записываемый при `Completed`:** узел forward-объявления из записи
  перегрузки ИСЧЕЗАЕТ, поэтому связь «id forward → id определения» фиксируется в момент завершения
  (`std::map<DeclId,DeclId>`, не цепочка). Аксессор `canonicalDeclOf(DeclId)` — единственный путь чтения;
  нужен потребителям, работающим с клоном AST (HIR): таблица ссылается на AST-узлы, клон — нет.
  Второго хранилища канона не заводить ([fact.owner]).
- **⚠ Резолв экспорта ЧУЖОГО модуля — только `NameResolver::findExported`:** идентичность → `m_reExported` →
  `m_declarations`; видимость — плоская привязка либо конфликт (`Scope::ambiguous`); `maskBypass` — лишь
  диагностика; локальное имя ссылку НЕ затеняет.
- **⚠ `ExportRecord::symbol` — невладеющий `Symbol*`** (владелец — `ScopeStack`: узел скоупа живёт
  до конца прогона): набор перегрузок пополняется в том же объекте и сразу виден поверхности;
  поверхность — единственное хранилище записей.
- **⚠ Квалифицированное имя внутри активного namespace-блока (`Ns::f` из `Ns:: { ... }`):**
  объявления блока до выхода из него лежат в block-scope под коротким именем (перенос в корневой
  скоуп — на `exitScope`), поэтому `NameResolver` после прямого поиска пробует namespace-relative
  резолв по активному стеку скоупов (совпадение накопленного пути namespace-области с префиксом
  имени). Не вводить вторую регистрацию символа под квалифицированным ключом ([fact.owner]).
- **⚠ КРОСС-модульные одноимённые ФУНКЦИИ образуют набор перегрузок, а не «дубль объявления»:**
  `DeclarationRegistry::hasConflictingDeclaration` НЕ считает конфликтом пару FuncDecl×FuncDecl из РАЗНЫХ
  модулей, занявшую общий (плоский) ключ (иначе кросс-модульный `_eq_` для `std::pair` и `std::map` ломает любой
  прогон с `map`). Идентичность перегрузок (дубли/forward-completion/native-collision по `kOverload`/`kInterop`)
  решает per-key `declareOrCompleteInScope`. **Private vs exported одного имени В ОДНОМ модуле — по
  дубль** (`private_same_module_duplicate`, `global_vs_private_duplicate`); не-функции на общем ключе
  конфликтуют как прежде. Плоский ключ иностранного модуля — неоднозначность видимости, не дубль.

## Relations

- `symbols/table`, `symbols/import`, `module_loader` (экспорт-набор), `types/site_visibility`.
