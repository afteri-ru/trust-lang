# MEMORY.md

> scope: include/transpiler/module
> role: persistent-memory
> last_reviewed: 2026-12-27
> review_period: 30

## Architecture

Модульные юниты кодогенерации (`module/module_emit.cpp`): публикация заголовка модуля, out-of-line
определения, umbrella-заголовки фасадов. Полный контракт заголовка модуля и связь с `pipeline`
(`lowerModuleUnit`, `HeaderArtifact`) — `pipeline/MEMORY.md`.

## Facts and invariants

- **⚠ Внутренние (не экспортируемые) имена — модуль-уникальный СУФФИКС, а не anonymous namespace:**
  `CppEmitContext::internalNameSuffix(ModuleIndex)` = `$$<enc>`; применяется в объявлении
  (`decl_func_emit`/`decl_var_emit`/`type_decl_emit` для file-private) И во ВСЕХ ссылках (`visit_Ident`,
  `expr_call_emit` квалифицированный callee, `cpp_type_renderer::nominalCppName` для типов через
  `TypeCppFactsView::internalTypeSuffix`). Механизм `hiddenNamespaceDepth`/bare `namespace {}` УДАЛЁН.
  Признак типа — `isFilePrivate(TypeId)` (реестр), не AST-видимость узла (`__::`-тип может иметь
  публичную visibility узла). Без этого одноимённые внутренние символы модулей столкнулись бы при их
  агрегации в один TU.
- **⚠ Артефакты модулей агрегируются ПО ПАКЕТАМ (один `.hppt` + один `.cppt` на пакет):**
  `generateModuleOutputs` эмитит ОБЪЕДИНЁННЫЕ интерфейсы и определения модулей пакета: program
  (`<stem>.hppt`/`<stem>.cppt`) и stdlib (`stdlib.hppt`/`stdlib.cppt`). Тела пользовательских модулей
  дописываются в главный TU (`m_program_cppt_idx`, backend-стадия с `CppTarget::deferSave`, запись одна);
  stdlib-тела — в `stdlib.cppt`. Сайт импорта включает заголовок ТОЛЬКО КРОСС-ПАКЕТНО
  (`CppTarget::packageHeaderOf`); собственный `.cppt` пакета (в т.ч. одно-модульный) начинается с
  `#include "<pkg>.hppt"` — объявления определены один раз в заголовке.
- **Сайт импорта — `#include`, не forward-decl:** C++-объявления клиента публикует заголовок модуля;
  экспорт-набор нужен только для имя-зависимых фактов (native-import, stack-check). Сопоставление с
  AST-узлами заголовка — по `node->origin` (fallback — сам узел), TermPtr-сопоставления нет.
- **⚠ Экспорт-набор заголовка — только VarDecl/FuncDecl/TypeDecl:** отбор делает `pipeline`
  (C++-плагин: `backend_plugins/cpp_plugin.cpp`); иной kind в `emitImportScope` — `faultUnexpectedKind` (объявление в заголовке
  обязано быть эмитировано; тихий пропуск молча ломал бы заголовок).
- **⚠ Заголовок публикуемого типа отдаёт только ПРОТОТИП;** определение печатает `.cppt` как out-of-line
  (`Owner::name`, default-аргументы не повторяются). В заголовке тело остаётся ТОЛЬКО когда его нельзя
  вынести: член шаблонного record, шаблонный метод, `@[comptime@]` (`methodBodyMustBeInHeader`). Если
  такое тело ссылается на `__::`-символ, это Trust-диагностика (anonymous namespace `.cppt` невыразим
  в `.hppt`).
- **⚠ Инстанциация шаблона уникальна по построению ([identity.two-domains]/[artifacts.source-map]):** определение шаблона/члена шаблонного
  record эмитится в ЗАГОЛОВОК модуля (см. `methodBodyMustBeInHeader`), т.е. как C++-шаблон; при
  использовании одной специализации из нескольких TU C++ ODR-сливает её — дублей определений нет.
  В `.cppt` инстанциации не выносятся. Явных инстанциаций/специализаций в языке нет
  (`TemplateSpecializationKind::kExplicitSpecialization` — резерв, не выставляется).
- **Проходы заголовка (порядок):** forward-декларации генерируемых классов → переменные/константы
  модуля (`kModuleVars`: объявляются ДО типов, которые используют их в инициализаторах) →
  определения типов → прочее (функции).
  Forward нужен, когда сигнатура члена ссылается на тип ниже в том же заголовке (`std::string::toWide` →
  `std::wstring`); эмитится только для реализаций builtin с генерируемым классом; C++-имя forward'а выводится
  тем же кодеком, что и у определения (единый путь вывода C++-имени).
- **⚠ Пустые namespace-обёртки не эмитятся:** проходы заголовка (`emitImportScope`) и
  `emitNamespaceScope` открывают `namespace` только при непустом (непробельном) теле; иначе
  обёртка/отступ откатываются `CppEmitContext::discardWhitespaceOnly`/`SourceMapWriter::outputTruncate`.
  Отступ открывающей/закрывающей строки — уровень ВНЕШНЕЙ области (снимается до push scopeStack).
- **Заголовок фасада (реэкспорт) — umbrella:** `#pragma once` + `#include` заголовков
  реэкспортируемых модулей, собственных объявлений не содержит.
- **⚠ Интерфейс эмитится один раз — в ПАКЕТНОМ заголовке:** `.cppt` использует его через `#include`
  (`selfHeaderInclude` у каждого пакетного `.cppt`, включая одно-модульный).
- **⚠ Диапазон объявления мапит только заголовок:** признак — `forwardDeclOnly` (эмиссия заголовка) либо
  отсутствие `selfHeaderInclude` (юнит без своего заголовка). Иначе запись стека создаётся без range-mapping
  (`mapStart(..., recordRange=false)`): остаются name-mapping идентификаторов и диапазоны тел ([artifacts.source-map]).
- **⚠ Областные `@[include@]`/`@[link@]` эмитятся ЗАГОЛОВКОМ модуля всегда, когда эмитится область:**
  `emitImportScope` ставит `ScopeIntegrationGuard` И вызывает `collectInclude`/`collectLinkLib` области —
  иначе НАТИВНЫЕ импорты-функции (не порождающие C++-объявление, поэтому не «активирующие» include через
  `collectInclude` своего объявления) теряли бы заголовок области. `@[include@]` области ОБЯЗАН применяться
  к каждому объявлению области (в т.ч. к нативным импортам); вызывающий модуль получает заголовок через
  `#include` заголовка модуля-владельца. (Раскрытие включается в заголовке, не через collectInclude на сайте вызова.)

## Relations

- `pipeline` (владелец модульных юнитов и артефактов), `transpiler/emit` (декларации внутри юнита),
  `module_loader` (экспорт-набор/проекции), `ast` (`origin`).
