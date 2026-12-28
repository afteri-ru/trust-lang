# GRAMMAR — карта лексики и грамматики

> Контракт разработчика. Пользовательское описание — `docs/content/ru/docs/**` (первоисточник),
> `docs/content/en/**` — перевод. Единственный источник конфликтов — шапка `parser.y.in`
> (`%expect 8`); здесь она не дублируется. Терминалы — `syntax/term/term_types.h`; лексические
> правила — `syntax/lexer/lexer.l`.

## Слои

1. **Лексика** — `syntax/lexer/lexer.l`: исходный текст → термины (`Term`).
2. **Макро-раскрытие** — `Parser::GetNextToken`: термины раскрываются до грамматики.
3. **Грамматика** — `syntax/grammar/parser.y.in`: LALR(1), строит `Term`-дерево.
4. **Конвертация** — `ast/convert`: `Term` → AST; семантика — `semantic`.
5. **Кодоген** — `transpiler`: HIR → C++ (только чтение материализованных фактов).

## Владельцы фактов

| Факт | Владелец | Проекции |
|---|---|---|
| `TermID` / bison-терминалы | `syntax/term/term_types.h` (`TERMS`, `SYMBOL_TOKENS`) | `%token` (configure), `term.cpp`, AST |
| Конфликты грамматики | шапка `parser.y.in` | `%expect`, bison-отчёт |
| Оператор: символ ↔ dunder | `types/call/operator_registry.hpp` | `functionNameOfSymbol`, `symbolOfFunction`, кодоген |
| Встроенные рефлекторы | `types/reflect/reflect_builtin_x.hpp` | `ReflectId`, `-Whelp-reflect`, LSP |
| Поведенческие codegen-флаги | `transpiler::codegenModes` | `CppEmitContext::m_behavioral` |

## Спорные составные глифы

Полные списки `TermID` и лексем здесь НЕ дублируются: владельцы — `syntax/term/term_types.h`
(`TERMS`, `SYMBOL_TOKENS`) и правила `syntax/lexer/lexer.l`. Ниже — только составные/неоднозначные
глифы, смысл которых задаётся грамматическим контекстом.

| Spelling | TermID | Где потребляется |
|---|---|---|
| `::=` | `CREATE_TYPE` | `type_def_seq` |
| `:=` | `CREATE_NAME` | `assign_seq` |
| `:-` | `ALIAS_NAME` | `alias_target` |
| `::-` | `ALIAS_TYPE` | `alias_type_rhs` |
| `:[]=` | `APPEND` | `assign_lval` |
| `:=:` | `SWAP` | `assign_seq` |
| `-->` | `FOLLOW` | `if_then`, `repeat`-else, `finally`, `trust_contract` |
| `<->` | `REPEAT` | `repeat` |
| `==` / `===` / `~` / `~~` / `~~~` / `<~` / `<~~` | `OP_COMPARE` / `TILDE` / `OPERATOR_DUCK` | `match` (AST-узел `MATCHING`) |
| `~>` / `~>?` | `OP_CAST` / `OP_CAST_SAFE` | `operator` → `logical` (номинал-каст; Kind `CastOp`, опкод `CastDynamic`/`CastSafe`) |
| `~~>` / `~~>?` | `OP_CAST_EXACT` / `OP_CAST_EXACT_SAFE` | `operator` → `logical` (точный номинал-каст; Kind `CastOp`, опкод `CastExact`/`CastExactSafe`) |
| `??` | `OP_COALESCE` | `operator` → `logical` (coalescing `std::optional<T>`; Kind `CoalesceOp`, опкод `Coalesce`) |
| `?.name` | `SAFE_DOTNAME` → `SAFE_FIELD` | `field` (`SafeField`; безопасный доступ к полю `std::optional`-объекта) |
| `\|%\|` / `\|>\|` / `\|<\|` | `TRANSFER`(имен.=return/безым.=throw) / `TRANSFER_RETHROW` / `TRANSFER_BREAK` / `TRANSFER_CONTINUE` | `exit_part`/`exit` |
| `\|^\|` | `YIELD` | корутинные передачи |
| `\|*\|` / `\|**\|` / `\|***\|` | `AWAIT` / `WHEN_ALL` / `WHEN_ANY` | await-формы |
| `..` / `...` | `RANGE` / `ELLIPSIS` | диапазоны; `ELLIPSIS` — rest/forward/native |
| `++` / `--` | `OP_INC` / `OP_DEC` | позиция (префикс/постфикс) — по слоту операнда |
| `` `text` `` | `SYSTEM_NAME` | `declNameFromTerm` (dunder) / reserved-форма рефлектора |
| `a @[attr@] <op> b` / `@[attr@] <op> a` / `obj @[attr@] [i]` | оператор (`OP_*`/`INDEX`) + `m_attr` | атрибут ОПЕРАТОРА выражения (напр. `@[inbounds@]` — opt-out проверки границ для `[]`); на «голом имени» слева бинарный/префиксный требует скобок |
| `{% ... %}` | `EMBED` | C++-вставка (`EmbedExpr`) |
| `@{...}` / `$ident` / `%ident` / `\path` | `MACRO` / `LOCAL` / `NATIVE` / `MODULE` | слитные сигил-имена |
| `@@` / `@@@` / `@@@@` | `MACRO_SEQ` / `MACRO_STR` / `MACRO_DEL` | определение макроса |
| `.name` / `.name^` | `DOTNAME` | слитный dot-сигил: поле/метод/метка; защита имени от макроса |

## Dot-сигил (`DOTNAME`)

`.name` — **один слитный токен** (как `@name`/`$name`/`\\path`), а не `DOT` + `NAME`. Поэтому
макропроцессор не видит `NAME` после `.` и не подставляет макрос: точка защищает идентификатор.
Одиночный `DOT` остаётся только для статического индекса `d.1`. Нативного поля через точку НЕТ
(`. %name` невалиден): нативная привязка — **префиксный** `%name`; её имя защищено от макроса в
макропроцессоре (по истории токенов: `%` в префиксной позиции, включая цепочку `%a::b`), потому что
слияние `%` с именем сломало бы бинарный оператор остатка от деления `a%b`.

Одна лексическая форма — три легальных контекста (плюс правый операнд доступа):

| Контекст | Нетерминал | Допустимые формы |
|---|---|---|
| список `( … )`: вызов/параметры/словарь | `dot_arg_name` | `.a`, `.a?`, `.a:T`, `.a?:T`, `.a=…`, `.a:T=…`, `.a:T...` |
| тело класса `{ … }` | `dot_member_name` | `.name`, `.name?`, `.name()`, `.name:T`, `.name():T` |
| после объекта | `field` | `obj.name`, `obj.name()`, `obj.name():T`, `obj.1` |

Вне этих позиций `.name` — ошибка (`MemberAccess` без объекта / имя объявления с ведущей точкой
диагностируется `-Wfield-selector-without-object`, Error), кроме тела экземплярного метода: там `.name`
без объекта — неявный доступ к члену текущего объекта `$0` (как и короткое `name`); в static-методе,
лямбде и вне типа неявный приёмник недоступен (диагностика). Метки аргументов/элементов теряют сигил
при построении `ARGUMENT` (имя сравнивается с именем параметра); в объявлении члена класса сигил
сохраняется в тексте — это маркер экземплярного члена.

`:` и `%` — РАЗДЕЛЬНЫЕ терминалы (`COLON`/`PERCENT`), в отличие от слитных `@{...}`/`$ident`/`\\path`:
за `:`/`%` следуют `(`/`&`/`*`/`.`/`::`, а сами они образуют операторы (`:=`,`::=`,`:-`,`::-`,`:=:`,`::`).


## Операторы создания/присваивания

`<имя> <оператор> <данные> ;` — единая форма создания типа/объекта и присваивания.
Грамматика строит терм оператора (`m_left`/`m_right`/`m_id`); решения о типе, области видимости,
переопределении и допустимости — в `semantic`; кодоген только читает материализованные факты.
Пользовательское описание — `docs/content/ru/docs/operators/create.md`.

| Оператор | TermID | Правило | Семантика (владелец) |
|---|---|---|---|
| `::=` | `CREATE_TYPE` | `type_def_seq` (`type_def_rhs`) | `TypeDecl`/алиас/нативный forward-класс — `semantic` |
| `:=` | `CREATE_NAME` | `assign_seq` | `VarDecl` или `FuncDecl` по сигнатуре `m_left` — `semantic` |
| `=` | `ASSIGN` | `assign_seq`, члены класса | присваивание существующему / переопределение — `semantic` |
| `:-` | `ALIAS_NAME` | `alias_target` | второе имя значения (алиас) |
| `::-` | `ALIAS_TYPE` | `alias_type_rhs` | второе имя типа (семантический синоним) |
| `:[]=` | `APPEND` | `assign_lval` | добавление элемента (`push_back`/`emplace_back`) |
| `:=:` | `SWAP` | `assign_seq` | обмен значениями (copy-and-swap) |
| `(name := expr)` | `WALRUS` | `factor` (`LPAREN assign_name CREATE_NAME assign_expr RPAREN`; нетерминалы переиспользованы) | объявление в позиции ПОДВЫРАЖЕНИЯ (walrus; AST-носитель `WalrusExpr`); разворот пре-семантически (`captureLastResult`: поднятие объявления, узел → имя) |

- Контракты (`trust_pre`/`trust_post`/`@{ ... @}`) привязываются к терму-имени единым методом
  `Parser::appendTrustConds` (см. `class_member`, `assign_seq`, `type_def_seq`).
- Документирующие комментарии привязываются грамматикой (`Parser::attachLeadingDoc`/
  `attachTrailingDoc`), а не AST-обходом.

## Нетерминалы: роли

| Нетерминал | Роль |
|---|---|
| `sequence`, `expression`, `separator` | единая последовательность операторов (верхний уровень и `{ ... }`) |
| `assign_seq`, `assign_item`, `assign_lval` | объявление/присваивание; цель объявления и RHS |
| `type_class`, `type_plain`, `type_name`, `type_ref_*`, `type_item`, `types`, `type_call`, `t_tmpl_core`, `type_name_tmpl`, `type_call_tmpl`, `tmpl_ctor` | слои типа; шаблонный тип — ЕДИНЫЙ `t_tmpl_core` (`type_class LT template_args GT`), используемый во ВСЕХ сценариях (аннотация/value/ctor/база); `tmpl_ctor` = `t_tmpl_core call` (конструкция значения И база-вызов конструктора) |
| `arg`, `args`, `arg_label`, `name_or_dot`, `dot_arg_name`, `template_arg`, `template_args`, `template_params` | аргументы значения (`()`) vs типа/шаблона (`<>`); `template_arg` — type-аргумент (`name`/`type_name_tmpl`) или value-аргумент (`digits`: `4`, `1.5`, `1:Bool` из `true`/`false`); `dot_arg_name` — метка dot-сигила; `arg_label` — метка (имя/строка или dot); `name_or_dot` — имя/dot для форм с типом |
| `class_base`, `class_body`, `class_props`, `class_elem`, `member_name`, `dot_member_name`, `types_opt`, `class_member`, `class_type_def`, `class_type_base`, `class_type_bases`, `native_class_fwd` | тело класса/record/native-объявления; `class_body` — единое тело `{...}`; `class_elem` — член с необязательным ведущим доком; `dot_member_name` — экземплярный член (`.name`); `types_opt` — необязательный тип (общий `%empty | types`); `class_type_base` — базис record-типа ИЛИ маркер наследования (`::`/`_::`/`__::`); ведущий `attr` (`@[virtual@] :Base`) — виртуальная база |
| `block`, `try_all`, `match_body` | блоки `{}` / `{| |}` |
| `if_then`, `follow`, `repeat`, `match`, `match_op`, `match_body`, `match_pattern`, `match_tail_pattern`, `try_stmt` | управляющие конструкции; `match_op` — общий вид оператора `match`; `match_pattern` — первый образец ветки, `match_tail_pattern` — продолжение после `,` |
| `condition`, `cond_items`, `cond_decl`, `cond_prefix`, `init_cond`, `post_cond` | условие; `init_cond` (`[ объявления ; условие ]`) допускает init-объявления для `if`/`elif` (`else if` — алиас)/`match`/while-предусловия; `post_cond` — условие БЕЗ объявлений (постусловие do-while) |
| `transfer`, `exit_part`, `exit_prefix` | return/throw/break/continue/yield/await и именованные передачи |
| `ns_part`, `ns_start`, `name`, `name_attr`, `rval_name`, `lval_obj`, `field`, `dot_field_name`, `take_field_name`, `call_opt`, `types_opt` | имена, квалификаторы и lvalue/rvalue; `field` — доступ (DOTNAME/стат. индекс/take), `dot_field_name` — DOTNAME с необязательными вызовом/типом, `take_field_name` — имя после take-оператора (`call_opt`/`types_opt` — его необязательные части; общие `%empty | call` и `%empty | types`) |
| `using_import`, `using_target`, `using_list` | `... = ns::` — импорт области имён своего модуля |
| `plus_minus_op`, `mul_div_op`, `prefix_unary`, `doc_sep`, `block_ns`, `type_set_atom`, `type_set_tail`, `module_checked`, `args_opt` | вспомогательные факторизации ОДИНАКОВЫХ действий/нетерминалов: приоритетные группы арифметики (`+ -` / `* // %`); префиксные унарные операторы (`-x`/`!x`/`.~.x`); хвостовой inline-док (`DOCUMENT_INLINE`); квалифицированный префикс блока (`ns:: { }`); общие хвосты набора типов и проверки модульного имени; необязательный список аргументов (`%empty | args`) |

Подробные роли полей (`m_left`/`m_right`/`m_sequence`) — `syntax/parser/MEMORY.md`.

## Осознанные несводимости

- `args` и `template_args` не сливаются: голое имя в `<>` — тип, в `()` — значение.
- В операнд-позиции `:Type<` ОТКРЫВАЕТ шаблон: value-путь (`type_item`) включает шаблон-форму
  `t_tmpl_core` — полное покрытие сценариев. Поэтому сравнение типизированного литерала пишется со
  скобками: `(1:Bool) < 5` (скобки разрывают цепочку до `<`). Голое `1:Bool < 5` ловится
  recovery-правилом `digits: digits_literal type_class LT template_args error` → Error + fixit
  `(1:Bool) < 5` (`Parser::reportTypedLiteralCompareNeedsParens`).
- `tmpl_ctor` (`t_tmpl_core call`) — ЕДИНОЕ правило для конструкции значения (`body`) и шаблонной
  базы-вызова конструктора (`class_item`); шаблонный базис без вызова — через `type_name_tmpl`. Его
  S/R `type_class • LT` учтён в `%expect`.
- `class_props` — собственный SEQUENCE-контейнер: `m_right` члена хранит его тело, не списокчленов.
- `name`/`ns_part`/`exit_prefix`/`block_ns` содержат повторяющиеся квалифицированные формы:
  это разложение для LALR, а не разные языковые сущности. `block_all` построен через `block_ns`;
  `exit_prefix` оставлен отдельно: его вариант `ns_start` — без `FinalizeAndTest` (в отличие от `block_ns`).
- `take_field_name` (`obj.*^name`) — имя после take-оператора; доступ по имени идёт через слитный
  `DOTNAME` (`field`), статический индекс — `DOT INTEGER`. Нативного поля через точку нет.
- Объявление оператора — ЕДИНООБРАЗНО системное имя: литерал `SYSTEM_NAME` (member) или
  dunder-аналог (free); прямых символов в грамматике нет. `funcname` переводит литерал в dunder.
- `type_set_expr` свёрнут через `type_set_atom` (`~~`/`<~`/`~` + тип/словарь) и `type_set_tail`
  (`+`-продолжение, несущее СВОЮ связку: `~`/`~~`/`<~`/`<~~` либо `+` для голого типа). Каждая
  ветка сохраняет связку в `appendTypeSetMemberSet` — обёртка-ветка с подменой на `+` была бы
  изменением семантики (проверено тестом `bound_constraint_union`). `type_set_expr` принимает
  также `type_set_atom` (первая ветка со связкой) и `MINUS types` (исключение типа).
- **ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)`** — сахар ОПЕРАТОРА проверки типа (запятая = И; `m_isConjunctGroup`
  отличает её от веток-объединений): `conjoin_group: LPAREN conjoin_elems RPAREN`,
  `conjoin_elems: conjoin_elem | conjoin_elems COMMA conjoin_elem`, `conjoin_elem: types | dictionary`.
  Члены — типы или литеральные образцы-требования; связка ОДНА (ставит родительская продукция
  `setConjunctSign`). Отличие от словаря `(x, y,)`: у группы НЕТ завершающей запятой перед `)`.
  **⚠ Группа НЕ добавлена к `~~` (`OPERATOR_DUCK`):** запись `~~ (X, Y)` неотличима от литерального
  словаря-образца → LALR reduce/reduce-конфликт; AND ПОЛЕЙ выражается ОДНИМ списком-словарём
  `~~ (a: Int32, b: Bool, )`. Группа доступна для `~` (TILDE) и `<~`/`<~~` (OP_COMPARE). `%expect` = 8.
- `repeat` и формы `assign_item`/`arg` с осями attr/else/optional не факторизуются без
  промежуточного контейнера: attr крепится к оператору, else — в `m_right`, optional — в `m_attr`;
  общий носитель дублировал бы факт ([fact.owner]). Оставляем явные альтернативы.
- `class_body`/`class_elem`/`dot_field_name`/`arg_label`/`name_or_dot` — факторизация ОДИНАКОВЫХ
  действий; они не меняют язык и не добавляют S/R-конфликтов.
- `cond_decl` НЕ использует общий `assign_item`/`assign_seq`: init-объявление в `[...]` допускает
  только `:=` без явного типа (`x := e`, `x? := e`, `&* x := e`); несколько объявлений — через
  `;` (`[a := 1; b := 2; cond]`). Общий `assign_seq`/тип
  `name types` даёт R/R и S/R с элементами массива (`[a:T, b:T]`, `COMMA`, `EQ`); проверено bison —
  выбранная форма не увеличивает `%expect`. `INIT_COND` — `Kind=InitCond` (Term-уровень:
  объявления в `m_sequence`, условие в `m_left`); конвертер распаковывает его в поля AST.
- `attr_body` ограничен телом-БЛОКОМ (`block_type`): атрибут после тела-ВЫРАЖЕНИЯ (`expr @[attr@] <->`)
  неоднозначен с атрибутом оператора индексации (`obj @[attr@] [i]`) при одном токене предпросмотра
  (`ATTRIBUTE`) — shift/reduce. Бесскриптный `expr <-> [cond]` остаётся (продукция `body`).

## Syntax-directed диагностики

Грамматика сообщает ТОЛЬКО о синтаксически обусловленных случаях — где решение зависит от продукции,
а не от типов/областей видимости:

- голый типовой аргумент в `<>` (`name` без сигила `:`) — `Warning` (`template_arg`);
- сравнение типизированного литерала БЕЗ скобок (`1:Bool < 5`; `:Type<` в value-позиции открывает
  шаблон) — `Error` + fixit `(1:Bool) < 5` (recovery-правило `digits`);
- деление на 1 (`123/1` неотличимо от рационального литерала `123\1`) — `Error` (`logical SLASH logical`);
- прямой вызов лямбды `lambda(args)` — `Error` с указанием канонической формы `( lambda )(args)`;
- неявный захват `[=]` и маркер ссылки без имени `[&]`/`[&*]`/`[&!]`/`[&?]` — `Error` (точная
  подсказка: явный список имён / `[&name]`).

Семантические диагностики (типы, области видимости, переопределение) живут в `semantic`; грамматика их
не выносит. Перенос/добавление диагностики в действие грамматики допустим только при зависимости от
продукции — иначе это семантическая проверка ([diag.single-model]: id по причине).

## Лексические границы (lit-тесты)

- `a--b` (два `OP_DEC`), `a:-1` (алиас, не `:=`), `1..5` / `1...5` (`RANGE`/`ELLIPSIS`).
- raw-строки `R"…"`/`R'…'`, незакрытые строка/комментарий/блок.
- `++`/`--`: одинаковый текст, позиция операнда — слот; `%expect` от них не меняется.
- `SYSTEM_NAME` (обратные кавычки) — литерал системного имени: в позиции имени объявления
  оператора нормализуется в dunder, в call-позиции — в reserved-форму рефлектора; иное — ошибка.

## Документация

| Файл | Роль |
|---|---|
| `grammar/SYNTAX.md` | конструкция → правило → AST → кодоген; владелец семантики |
| `lexer/NAMING.md` | лексический контракт имён, сигилов и C++-кодека |
| `macro/MACRO.md` | DSL-макросы и прагмы |
| `docs/content/ru/docs/**` | пользовательский первоисточник; `en` — перевод |

Правило: факт описывается ОДИН раз; остальные документы ссылаются, а не повторяют.