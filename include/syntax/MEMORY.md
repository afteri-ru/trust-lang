# MEMORY.md

> scope: include/syntax (public API)
> role: persistent-memory
> last_reviewed: 2026-12-09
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
| `syntax/genlexer/` | генератор DFA-лексеров: описание `.l` → TrustLang-модуль лексера (`trustc --emit-lexer`) |
| `syntax/term/` | Term-дерево (`TERMS` — единственный источник `TermID`) |

## Facts and invariants

- **⚠ Квалифицированное имя (`a::b`) НЕ раскрывается keyword-макросом:** макропроцессор
  (`ExpandTermMacro`, `macro.cpp`) сопоставляет макрос только с НЕквалифицированным именем (проверка
  `parser.m_prev_emitted == NAMESPACE` до поиска макроса). Так `std::swap` — обращение по `::`
  (нативная функция), а bare `swap(a, b)` раскрывается keyword-макросом `swap` (`:=:`). Правило —
  о КВАЛИФИКАЦИИ имени (лексика/имена), не о «вызовах».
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
- **⚠ Генератор DFA-лексеров (`genlexer/`)** — публичный фасад `syntax/genlexer.hpp`
  (`emitLexerModuleFromFlexFile`), опция `--emit-lexer <lexer.l>` (вход — `.l`, не TrustLang; обрабатывается
  в `trustc` ДО `loadFile`). Таблицы автомата — единственное хранимое представление, чтение переходов только
  `transitionOf`; эмиссия даёт автономный TrustLang-модуль (шебанг, читает входной `.src` через рантайм-
  примитив `trust::readFile`, печатает `<текст>\t<TOKEN>` в лексическом порядке). Детерминизм — тест.


- **⚠ Вложенный тип в теле класса — продукция `COLON name_no_attr trust_cond_seq CREATE_TYPE
  type_def_rhs` в `class_member`:** ведущий `:` — маркер (в имя НЕ входит; LHS строится из `name_no_attr`
  без COLON), RHS — общий `type_def_rhs` (унификация с объявлением типа верхнего уровня). Форма через
  `type_class` (с сохранением `:`) давала +2 S/R и +4 R/R bison — отвергнута; явный `COLON name_no_attr`
  конфликтов не добавляет (COLON отличим от имён членов).

- **⚠ Короткая форма вида ссылки в типовом аргументе (`template_arg: ptr type_ref_core`):** `Optional<&*T>`,
  `Vector<&!T>` и т.п. — маркеры `&`/`&*`/`&?`/`&!` (нетерминал `ptr`, без `*`-take) прямо в `<...>` без
  ведущего `:`; строит TYPE-терм как `:&*T` (единый разбор вида ссылки — `ast/ref_syntax`). Эквивалент
  атрибута `Optional<@[reftype("shared")] T>`.

## Relations

- `ast` (TermToAstConverter), `module_loader` (индексы/интерфейс), `utils` (trace/strings),
  `location` (module_name), `attrs` (builtin-атрибут `optional` для нормализации `?`); детали — MEMORY
  подкаталогов.
