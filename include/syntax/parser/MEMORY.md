# MEMORY.md

> scope: include/syntax/parser
> role: persistent-memory
> last_reviewed: 2026-12-27
> review_period: 30

## Architecture

Bison-грамматика и `Parser`: сборка Term-дерева, восстановление после ошибок, прагмы/предопределённые
макросы в `GetNextToken`. Входы грамматики — `syntax/grammar/`.

## Facts and invariants

- **Dot-сигил (`DOTNAME`):** интерпретация грамматикой — владелец `grammar/MEMORY.md`. Здесь важно только
  следствие для `lval_obj: field`: `.x` без объекта парсится, но `NameResolutionPass` даёт
  `-Wfield-selector-without-object` (Error) вместо тихого `{}.at(...)`.
- **⚠ Имя макроса в позиции идентификатора — `DslKeywordUsedAsIdentifier`/`MacroNameUsedAsIdentifier`:**
  в `reportSyntaxError` неожиданный токен, возникший из раскрытия (`expansionChain`), диагностируется
  с именем ЛЮБОГО макроса (DSL/пользовательского), позицией сайта вызова и подсказкой dot-сигила.
  Для имени из базового скоупа (`Macro::isBaseScopeGroup`, DSL-keyword) — `DslKeywordUsedAsIdentifier`
  («reserved DSL keyword»); для пользовательского макроса — `MacroNameUsedAsIdentifier`. Dot-сигил
  `.name` (`DOTNAME`) защищён лексически и в это диагностирование не попадает. Fix-it `.name` выдаётся
  ТОЛЬКО в списке членов класса/record (`inClassMemberList`: стек `m_braceIsClassBody` + маркер
  `:Class`/`:Struct`/`%Cpp`), где dot — маркер экземплярного члена; для локальных/прочих объявлений
  fix-it и предложение dot-сигила отсутствуют. Для синтетического токена `OPERATOR_DUCK` без диапазона
  имя макроса читается из исходника после `m_recent.prev.end` с проверкой `FindMacroList`. После
  корневой ошибки каскадные generic syntax-ошибки в окне двух строк (та же строка и следующая строка
  тела сломанного объявления) подавляются (`m_suppressErrorLine`), чтобы `return`/`}` тела
  ошибочного метода не давали вторую диагностику.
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
- **⚠ `basic_symbol<Base>::empty()` определён только в сгенерированном `parser.yy.cpp` (шаблон), поэтому из
  НЕгенерированных TU его звать нельзя** — при `-O3` out-of-line инстанциация не эмитится и линковка падает
  (undefined symbol `basic_symbol<by_kind>::empty`); в Debug маскируется. Признак пустого lookahead бери
  как `yyctx.token() == trust::parser::symbol_kind::S_YYEMPTY` (`by_kind::kind()` — не шаблон, эмитится).
- **⚠ Синтаксическая ошибка разбирается ПО ТОКЕНАМ (bison `parse.error custom`):** bison вызывает
  `report_syntax_error(yyctx)` → `Parser::reportSyntaxError` (диспетчер: `acceptSyntaxErrorRange` →
  `reportMacroIdentifierSyntaxError` → `reportUnsupportedConstructSyntaxError` →
  `reportTokenShapeSyntaxError` → pending generic); диагностика выбирается по lookahead-токену
  (`symbol_kind`) и ПОЛНОМУ множеству ожидаемых (`collectExpectedTokens`), БЕЗ разбора текста
  bison-сообщения; слова и позиции токенов берутся из самих термов `RecentTokens` (не из исходника). Специфические случаи: `?` в позиции типа →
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
- **⚠ `finally` — маркер `-->` ПОСЛЕ try/catch/else-блока:** `finally_part: FOLLOW block`; DSL `finally` раскрывается в `-->`; отличие от `else` — первый токен (`,[...]` vs `-->`). Тело хранится в `m_left` try-терма (`TryCatchStmt::m_finally`), кодоген — RAII scope guard; `return/throw/break/continue` в теле — ошибка.
- **Диагностики из действий грамматики идут через фасад `Parser`** (`reportMoveDiscardOnly`, `reportBitwisePrefixOperator`, `reportDivisionByOne`, `reportImplicitCapture`, `reportReferenceCapture`, `reportDirectLambdaCall`, `reportTypeArgNoSigil`); политика диапазона/fix-it — в `Parser`, не в `parser.y.in`. `TypeArgNoSigil` (Warning, типовой аргумент без `:`) добавляет fixit `:Имя`. `SyntaxDo`/`SyntaxOnly` принадлежат парсеру: их коды 11072/11074 входят в стабильный внешний контракт реестра `syntax`.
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
- **⚠ Локация терма прагмы теряется при `ParseTerm`:** `Parser::ParseTerm(source.c_str(), ...)` пере-разбирает
  текст прагмы через `ParseText` в НОВОМ синтетическом источнике «parselexem» (offset=1), поэтому возвращённый
  терм указывает не в исходник. В `GetNextToken` после `ParseTerm` реальная локация вызова ВОССТАНАВЛИВАЕТСЯ
  по исходным токенам буфера (`pragma->m_mapperRange = {buf[0].begin, buf[size-1].end}`) ДО `pragmaEval` —
  иначе позиционные `@_OPTION_*` пишут переход не в тот файл и локальное подавление не работает.

- **⚠ Не поддерживаемые конструкции — одна диагностика без каскада:** `switch (x) { ... }` → `SwitchUnsupported` (рекомендация `match`), диапазон brace-блока подавляет последующие syntax-ошибки, а macro-expander не выдаёт `case`/`default` mismatch после уже имеющейся ошибки; `Type ::= ...` в теле класса → `NestedTypeNeedsColon` + fix-it вставки `:` перед именем (`:Type ::= ...;`).

## Relations

- `syntax/macro` (раскрытие до грамматики), `syntax/lexer`, `syntax/grammar`, `syntax/term/term.h`,
  `module_loader` (заголовок/интерфейс).
