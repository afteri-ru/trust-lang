# Version history

## [Release v0.7.0](https://github.com/afteri/trust-lang/releases/tag/v0.7.0)

## Unreleased — унификация ABI модулей с C++

- **Модуль больше не входит в бинарный ABI.** C++-имя выводится только из области имён
  (`ns::f` → `ns::f`); кодированное имя модуля (``<enc>``) — лишь имя заголовка `<enc>.hpp` и база
  entry-функции `<enc>__main__`.
- **`\path::name` удалён полностью** (значение/тип/цель алиаса/using; грамматика не принимает):
  единственный механизм ввода имён — импорт + область имён. Module-алиас и module-цель `using` удалены.
- **Алиасы (единый синтаксис, LHS — только имя):** алиас идентификатора `f :- g;` / `f :- ns::g;`
  и **алиас области имён** `a :- ns::;` (цель с завершающим `::`, использование `a::name()`; область
  резолвится по видимым модулям — модульная квалификация в синтаксисе не требуется).
- **Изоляция одноимённых экспортов — область имён программиста** (`ns:: { ... }`). Одноимённые
  ОПРЕДЕЛЕНИЯ разных модулей в одной области — коллизия, диагностируемая до линкера.
- **Единый обратимый кодек trust-имени в C++-идентификатор** (`utils::encodeIdent`/`decodeIdent`)
  вместо префиксов `c_`/`cpp_`/`ru_`/`u8_`: безопасное ASCII — тождественно, прочее — маркер `_u_`;
  ключевые слова C++ экранируются. Кодек инъективен.
- `@[export("…")]` по-прежнему задаёт явное C/C++-ABI-имя (в т.ч. `extern "C"`).
- **Элементы строк — базовые типы `Char`/`WChar`** (C++ `char`/`wchar_t`): `StrChar`/`StrWide` используют
  их как элемент; C-строка — производный указатель `@[reftype(ptr)] Char^`/`WChar^`
  (`const char*`/`const wchar_t*`). `c_str()/data()` обеих строк — const-методы с контрактом
  `@[dependent]` (view в буфер строки).
- **Символьные и строковые типы — по ОДНОЙ группе; символ — не число.** Все символьные типы — группа
  `kChars` (42), все строковые — `kStrings` (43); категория обеих — `Strings`. Прежние группы
  `kChar`/`kWChar`/`kStrChar`/`kStrWide` удалены (коды 9/10/40/41 не переиспользуются). Арифметика над
  символами/строками отсутствует: приведение к числу — только явное (`:Int32(ch)`). `Data` группы — код
  семейства (не ширина): `WChar` больше не зависит от платформенного `sizeof(wchar_t)`; ширина символа —
  целевой факт `TargetContract::charWidthOf` (для `wchar_t` — по целевому triple). SMT-сорт символа —
  BitVec найденной ширины, при отсутствии C++-реализации — неинтерпретированный.
- **Семейства строк/символов: `<Element>` / `Str<Element>`.** `Char`/`Char8`/`Char16`/`Char32`/`WChar` +
  `StrChar`/`StrChar8`/`StrChar16`/`StrChar32`/`StrWChar` (Data: 1..5); `TChar`/`StrTChar` (Data=6) —
  предобъявление БЕЗ реализации, C++-проекцию выбирает код программы provider-модулем
  (`\builtin\str_tchar_wchar/u16/u32`); `SysChar`/`StrSysChar` — алиасы `WChar`/`StrWChar`. `StrWide`
  переименован в `StrWChar` (ABI). Литералы: `"…"`→StrChar, `u8"…"`→StrChar8, `u"…"`→StrChar16,
  `U"…"`→StrChar32, `L"…"`→StrWChar, `'…'`→StrTChar (префикс кодогена — по C++-типу `TChar`).
  Формат-вызов (`"…"(args)`) допустим только на `StrChar`/`StrWChar`: прочие семейства — явная диагностика
  (std::format не принимает их форматные строки).
- **Unicode-кодеки строк — единый рантайм-примитив (`@trust/unicode.hpp`).** `toNarrow()`/`toWide()` есть у
  всех семейств (у `StrChar8/16/32` — новые методы): конверсия идёт через кодовые точки, поддержаны
  суррогатные пары UTF-16 и не-BMP кодовые точки; контракт строгий — невалидная последовательность даёт
  ошибку выполнения, без подмены U+FFFD. Прежний `@trust/utf8.hpp` удалён (единственный владелец кодеков —
  `unicode.hpp`).
- **`:Any` хранит любое строковое семейство.** Быстрая ветка носителя обобщает значение по семейству:
  `std::string`/`std::u8string`/`std::u16string`/`std::u32string`/`std::wstring` (точный семейный код — в
  теге `QualType`; `sizeof(Any)` не меняется; код `StrTChar`=6 принимает любую из трёх широких форм —
  проекция выбирается программой). Извлечение (`:Str<Element>(x)`, `~`, печать) перекодирует текст
  единым кодеком; `~` на стёртом теге сопоставляет производный строковый класс с его базой.

- **Формат-вывод для всех строковых семейств.** `std::formatter`-специализации генерируемых строк
  (`StrChar/StrChar8/StrChar16/StrChar32/StrWChar/StrTChar`) форматируют ЗНАЧЕНИЕ в кодировке контекста
  (char → UTF-8, wchar_t → wide) через единый кодек; `@print` принимает и широкую формат-строку
  (`std::wformat_string`, вывод перекодируется в UTF-8). Форматной строкой могут быть только
  `StrChar`/`StrWChar`: `u8/u/U/'…'` и любое не-литеральное выражение — явная trust-диагностика
  (в т.ч. на пути `@print`).

- **`%ls` и `TChar`.** При проекции `TChar`=`wchar_t` `printf("%ls", '…')` и `s.c_str()` совместимы; при
  `char16_t`/`char32_t` — явная trust-диагностика семейства («projected as 'char16_t': %ls requires
  wchar_t»). Проекция читается у владельца целевых C++-фактов (`TypeCppFacts`), второго хранилища нет.

- **Кросс-семейный аргумент вызова — явная диагностика.** Единая проверка `checkArgumentFamilyMismatch`
  (`semantic/typer/arg_casts`, при разрешённой сигнатуре: методы/нативные перегрузки) и её вызов в
  `typeNativeCall` для ЕДИНСТВЕННОЙ нативной сигнатуры (у этой ветки нет `resolvedSignature`). Раньше
  `f(L"x")` при параметре `StrChar` проходил семантику и падал только в C++ (`checked_cast`). Предикат
  семейства — `types/group.hpp::isCharStringFamilyGroup` (единственный). Прямой каст `:Str<Element>(s)`
  между семействами также отвергается (конверсия — методы; источник `:Any` разрешён).

- **Смешение семейств в литерале коллекции — ошибка.** Единый `resolveUnionType` (`container_typer`) при
  ненулевом узле-литерале диагностирует разные семейства одной группы (`isCharStringFamilyGroup`) —
  `["a", u"b"]`/`:Array(...)`/тензорный инициализатор; гетерогенность ГРУПП (число+строка) остаётся
  замкнутым variant (T2). Контекст не-литерала (enum/destructuring) передаёт `nullptr` — там правило
  смешения семейств не применяется.


## [Release v0.6.0](https://github.com/afteri/trust-lang/releases/tag/v0.6.0)

Подробнее на сайте: https://trust-lang.net/ru/blog/releases/v0.6.0/
English version:   https://trust-lang.net/en/blog/releases/v0.6.0/


## [Release v0.5](https://github.com/afteri/trust-lang/releases/v0.5.0))

Complete rework of the project's code base with a name change (** NewLang -> TrustLang**).
This release is the first after the switch to agent-driven development and is intended
to capture the state after a fundamental architecture refactoring.

Currently only a minimal set of language instructions is implemented (variable and
function declarations, built-in code blocks, etc.), as the main focus is on building
a full ecosystem: a VS Code plugin, and LSP and DAP servers for code debugging.

### Standard features (as in conventional compiled languages)
- Transpilation to C++ followed by build via generated Makefile.
- Lexical and syntax analysis using Flex/Bison.
- Macroprocessor and DSL macros.

### Project-specific features
- **Transparent display of generated code fragments:** a built-in source map (trust <-> C++)
  embedded into the ELF `.debug_trust_map` section; LSP and DAP allow navigation between
  the source trust code and the generated C++, and setting variable values in both files.
- **VS Code extension:** syntax highlighting and LSP integration.
- **LSP server (`trust-lsp`):** Go to Definition, hover, inlay hints, document links,
  incremental synchronization and debounce.
- **DAP server (`trust-dap`):** prototype debugging via GDB/MI with trust <-> C++ position translation.
- **Solver (SMT-LIB 2):** prototype formula generation and optional Z3 integration for formal
  verification (Trust Checking).

## [Release v0.4 (23.03.2024)](https://github.com/rsashka/newlang/releases/tag/v0.4.0))

## New features and changes in the syntax of NewLang v0.4
- Reworked the definition of object types using [prefix naming (sigils)](https://newlang.net/docs/syntax/naming/)
- Interrupting the execution flow and returning can now be done for [named code blocks](https://newlang.net/docs/ops/throw/).
- Simplified the syntax for importing [native variables and functions (C/C++)](https://newlang.net/docs/types/native/)
- Stabilized the syntax for [initializing tensor, dictionary, and function argument values](https://newlang.net/docs/ops/create/#comprehensions) with initial data.
- Added built-in macros for writing code using keywords in a [DSL style](https://newlang.net/docs/syntax/dsl/)

## New compiler features (nlc)
- Completely redesigned the macroprocessor.
- Reworked the compiler architecture with division into parser, macroprocessor, syntax analyzer, interpreter, and code generator.

## Miscellaneous
- The documentation [website](http://newlang.net) has been translated to [Hugo](https://gohugo.io/) and made bilingual.
- Instead of binary builds, a section [Playground and example code](https://newlang.net/playground/) has been added to the website for small experiments.
- Transition to clang-16 has been completed (transition to clang-17 and newer is planned after full implementation of coroutines and support for extended floating-point number formats).
- The number of project contributors has increased to more than one!

------

## [Релиз v0.3 (07.11.2022)](https://github.com/rsashka/newlang/releases/tag/v0.3.0)

### Новые возможности и изменения в синтаксисе NewLang v0.3

- Простые чистые функции удалены.
- Зафиксирован синтаксис операторов проверки [условия](https://newlang.net/ru/ops.html#условный-оператор) и [циклов](https://newlang.net/ru/ops.html#операторы-циклов). 
- Оператор цикла **while** теперь поддерживает конструкцию [**else**](https://newlang.net/ru/ops.html#операторы-циклов).
- В синтаксис NewLang добавлены [пространства имен](https://newlang.net/ru/syntax.html#пространства-имен).
- Реализована часть концепции ООП и добавлена поддержка [определения классов](https://newlang.net/ru/type_oop.html).
- Переработана идеология [возвратов из функции и обработки исключений](https://newlang.net/ru/newlang_doc.html#операторы-прерывания-выполнения-оператор-возврата).

### Разное версии 0.3

- Выполнен переход на clang 15
- Реализован вызов функций с помощью libffi
- Сделана полноценная поддержка Windows

------

## [Релиз 0.2 (11.08.2022)](https://github.com/rsashka/newlang/releases/tag/v0.2.0)

### Новые возможности и изменения в синтаксисе NewLang 0.2

- Добавлены макросы (появилась возможность использовать более привычный синтаксис на основе ключевых слов)
- Реализованы итераторы
- Добавлен новый тип данных - рациональные числа не ограниченной точности
- Многострочные комментарии стали вложенными
- Имена встроенных типов переименованы с указанием размерности

### Другие важные изменения в версии 0.2

- Вместо использования gcc перешел на clang, а libffi замененил на JIT компиляцию вызова для нативных функций
- В релиз добавлены бинарные сборки для Linux
- Начало портирования кода на Windows

------

## [Релиз 0.1 (24.06.2022) - первая публичная версия](https://github.com/rsashka/newlang/releases/tag/v0.1.0)

- Представление общей концепции языка
- Сборка тестов и примеров под Linux из исходников
