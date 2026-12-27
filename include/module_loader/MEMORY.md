# MEMORY.md

> scope: include/module_loader
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Оркестрация загрузки и реестр модулей; предмет — только ИСХОДНИКИ. `parseSourceModule()` рекурсивно
вызывает Parser и сразу конвертирует Term→AST. Политика пути — `path/` (`module_path_policy`, без
`Context`), интерфейс/экспорт-набор — `interface/`, реестр модулей — `registry/`, сайты импорта —
`exports/`; поиск/извлечение пакетов — `PackageStore` (`package`). Загрузчик — единственная точка
фатального выхода и диагностики цикла.

## Facts and invariants

- **⚠ «Объявление задаёт сущность» — `ast/definitions.hpp` (`definesEntity`):** тело функции либо
  инициализатор переменной; `module_loader` и `pipeline` не пересобирают предикат. Тела record/class —
  отдельная форма (`isRecordTypeDecl`).
- **⚠ Заголовок модуля публикует forward+definition одной перегрузки ОДИН раз:** проекция
  `ModuleInterfaceFacts::headerDeclarations(sameOverload)` (public-экспорт + protected).
- **⚠ Модуль объявления:** `stampModuleLevelNode` ставит `module` ТОЛЬКО объявлениям уровня модуля.
  Модуль — группировка, не namespace: импорт вставляет объявления в ТЕКУЩИЙ скоуп; повторная
  регистрация того же узла идемпотентна.
- **⚠ `syntax`/`ast` НЕ зависят от `module_loader`** — только `module_api/module_resolver.hpp`
  (`no_module_loader_guard`).
- **⚠ Маски — `utils::ImportMasks`:** единственный парсер/матчер; РЕШЕНИЕ видимости — `types/names.hpp`,
  проекция сайта — ДАННЫЕ. Несовпавшие — `-Wunmatched-mask`, пустой — `-Wempty-import`.
- **⚠ Пакетная идентичность — из логического имени** (`packageNameOf`); пользовательские/провайдерские
  пакеты — исходники, версия тулчейна не гейт (версии/зависимости — `trust-pm`); ресурсные пакеты
  проверяются на provenance в `package` ([representation.versioned-with-compiler]).
- **⚠ Заголовок модуля НЕ содержит имени пакета:** контракт — путь ОТНОСИТЕЛЬНО scope root; пакетную
  квалификацию добавляет загрузчик (`\\\pkg\<путь>` — домен `_::` и различие одинаковых путей разных
  пакетов).
- **⚠ `--stdlib` = корень распакованного stdlib в путях ПОИСКА модулей:** модули адресуются коротко
  (`\std();`), `--no-stdlib` корень убирает; пакетный префикс остаётся вторым способом адресации.
  Корень регистрируется `setStdlibRoot`; `isStdlibModule(index)` = «scopeRoot модуля == корень stdlib»
  (оба канонизированы). Признак читает `pipeline` для размещения builtin-артефактов в подкаталоге.
- **⚠ Идентичность — логический путь:** заголовок либо сохранённый путь от scope root; ФС повторно не
  читается. Заголовок `\path;` — статический контракт, без него импорт — ошибка.
- **Раздельная компиляция:** `.cppt` — при out-of-line определениях ЛИБО record, скрытом forward'ом; имя
  `<stem>-<md5[0..12]>.cppt`; `@[include@]`/`@[link@]` — в TU импортёра.

## Decisions

- **⚠ Интерфейс модуля НЕ сериализуется между прогонами:** факты пересчитываются каждый запуск;
  повторный `--run` коротко замыкается `toolchain::runCacheValid`. Сводка интерфейса (P3) — только при
  по-юнитовой/инкрементальной сборке.

## Relations

- `syntax` (Parser/import), `session` (`ModuleResolver`), `pipeline` (владелец, build.conf),
  `package` (tar, `verifyPackage`), `transpiler` (факты из `part.projection->exports`); детали —
  `interface/MEMORY.md`, `path/MEMORY.md`, `registry/MEMORY.md`.
