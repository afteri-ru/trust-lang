# MEMORY.md

> scope: include/utils
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Общие утилиты; другие компоненты включают ТОЛЬКО корневые (публичные) заголовки, детали реализации — в
internal-подкаталогах (их MEMORY.md — по месту).

## Facts and invariants

- **⚠ ICE-канал — ЕДИНСТВЕННЫЙ путь внутренней ошибки:** `utils/ice.hpp`; `TRUST_ICE_KIND_LIST` — единственный
  источник `Kind` и его текстовых меток (x-macro, ручная стрингификация enum запрещена).
  `EXPECT/INVARIANT/FAULT/FAULT_ID/UNREACHABLE` формируют текст и публикуют его через
  `ContextProvider::publishIce` в `DiagnosticEngine` владельца ([diag.single-model]): CLI — Fatal, LSP — Error ([diag.ice-and-recovery]);
  без владельца — явный stderr-fallback. Публикация происходит ДО броска `InternalCompilerError`
  (`published()` запрещает повторную публикацию). `DEBUG_ASSERT` — только debug-предположение;
  `terminate` — для `noexcept`-зон.
  **⚠ Контекст-провайдер обязан быть непроваливающимся:** `describe()` читает только предикаты
  (`isLoaded`/валидность), а канал запрещает рекурсию (`providerContext` → `describe` внутри ICE
  даёт `<context unavailable: recursive ICE>`), иначе provider→EXPECT→provider — stack overflow.
- **⚠ `StringInterner` (пул строк):** append-only, адреса стабильны (`deque` + `unordered_set`);
  `internText()` пишет в АКТИВНЫЙ пул (`StringInternerScope`, thread-local). Вне компиляции —
  только по явному `ManualInternerScope` (процессный пул), иначе `EXPECT`: молчаливого fallback в
  процессный пул нет. Пул компиляции — per-Context без mutex; процессный — с mutex. Удалять записи
  НЕЛЬЗЯ (view инвалидируются); `owns()` — проверка владения.
- **`qualifyTrustName` живёт здесь, а не в `types/names.hpp`:** домен trust-имени нужен слоям
  НИЖЕ `types` (`ast`), и он обязан оставаться в одной точке.
- **⚠ Предикаты имён — ОДИН владелец `utils/strings.hpp`:** `isStaticName`/`isMacroName`/
  `isLocalName`/`isLocalAnyName`/`isTrustReservedName`/`isQualifiedName`; `IdentName`
  делегирует им, локальные `find("::")` в потребителях запрещены.
- **⚠ Прозрачный хеш строки — ОДИН `utils/string_view_hash.hpp`:** второй экземпляр (в `detail`
  интернера или локально) запрещён; ключи `unordered_map/set` по `string_view` используют его.
- **⚠ Путь в записи кеша — ОДИН `utils::cachePathOf`:** правило «относительно CWD» принадлежит формату
  `build_record.hpp`, writer (`pipeline`) и reader (`toolchain`) применяют его, а не свои копии.

## Relations

- Связь с языком: `syntax` (захват `@_DEBUG_`/`@_DEBUG_SCOPE_`) и `semantic` (дамп состояния).
- Отладочная диагностика целиком описана в корневом `MEMORY.md` и `utils/README.md`.
