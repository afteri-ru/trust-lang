# MEMORY.md

> scope: include/syntax/grammar
> role: persistent-memory
> last_reviewed: 2026-11-21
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
- **⚠ Dot-сигил — ОДИН слитный токен `DOTNAME`:** `.name`/`.name^` приходит из лексера одним термином,
  поэтому макрос имя после `.` не раскрывает. Грамматика интерпретирует его по позиции: `dot_arg_name`
  (метка в `()`), `dot_member_name` (член класса; сигил сохраняется в тексте — маркер экземплярного
  члена), `field` (доступ: `DOTNAME`, `DOTNAME call[ types]`, `DOT INTEGER`, `DOT take take_field_name`;
  `DOTNAME`-формы собирает `dot_field_name`).
  Метки/поле-имя нормализуются `dotNameAsName` (текст и диапазон без `.`); корень FIELD получает текст
  `.` (Binary-op), иначе AST-оператор не распознаётся. `%expect` от dot-форм не меняется (6 S/R).
- **`%expect` — намеренный контракт грамматики.** Единственный источник перечня конфликтов —
  шапка `parser.y.in`; карта лексики/грамматики — `grammar/GRAMMAR.md`. Число конфликтов не должно
  молча увеличиваться; уменьшение допустимо (обновляются значение `%expect` и шапка). Увеличение —
  только осознанное решение с объяснением.
- **⚠ `?` — маркер ОБЪЯВЛЕНИЯ, не тип:** `name?` (до `:`/`:=`) нормализуется парсером
  (`Parser::appendOptionalMarker`) в builtin-атрибут `optional` на терме объявления (диапазон — токен `?`);
  тип `Optional<T>` материализует семантика. Вложенность — только явно
  `:Optional<Optional<T>>`. Публичная равнозначная форма — `@[optional]` (как `@[readonly]` для `^`);
  применимость проверяется в семантике (вид узла) и при конвертации (роль/спец-позиции).
- **⚠ Префиксный тип:** `type_name = type_plain | COLON type_ref_op type_ref_core`; `type_ref_core`
  (`NAME [dims]`) не создаёт `:` сам — ведущий токен добавляет `type_name` (сохранение range).
- **⚠ `!` — унарное логическое отрицание:** `factor: NOT factor` даёт `OP_LOGICAL` с
  текстом `"!"` и операндом в `m_right`.
- **⚠ Маркеры наследования (`::`/`_::`/`__::`) НЕ добавляют S/R-конфликтов:** `::` — `ns_start`;
  `_::`/`__::` — ОДНА продукция `class_type_base: ns_part NAMESPACE` (текст = `<ns_part> + "::"`).
- **⚠ Голый `::` как ИМЯ удалён из `name_no_attr`:** иначе `class_type_base: ns_start` (маркер `::`)
  давал R/R на lookahead LBRACE (`native_class_fwd: name LBRACE` vs `class_type_def: ... LBRACE`).
  Маркер читается по ТЕКСТУ терма (`::`/`_::`/`__::`), а не по TermID: `class_type_def` перезаписывает
  `m_id` головного терма на CLASS.
- **⚠ Маркеры видимости ЧЛЕНОВ тела класса — тот же приём, без нового нетерминала:** `class_member`
  принимает `ns_start` (public `::`) и `ns_part NAMESPACE` (protected `_::` / private `__::`)
  НАПРЯМУЮ (`_` приходит токеном NONE, но `ns_part: NAME | NONE` нормализует его в `_`). Число
  S/R-конфликтов не меняется. Текст нормализуется к полному маркеру; уровень читает
  AST-конвертер (`visibilityOf`).

- **⚠ Литеральный образец в позиции НАБОРА/границы — БЕЗ новых конфликтов:** `type_set_expr` и
  `template_param` принимают `OPERATOR_DUCK dictionary` (ветка/граница `~~ ( n: Int32, )`), а также
  `OP_COMPARE types` (`<~`/`<~~`) и `TILDE types` (`~`). Разбор
  однозначен: после `~~` тип начинается с `:` (`types`), образец — с `(` (`dictionary`); `%expect` = 6.
  **Метод-элемент в литерале (`( v(): Int32, )`) НЕ реализуется** (грамматика остаётся): правило `arg`
  общее для ВСЕХ списков (вызов/словарь/массив), вставка сигнатуры дала бы S/R и R/R с
  `member_name: name call member_type_opt`. Методы выражаются образцом-классом (`~~ :T`), поля — литералом.
- **⚠ `match` — оператор из обычных токенов:** `OP_COMPARE`/`TILDE`/`OPERATOR_DUCK` собраны в
  `match_op`; продукция `init_cond match_op match_body` (+ `attr`-форма). `<~`/`<~~` приходят как `OP_COMPARE`; `matches`
  принимает тип-образец и словарь (`~~ ( n: Int32, )`). `TermID::MATCHING` — только AST-узел.
  Значение всегда в `[...]`; безскобочная форма конфликтует с бинарным оператором
  (`TILDE`/`OPERATOR_DUCK`), поэтому её нет. `%expect` = 6 (добавление `dictionary` в `matches`
  конфликтов не увеличило).

- **⚠ Init-условия `[...]`: две формы одного условия:** `init_cond` (`[ объявления ; условие ]`)
  используется в `if_then`/`match`/while-предусловиях; `post_cond` (только условие) остаётся у
  постусловия `do-while` (`body REPEAT post_cond`). `cond_decl` — ТОЛЬКО `:=` без явного типа
  (`x := e`, `x? := e`, `&* x := e`): общий `assign_item`/`name types` добавляет R/R и S/R с
  элементами массива (`[a:T, b:T]`, `COMMA`, `EQ`). Проверено bison: выбранная форма оставляет
  `%expect 6`. Терм с объявлениями — `INIT_COND` (`Kind=InitCond`; объявления в `m_sequence`,
  условие в `m_left`), без объявлений — тот же терм условия. Конвертер распаковывает `INIT_COND`
  в `m_init` + условие оператора; в AST носитель не материализуется.

## Relations

- `syntax/term/term_types.h` (терминалы), `cmake/generate_parsers.cmake`, `syntax/parser`, `syntax/lexer`.
