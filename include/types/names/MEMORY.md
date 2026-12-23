# MEMORY.md

> scope: include/types/names (+ src/types)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Домен имён типов: структурный ключ видимости, правило «видно ли имя с сайта импорта и под каким ключом»,
индекс имён. Публичный доступ — umbrella `types/names.hpp`.

## Facts and invariants

- **⚠ `siteVisibilityOf`/`siteKeysFor` — ЕДИНСТВЕННЫЙ владелец правила видимости сайта:**
  `Private` → единственный module-local ключ; `Protected` без доступа группы → `NotVisible`.
- **⚠ `TypeNameIndex` ключует привязки `StorageKey` для ВСЕХ именованных видов:** ключ СТРУКТУРНЫЙ
  (`{VisibilityClass, ModuleIndex, namespacePath, name}`), текст в ключ не кодируется. Идентичность
  экспортируемого типа — `ModuleExport` (модуль в ключе); ПЛОСКИЙ ключ — привязка сайта импорта.
  Встроенные имена — ОТДЕЛЬНЫЙ процессный домен (`BuiltinTypeCore`): `findType(StorageKey)` ищет
  пользовательский реестр, затем — только для `Exported` без namespace — встроенные.
  `hasCppTypeInScope(scopePath, name)` — scope-aware предикат extension-namespace (пользовательский
  C++-тип в области; исключает builtin/native/private/protected).
- **⚠ `nominalCppName` квалифицирует имя ТОЛЬКО namespace-путём типа** (модуль в C++-имя НЕ входит —
  ABI прозрачен; изоляция типов — области имён программиста). `declareRecord` идемпотентен ТОЛЬКО в
  пределах одного файла (другой файл ⇒ другой `TypeId`, а не `duplicate type name`);
  `reserveTypeName`/`reportDuplicateTypeName` — ЕДИНСТВЕННАЯ точка дубликат-диагностики.
- **⚠ Класс видимости имеет ЕДИНСТВЕННЫЕ предикаты** (`switch` без `default`): новый перечислитель обязан
  ломать сборку (`-Werror`), а не тихо менять LSP/проекции.
- **Целевая C++-орфография контейнеров в `types` не хранится:** «унификация с `:Vector`/`:Array`» — по
  целевому C++-имени шаблона (`cppTemplate` из `.src`, [target.facts-owner]); здесь только языковые имена.

## Relations

- `module_loader` (данные сайта), `symbols` (применение решения), `utils::ImportMasks` (разбор масок),
  `types/registry` (индекс имён).
