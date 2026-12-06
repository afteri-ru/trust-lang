# MEMORY.md

> scope: include/syntax/parser
> role: persistent-memory
> last_reviewed: 2026-12-13
> review_period: 30

## Architecture

Bison-грамматика и `Parser`: сборка Term-дерева, восстановление после ошибок, прагмы/предопределённые
макросы в `GetNextToken`. Входы грамматики — `syntax/grammar/`.

## Facts and invariants

- **Dot-сигил (`DOTNAME`):** интерпретация грамматикой — владелец `grammar/MEMORY.md`. Здесь важно только
  следствие для `lval_obj: field`: `.x` без объекта парсится, но `NameResolutionPass` даёт
  `-Wfield-selector-without-object` (Error) вместо тихого `{}.at(...)`.
- **⚠ `%name` защищено от макроса (Parser):** `%` — ещё и бинарный остаток от деления `a%b`, поэтому слитный токен
  невозможен. `consumeMacroProtection` (вызывается макропроцессором ДО поиска макроса) не раскрывает
  NAME после ПРЕФИКСНОГО `%` (предыдущий токен перед `%` не завершает операнд) и держит защиту всей
  цепочки `%a::b`. `. %name` невалиден: нативного поля через точку нет.
- **Семантические ошибки разбора → `Severity::Error`, НЕ Fatal:** пайплайн (в LSP) продолжает на частичном
  AST. Fatal/throw — только ошибки безопасности.
- **⚠ Восстановление после синтаксической ошибки — на границах ОПЕРАТОРА и ЧЛЕНА КЛАССА:** `sequence: error` /
  `class_props: error` дают ПУСТУЮ `SEQUENCE` с диапазоном ошибки; накопленные операторы сохраняются.
  `yyerrok` НЕ вызывается; `sequence separator error` несовместима (S/R на `error`). Лимит ошибок — у
  `DiagnosticEngine`, `Parser` счётчик не ведёт; после лимита `YYABORT`.
- **⚠ Синтаксическая ошибка разбирается ПО ТОКЕНАМ (bison `parse.error custom`):** bison вызывает
  `report_syntax_error(yyctx)` → `Parser::reportSyntaxError`; диагностика выбирается по lookahead-токену
  (`symbol_kind`) и множеству ожидаемых (`yyctx.expected_tokens`), БЕЗ разбора текста bison-сообщения
  (старый `m.find(...)`-поиск подстрок удалён). Специфические случаи: `?` в позиции типа →
  `OptionalInTypePosition`; `MACRO_CONTEXT` → «missing ';' после DSL-конструкции» + fixit; `LPAREN` среди
  ожидаемых при lookahead `SEMICOLON`/`RBRACE` → `ArrayLiteralNeedsComma`; `AMP`/`PIPE`/`CARET` →
  `NaturalBitwiseForm` + fixit, а глиф со СМЕЖНЫМ `=` (`|=`/`&=`/`^=`) → `NaturalBitwiseCompoundAssign` +
  fixit `a = a .|. b` (текст LHS — из `m_expr_begin`, начало выражения после границы END/`;`/`(`/`,`/`=`/`:=`);
  составных битовых в языке нет, синтаксис НЕ расширяется); `TILDE` в позиции операнда → `NaturalBitwiseNot`
  + fixit `.~.`; `SEMICOLON` при ожидаемом `CREATE_NAME` → «incomplete member» + fixit `:= _`;
  `MODULE` при ожидаемом `S_YYEOF` → «extra module path». Иначе generic (`buildSyntaxErrorMessage`) кладётся в
  pending и выводится на первом реальном токене (`GetNextToken`) или в конце разбора (`ParseWithSource`);
  специфическое recovery-правило (`digits … template_args error` → `reportTypedLiteralCompareNeedsParens`)
  ГАСИТ pending. **Ловушка: токен `END` = symbol kind `S_YYEOF`** (в enum `symbol_kind` НЕТ `S_END`).
- **⚠ Ловушка позиции ошибки:** брать из `Parser::m_recent`, а НЕ `tokenStartOffset()`/`m_current_pos`:
  `GetNextToken` упреждающе буферизует термины, курсор «убежал» вперёд.
- **Унифицированная последовательность:** верхний уровень и вложенные блоки — из единого нетерминала;
  `AppendBlock` сохраняет границу области видимости (иначе объявления «протекают» в охватывающий скоуп).
- **⚠ `finally` — маркер `-->` ПОСЛЕ try/catch/else-блока:** `finally_part: FOLLOW block`; DSL `@finally` раскрывается в `-->`; отличие от `else` — первый токен (`,[...]` vs `-->`). Тело хранится в `m_left` try-терма (`TryCatchStmt::m_finally`), кодоген — RAII scope guard; `return/throw/break/continue` в теле — ошибка.
- **⚠ `class_props` — СОБСТВЕННЫЙ SEQUENCE-контейнер, НЕ связь через `m_right`:** `m_right` члена — его
  RHS/тело; связывать список членов через `m_right` нельзя (рвало тела методов/инициализаторы).
- **⚠ Forward-объявление класса:** `ELLIPSIS` — маркер в `m_sequence`; `native_class_fwd` — RHS любое имя
  (native с `%`). Dot-члены — dedicated `class_member` (ведущая '.' — экземплярный член), не общий
  `assign_lval`.
- **⚠ `tmpl_ctor` — явная конструкция шаблон-типа в позиции значения** (`:Box<Int32>(...)`): отдельное
  правило даёт РОВНО один дополнительный S/R на `type_class • LT`. Затрагивает только `:`-формы.
- **⚠ Лямбда: `LAMBDA`/`LAMBDA_CALL` — НЕ токены:** захваты в `m_sequence` (НЕ в `m_args` — туда позже пишутся
  параметры), параметры — `m_args`, тело — `m_right`. Форма `lambda(args)` грамматикой принимается ради явной
  диагностики. `[=]` и `[&]`/`[&*]`/`[&!]`/`[&?]` без имени принимаются отдельными продукциями `lambda_op`
  ради точной syntax-directed диагностики (неявный захват/маркер без имени).
- **`FILLING` — Kind `Filling` (класс `Sequence`);** правило `arg` общее для всех `args`.
- **Оператор-объявление — функция с СИСТЕМНЫМ именем** (dunder `_eq_`, `_getitem_` или литерал
  `` `==` ``, `` `[]` ``); прямых символов в грамматике нет. Отдельного операторного
  нетерминала нет. `funcname(`==`)` → `"_eq_"`. `SYSTEM_NAME` — литерал `` `...` ``; `EmbedExpr` —
  C++-вставка `{% ... %}`. Контракты едины для функций/методов/операторов.
- **⚠ Операторы проверки типов:** `<~`/`<~~` — ОТДЕЛЬНЫЕ лексерные токены `OP_COMPARE` (длиннейшее
  совпадение; обходят ловушку `:T<...` = шаблон-аргументы); `~~`/`~~~` — `OPERATOR_DUCK`; `~` — `TILDE`,
  он же БИНАРНЫЙ номинальный оператор (`OP_COMPARE`) вне позиции деструктора `~Name()`.
- **⚠ Наборы типов (`:A + :B`) — без новых конфликтов:** `type_set_expr: types | … PLUS types | … MINUS
  types`; RHS `::=` и inline `:(:A + :B)`. Ведущий `:` перед `(` ОБЯЗАТЕЛЕН (иначе конфликт с вызовом/словарём).
  Guard «`m_id = TYPE`» ОБЯЗАН исключать `TYPE_SET`.
- **⚠ Разделение decl/expr lvalue:** `lval_var` (expr_lvalue) не содержит `type_item`/`name types`;
  аннотированные цели объявлений живут в `assign_item` (`name types`, `:Type`, `ptr name types`),
  а `:Type(...)` доступен как rvalue через `rval_var: type_item`. По этой причине нужны явные
  `arg: name types` / `arg: ptr name types`.
- **⚠ Init-условие: единственная точка сборки — `makeCondPrefix`/`makeCondSeq`:** `cond_items`
  накапливает объявления в `SEQUENCE` (`makeCondPrefix`), затем `makeCondSeq` строит `INIT_COND`
  (`m_sequence` = объявления, `m_left` = финальное условие). Без объявлений `init_cond` возвращает
  САМ терм условия. Грамматика не дублирует сборку в действиях; `INIT_COND` — AST-only носитель
  (`Kind=InitCond`), конвертер распаковывает его в `m_init` + условие.
- **⚠ Границы унификации «аргументы vs шаблон»:** голое имя в `<>` — ТИП-аргумент, в `()` — ЗНАЧЕНИЕ; `args` и
  `template_args` не сводимы в один нетерминал без запрета голых выражений-аргументов.

## Relations

- `syntax/macro` (раскрытие до грамматики), `syntax/lexer`, `syntax/grammar`, `syntax/term/term.h`,
  `module_loader` (заголовок/интерфейс).
