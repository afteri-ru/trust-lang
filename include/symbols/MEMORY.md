# MEMORY.md

> scope: include/symbols
> role: persistent-memory
> last_reviewed: 2026-12-21
> review_period: 30

## Architecture

Символы и видимость имён: `SymbolTable` — фасад над internal-подкаталогами (`table/` — скоуп-стек и
арена синтетических символов, `decl/` — реестр объявлений и резолв, `import/` — сайты импорта,
`using` и namespace-алиасы); `SymbolIndex` — LSP-проекция объявлений. Потребители: `semantic` пишет,
`lsp` читает; кодоген таблицу НЕ читает.

## Facts and invariants

- **⚠ Модульный УРОВЕНЬ — `ScopeKind::ModuleRoot`, а НЕ глубина стека:** без `ModuleNode` им становится
  ПЕРВЫЙ вложенный скоуп; `moduleRootNode()` без `ModuleNode` = 0 (global). Детали — `table/MEMORY.md`.
- **⚠ Объявленные namespace-области — `SymbolTable::declareNamespaceScope/hasNamespaceScope`:** явный
  реестр полных trust-путей (`a`, `a::b` для `a::b::`); владелец факта для семантической ошибки
  «тип с именем namespace-области в той же области» (обратное — extension-namespace — разрешено).
- **⚠ `ScopeStack` persistent:** `pop()` закрывает скоуп, но не удаляет объявления; `Symbol*` переживает
  `pop()`/move. Вход/выход — только `enterScope`/`exitScope`.
- **⚠ Definition-site резолв ([call.scope-aware-bounds]):** `SymbolTable::resolveInDeclarationScope(decl, name)` — направленный read-only резолв в лексической области объявления: `ScopeStack::enclosingScopeOf` (родитель скоупа-создателя `decl`, иначе узел символа) + `LookupCursor` (временный путь в `ScopeStack::m_lookupOverride`; `lookupDepth/lookupAt/lookupNodeAt`), для импортированного объявления без скоупа в прогоне — экспорт-поверхность модуля объявления. Второго резолвера/хранилища нет.
- **⚠ Ключ type-scope члена (`Type:: { f(...) }`, [call.single-resolver]/[fact.canonicalizer]):** `<typeScopeNamespace>::<memberName>` кодирует ЕДИНЫЙ владелец `SymbolTable::resolveTypeScopeMember(ownerDecl, typeScopeNamespace, memberName)` (область объявления типа-владельца; без узла — активная область). Потребители (`extension_lookup`, `bound_extensions`) передают область+короткое имя, а не склеивают квалифицированное имя ([fact.owner]).
- **⚠ Экспорт-поверхность, forward→определение и канон объявления — `decl/MEMORY.md`;** привязка сайта
  импорта, `ImportSite`, `using`, namespace-алиасы и неоднозначность — `import/MEMORY.md`. Правило
  видимости — `types/names.hpp`; перегрузка — `types/call.hpp`.
- **⚠ Module-aware видимость — ПОЛЕ ключа `StorageKey`:** private/import-hidden несут модуль,
  `ModuleExport` — ИДЕНТИЧНОСТЬ, плоский `Exported` — ПРИВЯЗКА сайта; `declarationStorageKeys` — единая
  таблица видимости, ключи интернируются.

## Decisions

- `semantic` пишет через `SymbolTable`, `lsp` читает `SemanticModel` (символы/видимость); кодоген читает
  факты AST, а не таблицу.

## Relations

- `symbols/decl`, `symbols/import`, `symbols/table`; `types/names`; `types/call`; `location` (`DeclId`);
  потребители — `semantic`, `lsp`, `pipeline`.
