# MEMORY.md

> scope: include/syntax/grammar
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Вход генератора парсера: `parser.y.in` (Bison); правила Flex — `syntax/lexer/lexer.l`. `%token`-блок собирается на configure из
единственного источника терминалов `syntax/term/term_types.h` (`TERMS`/`SYMBOL_TOKENS`) и подставляется в
`parser.y.in`; сгенерированные `parser.yy.{cpp,h}` и `lexer.yy.{cpp,h}` кладутся в `<build>/syntax`.
Подключение — `cmake/generate_parsers.cmake`, цель `gen_syntax_parsers`. Карта лексики/грамматики и
таблица ролей — `grammar/GRAMMAR.md`; конфликты — шапка `parser.y.in`.

## Facts and invariants

- **Списки терминалов не дублируются в грамматике:** источник — `term_types.h`; новый терминал
  добавляется там (x-macro), а не в `parser.y.in`.
- **Общие необязательные части и хвосты — один нетерминал на факт:** `types_opt` (`%empty | types`),
  `args_opt` (`%empty | args`), `call_opt` (`%empty | call`); `type_set_atom`/`type_set_tail` несут
  собственную связку набора типов; `module_checked` — единая проверка модульного имени в `expression`.
  **⚠ `%empty`-продукции ОБЯЗАНЫ писать `{ $$ = nullptr; }`:** default action Bison C++ для пустой продукции — `$$ = $0` (верх стека), а не нулевое значение; без действия пустой нетерминал получает чужой Term и рвёт дерево/циклит.
- **⚠ Dot-сигил — ОДИН слитный токен `DOTNAME`:** `.name`/`.name^` приходит из лексера одним термином,
  поэтому макрос имя после `.` не раскрывает. Грамматика интерпретирует его по позиции: `dot_arg_name`
  (метка в `()`), `dot_member_name` (член класса; сигил сохраняется в тексте — маркер экземплярного
  члена; ведущий `@[...@]`-атрибут принимает `dot_name: DOTNAME | attr DOTNAME` — как `name_attr` для
  обычного имени, поэтому `@[dependent@] .data^(): …` выводимо), `field` (доступ: `DOTNAME`, `DOTNAME call[ types]`, `DOT INTEGER`, `DOT take take_field_name`;
  `DOTNAME`-формы собирает `dot_field_name`).
  Метки/поле-имя нормализуются `dotNameAsName` (текст и диапазон без `.`); корень FIELD получает текст
  `.` (Binary-op), иначе AST-оператор не распознаётся. `%expect` от dot-форм не меняется (8 S/R).
- **⚠ Хвостовой `^` — часть NAME-токена, КРОМЕ шаблонного типа:** лексер клеит `^` к
  `{name}`/`.{name}`/`@{name}`/`${name}` (шаблон `^?`), поэтому плоский `TypeName^` приходит ОДНИМ
  термином. После `TemplatedType<...>` (`std::map<K,V>^`) `^` идёт ОТДЕЛЬНЫМ `CARET` → правило
  `type_name_tmpl: t_tmpl_core CARET` приклеивает `^` к ТЕКСТУ терма (срез и
  `attr::Const` — дальше `applyConstFromCaret`). `%expect` не меняется (8 S/R).
- **⚠ Шаблон-форма — во ВСЕХ сценариях, включая value-путь:** единый `t_tmpl_core`
  (`type_class LT template_args GT`) используется аннотацией (`type_name_tmpl`), конструкцией
  (`tmpl_ctor` = `t_tmpl_core call`, в т.ч. база-вызов в `class_item`) и VALUE-путём (`type_item`).
  Следствие: `:Type<` в операндной позиции ОТКРЫВАЕТ шаблон → сравнение типизированного литерала
  пишется со скобками `(1:Bool) < 5`; голое `1:Bool < 5` ловится recovery-правилом
  `digits: digits_literal type_class LT template_args error` (Error + fixit `(1:Bool) < 5`). `%expect` = 8.
- **⚠ Постфиксная цепочка после скобок — единый `postfix_chain`:** `LPAREN logical RPAREN postfix_chain`
  (`factor`) и `LPAREN logical RPAREN postfix_chain EQ assign_expr` (`assign_seq`) дают `(*ref).field`,
  `(*ref).field.method()`, `(*ref).field[i]`, `(expr).a.b().c`. `postfix_chain` — левый рекурсивный аналог
  цепочки `lval_obj` (`field` / `LBRACKET args RBRACKET` + рекурсивные продолжения); база-выражение в
  скобках присоединяется к ЛЕВОМУ краю (`while (TERM(head)->m_left) head = ...`). `%expect` = 8 (новых
  конфликтов нет). При добавлении постфиксной формы расширять `postfix_chain`, а не отдельную продукцию
  после `)` (иначе lvalue/rvalue-асимметрия).
- **⚠ Диапазон `..` — ОПЕРАТОР, а не `rval_var`:** `%left RANGE` с НИЗШИМ приоритетом, правило
  `logical RANGE logical`. Тернар `a..b..c` получается левоассоциативным слиянием `(a..b)..c`:
  если левый терм — `TermID::RANGE` с двумя детьми, действие переносит `[start,stop]` и дописывает
  `step`. Диапазон — оператор `logical`-уровня (не `rval_var`/`factor`); операнды — произвольные
  выражения/знак (`-5..5`, `a..(b+1)`). Не возвращать `..` в `rval_var` — это даёт S/R-конфликты с
  `prefix_unary`/бинарными.
  **Слияние НЕ выполняется, если левый терм помечен `m_parenthesized`** (явные скобки `(a..b)`): тогда
  `(a..b)..c` — диапазон с операндом-диапазоном → ошибка семантики (`Range` не арифметика). Т.е.
  диапазон-в-диапазоне отклоняется, а тернар `a..b..c` пишется без скобок.
- **⚠ Атрибуты C++-интеграции области — на `block_all`:** продукция `attr block_ns block_any`
  переносит `@[include(...)@]`/`@[link(...)@]` НА BLOCK-терм области (текст `ns::` сохраняется
  `setTextOwned`; атрибуты — `mergeAttrs`), поэтому единый факт области читают
  `NamespaceScope`/`TypeIncludeCollector`. Продукция принимает и label-блок (`ns { }` без `::`);
  его отвергает СЕМАНТИКА (областные интеграционные атрибуты допустимы только на namespace-блоке), а
  `@[include@] { … }` (голый блок) остаётся синтаксической ошибкой.
  Областные атрибуты не вводят новых S/R (`%expect` = 8).
- **`%expect` — намеренный контракт грамматики.** Единственный источник перечня конфликтов —
  шапка `parser.y.in`; карта лексики/грамматики — `grammar/GRAMMAR.md`. Число конфликтов не должно
  молча увеличиваться; уменьшение допустимо (обновляются значение `%expect` и шапка). Увеличение —
  только осознанное решение с объяснением.
- **⚠ `~>`/`~>?` и точный `~~>`/`~~>?` — альтернативы `operator:` (номинал-каст, собственный Kind `CastOp`):**
  токены `OP_CAST`/`OP_CAST_SAFE`/`OP_CAST_EXACT`/`OP_CAST_EXACT_SAFE` сохраняют свой TermID (Kind `CastOp`,
  класс `Binary`) — как `OP_COALESCE` (`CoalesceOp`); конкретный опкод — из текста через `parseBinaryOp`:
  `~>`→`CastDynamic`, `~>?`→`CastSafe`, `~~>`→`CastExact`, `~~>?`→`CastExactSafe`.
  Альтернативы входят в `%left`-группу `operator` (без precedence — они лишь часть группы). `%expect` = 8.
- **⚠ Walrus `(name := expr)` — `factor: LPAREN assign_name CREATE_NAME assign_expr RPAREN`
  (+1 S/R, конфликт 9):** правило переиспользует существующие нетерминалы (`assign_name`/`CREATE_NAME`/
  `assign_expr`), отдельного нетерминала нет; AST-носитель — TermID `WALRUS` (kind `WalrusExpr`, класс
  `Binary`) для fail-closed-разворота. `LPAREN … •` после имени с `:=` неоднозначен между walrus и
  `LPAREN logical RPAREN`; shift `:=` выбирает walrus (`:=` не оператор выражения). Разворот
  ПРЕ-семантически (`captureLastResult`): объявление в позиции подвыражения поднимается в начало блока,
  узел → ссылка на имя; выживший узел в неподдерживаемой позиции — явная ошибка (`doWalrus`).
- **⚠ Хвост `with` — ОДНА продукция `with_tail_opt`:** `%empty | else_body with_finally_opt | finally_part`.
  Две независимые опциональные продукции неоднозначны после блока else (пустой finally vs сдвиг FOLLOW).
  Одна продукция выбирает ветвь по следующему токену (COMMA → else, FOLLOW → finally). Терм-хвост:
  `m_sequence[0]` = else (BLOCK), `m_left` = finally.
- **⚠ Уровни бинарных операторов + атрибут оператора (`%expect 8`):** правило `logical`
  (`logical <binop> logical | factor`) задаёт НЕСКОЛЬКО уровней bison-декларациями (`%left`), общепринятая
  модель (C++/Python/Rust/Go): `..` (RANGE, ниже всех) < `||` < `&&` < (сравнения/касты `~>`/`~>?`/`~~>`/`~~>?`/
  coalescing `??`/составное присваивание — NT `operator`, `%prec OP_COMPARE`) < битовые `OP_BITWISE`
  (`.&. .|. .^. .<. .>. .>>.`, включая сдвиги) < `+ -` (группа `plus_minus_op`, `%prec PLUS`) <
  `* / // %` (группа `mul_div_op`/`SLASH`, `%prec STAR`). `%precedence ATTRIBUTE` — низший.
  `||` и `&&` — отдельные терминалы (`OP_LOGICAL`/`OPERATOR_AND`), прямой уровень; сравнение связывается
  КРЕПЧЕ `&&`/`||`, `&&` крепче `||`, битовые крепче сравнений. Отдельный `SLASH` — ради диагностики
  деления на 1. Атрибут оператора ставится ПОСЛЕ левого операнда и ДО оператора:
  `logical attr <op> logical`, `attr <prefixop> factor`, `obj attr [i]`. Индекс-атрибут (lvalue) и
  бинарный (уровень выражения) неразрешимы в LR(1) — оба берут `ATTRIBUTE` после имени (конфликты 7-8,
  shift → индекс), поэтому бинарный/префиксный атрибут на «голом имени» слева требует скобок
  (`(a) @[attr@] + b`). `attr_body` ограничен `block_type`. `@[inbounds@]` — opt-out проверяемого
  индексного доступа: `access_resolver` (только Array/строка, не срез) + `binary_typer` (запрет на прочих
  операторах); эмиссия прямого `[]` — `expr_container_emit`.
- **⚠ `?` — маркер ОБЪЯВЛЕНИЯ, не тип:** `name?` (до `:`/`:=`) нормализуется парсером
  (`Parser::appendOptionalMarker`) в builtin-атрибут `optional` на терме объявления (диапазон — токен `?`);
  тип `Optional<T>` материализует семантика. Вложенность — только явно
  `:Optional<Optional<T>>`. Публичная равнозначная форма — `@[optional@]` (как `@[const@]` для `^`);
  применимость проверяется в семантике (вид узла) и при конвертации (роль/спец-позиции).
- **⚠ Префиксный тип:** `type_name = type_plain | COLON type_ref_op type_ref_core`; `type_ref_core`
  (`NAME [dims]`) не создаёт `:` сам — ведущий токен добавляет `type_name` (сохранение range).
- **⚠ `:$` — псевдо-имя типа:** `type_class` имеет альтернативу `COLON DOLLAR` (псевдо-имя `$` в
  позиции типа); семантика резолвит `$` в `NamespaceScope::currentTypeBodyId`, вне тела типа — ошибка.
- **⚠ `:$0` — значение рантайм-дескриптора объекта:** `factor` имеет альтернативу `COLON ARGUMENT`
  (лексер `$0` — токен `ARGUMENT`), продукция даёт TermID `CONTEXT_TYPE_VALUE` (AST-Kind
  `ContextTypeValue`, класс хранения `ContextTypeValue`); это ЗНАЧЕНИЕ (тип `:TypeInfo`), не тип — вне метода
  ошибка (семантика). `:$` (тип) и `:$0` (значение) — разные сущности.
- **⚠ `!` — унарное логическое отрицание:** `factor: NOT factor` даёт `OP_LOGICAL` с
  текстом `"!"` и операндом в `m_right`.
- **⚠ Атрибут перед базой-типом — продукция `class_type_base: attr type_name_tmpl`** (напр.
  `@[virtual@] :Base` — виртуальное наследование): атрибут привязывается к терму базы (`mergeAttrs`),
  читается AST-конвертером (`baseIsVirtual`). Число S/R-конфликтов не меняется (`%expect` = 8) —
  `ATTRIBUTE` в позиции начала базы однозначен.
- **⚠ Маркеры наследования (`::`/`_::`/`__::`) НЕ добавляют S/R-конфликтов:** `::` — `ns_start`;
  `_::`/`__::` — ОДНА продукция `class_type_base: ns_part NAMESPACE` (текст = `<ns_part> + "::"`).
- **⚠ Голый `::` — маркер, а не имя в `name_no_attr`:** иначе `class_type_base: ns_start` (маркер `::`)
  давал R/R на lookahead LBRACE (`native_class_fwd: name LBRACE` vs `class_type_def: ... LBRACE`).
  Маркер читается по ТЕКСТУ терма (`::`/`_::`/`__::`), а не по TermID: `class_type_def` перезаписывает
  `m_id` головного терма на CLASS.
- **⚠ `native_class_fwd` принимает список trust-баз (`name COMMA class_type_bases class_body`):** импорт
  нативного класса `::- %std::name, :Base { ... }` (и `::=`/`=`-класс) несёт базы в `m_right`-цепочке имени
  (как `class_type_def`); ClassDecl читает их единым путём. `%expect` не изменился. Та же форма со списком баз после template-параметров реализации (`name LT template_params GT COMMA class_type_bases class_body`) нужна для inline-прагмы (`<E> bad_expected_access ::- %std::bad_expected_access<E>, :std::exception`); новой базы в `%expect` нет.
- **⚠ Маркеры видимости ЧЛЕНОВ тела класса — тот же приём, без нового нетерминала:** `class_member`
  принимает `ns_start` (public `::`) и `ns_part NAMESPACE` (protected `_::` / private `__::`)
  НАПРЯМУЮ (`_` приходит токеном NONE, но `ns_part: NAME | NONE` нормализует его в `_`). Число
  S/R-конфликтов не меняется. Текст нормализуется к полному маркеру; уровень читает
  AST-конвертер (`visibilityOf`).

- **⚠ `template_param: NAME EQ template_arg` — дефолт типового параметра** (`<Elem, Alloc = allocator<Elem>>`):
  тип-паттерн кладётся в `m_type` с флагом `m_isDefault`; конвертер переносит в `TemplateParam::isTemplateDefault`
  (граница `<T:Bound>` — тот же `m_type` без флага). Дополнительных S/R нет (`%expect` = 8).
- **⚠ Литеральный образец в позиции НАБОРА/границы — БЕЗ новых конфликтов:** `type_set_expr` и
  `template_param` принимают `OPERATOR_DUCK dictionary` (ветка/граница `~~ ( n: Int32, )`), а также
  `OP_COMPARE types` (`<~`/`<~~`) и `TILDE types` (`~`). Разбор
  однозначен: после `~~` тип начинается с `:` (`types`), образец — с `(` (`dictionary`); `%expect` = 8.
  **Метод-элемент в литерале (`( v(): Int32, )`) НЕ реализуется** (грамматика остаётся): правило `arg`
  общее для ВСЕХ списков (вызов/словарь/массив), вставка сигнатуры дала бы S/R и R/R с
  `member_name: name call types_opt`. Методы выражаются образцом-классом (`~~ :T`), поля — литералом.
- **⚠ `match` — оператор из обычных токенов:** `OP_COMPARE`/`TILDE`/`OPERATOR_DUCK` собраны в
  `match_op`; продукция `init_cond match_op match_body` (+ `attr`-форма). `<~`/`<~~` приходят как `OP_COMPARE`; `matches`
  принимает тип-образец и словарь (`~~ ( n: Int32, )`). `TermID::MATCHING` — только AST-узел.
  Значение всегда в `[...]`; безскобочная форма конфликтует с бинарным оператором
  (`TILDE`/`OPERATOR_DUCK`), поэтому её нет. `%expect` = 8 (добавление `dictionary` в `matches`
  конфликтов не увеличило).
- **⚠ Биндинг-образец ветки `match`: `match_pattern: name types`** (`[ x:Derived ] -->`, `case(x:Derived)`)
  — терм NAME с `m_type`; конвертер строит `MatchCasePattern{node=IdentType, binding=VarDecl}`. В
  `match_tail_pattern` (после запятой) тип-образец/биндинг НЕ допускается (как и раньше). `%expect` не меняется.

- **⚠ Init-условия `[...]`: две формы одного условия:** `init_cond` (`[ объявления ; условие ]`)
  используется в `if_then`/`match`/while-предусловиях; `post_cond` (только условие) остаётся у
  постусловия `do-while` (`body REPEAT post_cond`). `cond_decl` — ТОЛЬКО `:=` без явного типа
  (`x := e`, `x? := e`, `&* x := e`): общий `assign_item`/`name types` добавляет R/R и S/R с
  элементами массива (`[a:T, b:T]`, `COMMA`, `EQ`). Проверено bison: выбранная форма не увеличивает
  `%expect` сверх объявленного. Терм с объявлениями — `INIT_COND` (`Kind=InitCond`; объявления в `m_sequence`,
  условие в `m_left`), без объявлений — тот же терм условия. Конвертер распаковывает `INIT_COND`
  в `m_init` + условие оператора; в AST носитель не материализуется.

- **⚠ ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)` — сахар ОПЕРАТОРА проверки типа (не шаблона): доступна для
  `~`/`<~`/`<~~`, но НЕ для `~~`** — иначе LALR reduce/reduce с литеральным словарём-образцом `~~ ( … )`;
  AND ПОЛЕЙ выражается одним списком-словарём. Отличие группы от словаря — ОТСУТСТВИЕ завершающей
  запятой перед `)`; маркер `m_isConjunctGroup` (Term → `Sequence::isConjunctGroup`) отличает конъюнкцию
  от веток-объединений; связку-оператор проставляет родительская продукция (`setConjunctSign`). `%expect` = 8.

## Relations

- `syntax/term/term_types.h` (терминалы), `cmake/generate_parsers.cmake`, `syntax/parser`, `syntax/lexer`.
