# MEMORY.md

> scope: include/syntax (public API)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Scanner (Flex) → Macro → Parser (Bison) → Term-дерево. Раскрытие макросов — НЕ отдельная стадия: лексер
подаёт термины в буфер, `Macro` раскрывает их до грамматики. Прагмы/предопределённые макросы —
`PredefMacroResolver`/`PragmaEvaluator`; `Macro` — реестр скоупов. ЕДИНСТВЕННЫЕ источники списков
макросов/прагм — x-macro (`predef_macro_x.hpp`, `pragma_macro_x.hpp`).

| internal-подкаталог | ответственность |
|---|---|
| `syntax/parser/` | грамматика, recovery, узлы Term |
| `syntax/macro/` | макропроцессор, DSL-скоуп, прагмы, контекст-макросы |
| `syntax/lexer/` | правила Flex, лексемы, литералы, EOF, правила идентификаторов |
| `syntax/grammar/` | вход генератора парсера, контракты (`GRAMMAR.md`, `SYNTAX.md`) |
| `syntax/term/` | Term-дерево (`TERMS` — единственный источник `TermID`) |

## Facts and invariants

- **⚠ Парсер не зависит от `session` (R34):** `Parser`/`Macro`/`Scanner`/`PredefMacroResolver`/
  `PragmaEvaluator` принимают порт `ParserServices{diag, source, opts, strings, moduleResolver, macro,
  currentParseModule}` (`syntax/parser_services.hpp`), собираемый владельцем. `Parser` делает `strings`
  АКТИВНЫМ пулом на время существования — доки/тексты разбора принадлежат прогону (E9). Доки макросов
  пишутся через sink-и, регистрация — `recordMacro`-sink. Ребро `syntax→session` запрещено гейтом.
- **⚠ Имя entry-функции — ЕДИНСТВЕННАЯ формула `moduleEntryIdent(logical)`** (`location/module_name.hpp`):
  её строит DSL-макрос `main`, её же передаёт `Pipeline`; при расхождении `_main.cppt` не найдёт функцию.
- **⚠ Корутина — атрибут `@[coroutine]`, а НЕ `co_*`-операция:** `AWAIT`/`YIELD` — реальные термы:
  `AWAIT` → `AwaitExpr` (выражение), `YIELD` → `JumpStmt`/`CoroutineYield`; `WHEN_ALL`/`WHEN_ANY` — термы
  комбинаторов (класс `Sequence`, kind `WhenAll`/`WhenAny`). Проверки (guard `@[coroutine]`, ожидаемый
  тип) — семантика; форма `co_return`/`co_yield` и метки — `types`, `transpiler/emit`, `stdlib/core/async`.
- **Dot-сигил, документирующие комментарии, заголовок файла и MODULE-сайт — грамматика/лексер**
  (`grammar/MEMORY.md`, `lexer/MEMORY.md`); `MODULE`-индексы и интерфейс — `module_loader`.
- **API текста Term (`getText()`/`setTextOwned`/`mutableText`) и независимость текста от range —**
  `term/MEMORY.md`.

## Relations

- `ast` (TermToAstConverter), `module_loader` (индексы/интерфейс), `utils` (trace/strings),
  `location` (module_name), `attrs` (builtin-атрибут `optional` для нормализации `?`); детали — MEMORY
  подкаталогов.
