# MEMORY.md

> scope: include/attrs
> role: persistent-memory
> last_reviewed: 2026-12-28
> review_period: 30

## Architecture

Чистый слой атрибутов: value-тип `AttrId` + дескриптор `Attr` + реестр `AttrPool` — единственная точка
регистрации. Отдельного `AttrType`-enum НЕТ: встроенные и пользовательские атрибуты идентифицируются
по имени. Разбор `@[...@]` (`ast::parse_attr`) только ИЩЕТ атрибут в пуле и регистрацию не выполняет —
иначе возник бы цикл `attrs ⇄ diag`. Детали реализации — `attrs/README.md`.

## Facts and invariants

- **⚠ `@[dependent@]` на методе — view-accessor:** результат зависим от получателя; пара const/non-const
  перегрузок (напр. `data^()`/`data()`) источник НЕ мутирует (не-const форма даёт изменяемый доступ),
  мутация — только не-const метод БЕЗ аналогичного const-метода. См. `semantic/ref` (`dependent_flow`).
- **⚠ `AttrId` — битовая маска, не индекс:** bits 0–23 — индекс в пуле, bits 24–31 — флаги обработки
  (builtin/analyzer/codegen/manual; 27–30 reserved). Атрибут без analyzer- и codegen-флага —
  «необработанный»: `-Wunhandled-attr` при любом использовании в AST; `-Wunknown-attributes` —
  незарегистрированное имя в `@[...@]`.
- **⚠ Потоковые атрибуты обрабатывает анализатор:** `attr::Thread` (`@[thread@]`), `attr::ThreadSafe`
  (`@[thread_safe@]`) зарегистрированы с analyzer-флагом; правила — `semantic/ref/thread_check`
  (`include/semantic/ref/thread_check.hpp`). На параметре атрибут может быть привязан к УЗЛУ ТИПА
  (`fn: @[thread@] F`), а не к `Parameter` — потребитель обязан проверять обе позиции. Применимость
  валидируется: `@[thread@]` — функция/метод/лямбда/launch-параметр (не переменная/поле/тип),
  `@[thread_safe@]` — маркер ТИПА при его определении ЛИБО самодостаточный маркер объявления/
  поля/ссылочного параметра (обязательство программиста; проверки «тип обязан быть помечен» на
  параметре нет). Обработчик ошибки тела (guarded-задача) — тоже параметр `@[thread@]`.
- **⚠ `hot`/`cold` — подсказки cost-model, потребитель `optimize` (не семантический анализатор):** обе
  зарегистрированы с analyzer-флагом (иначе `-Wunhandled-attr`), но читает их `flow::computeHotness`/
  `optimize`; на одном объявлении взаимоисключающи (конфликт — диагностика семантики), на переменной/поле
  и параметре — диагностика применимости. `@[cold@]` запрещает ТОЛЬКО специализацию: уровень
  представления (T1/T2/T3) от hotness не зависит.
- **Признак built-in выводится из `MapperRange` регистрации** (валидный диапазон = пользовательский),
  отдельного bool-поля нет. Регистрация уникальна по имени: повтор возвращает существующий `AttrId`.
- `manual`-бит ставится при ПРИВЯЗКЕ атрибута к узлу, не при регистрации; единственный публичный
  читатель origin — `attrIsManual(AttrId)` (`attrs/attr.hpp`). Авто-атрибуты функциональных эффектов
  (`func_const`/`func_pure`/`thread`) ставятся `addAttr(..., manual=false)` проходом
  `semantic/verify/function_attrs`.
- **⚠ `func_const`/`func_pure` — analyzer+codegen:** анализатор выводит/проверяет эффекты тела,
  кодоген эмитит C++-квалификаторы (включая авто-атрибуты). Атрибут `pure` (`@[pure@]`) остаётся
  без потребителя (`-Wunhandled-attr`). **⚠ Ручные `func_const`/`func_pure` требуют явного не-Void
  возврата и не применимы к конструктору/деструктору** (C++ отвергает const/pure на `void`);
  `func_const` запрещает чтение **через ссылочный аргумент** (C++ const не позволяет исследовать
  pointed-to data), чтение полей приёмника разрешено; `func_const`/`func_pure` **несовместимы с
  `noreturn`**; при обоих заданных в C++ печатается только сильнейший — `const`.
- **⚠ Атрибуты эффектов/путей выхода (единый проход `semantic/verify/function_attrs`):**
  `noexcept` (analyzer+codegen → `noexcept`), `noreturn` (analyzer+codegen → `[[noreturn]]`),
  `willreturn` (**analyzer only**, codegen снят: в C++ source-level аналога нет, IR-атрибут LLVM).
  Все три — с авто-выводом (`manual=false`) и ручной проверкой на противоречие телу
  (`-Wfunc-attr-mismatch`); применимы только к именованной функции/методу. **⚠ `[[noreturn]]`
  печатается единым builders функций (`cppFuncAttrPrefix`) — до decl-specifiers** (`[[noreturn]] virtual`),
  иначе комбинация с `virtual` даёт невалидный C++.
- **⚠ Wildcard-параметры builtin-атрибута принимают ЛЮБУЮ строку** (`matches_params` проверяет только
  число/значения дефолтов), поэтому токены валидирует семантика-потребитель: `@[coroutine(awaitable|yieldable)@]`
  разбирает анализатор объявления типа (неизвестный/повторный токен — Error). `@[coroutine@]` без скобок
  параметровой проверки не проходит вообще (использование на функции не ломается). `@[include@]` — 3
  wildcard-параметра (заголовок + `min` + опц. `removed`); стандарт-подобный аргумент с неизвестным написанием
  (`c++99`) отвергает `attr_applicability` (SemanticInclude), иначе он молча стал бы именем заголовка.
- **⚠ `optional` — публичный builtin (analyzer+codegen):** сахар `?` нормализуется парсером в
  атрибут; допустим только на переменной/поле/параметре функции. Применимость проверяется в
  семантике (вид узла) и при конвертации (роль/спец-позиции), поэтому атрибут не «молчаливый no-op».
- Дескриптор хранит параметры как `string_view` в SourceMapper: владение текстом не копируется.
- **⚠ Аргументы читаются ТОЛЬКО через `attr_args.hpp`:** `firstAttrArg` (`nullptr` при отсутствии
  атрибута/аргументов/пустом первом) и `includeDirective` — единственное место формы `#include`
  (пустой заголовок — `EXPECT`, молчаливой пустой директивы нет). **Форма:** `@`-префикс → как есть
  (пакетный заголовок); ПОЛНОЕ обрамление `<...>`/`"..."` → директива целиком; **голое имя → КАВЫЧНЫЙ
  инклуд** (`vector` → `#include "vector"`). Форма решается по ОБОИМ разделителям (не только ведущему);
  незакрытый разделитель (`<`/`"` без закрывающего) — ошибка ввода (`includeArgumentIsMalformed`),
  диагностирует семантика (`ErrorId::SemanticInclude`), а не тихий кавычный инклуд. Функции шаблонны по узлу, поэтому `attrs` не зависит от `ast`.

- **⚠ Стандартные C++/GNU-атрибуты объявлений (analyzer+codegen):** `nodiscard`/`deprecated`
  (необязательный reason-параметр), `maybe_unused`, `no_unique_address`, `likely`/`unlikely` — ISO,
  эмитятся как `[[...]]`; `always_inline`/`noinline`/`flatten`/`used`/`unused`/`visibility`/`aligned`/
  `packed`/`section` — GNU, эмитятся как `[[gnu::...]]`. `hot`/`cold` — подсказки `Optimize` И
  C++-атрибуты `[[gnu::hot]]`/`[[gnu::cold]]`. `inline` — C++-ключевое слово-спецификатор (НЕ `[[...]]`):
  кодоген эмитит `inline` в спецификаторах функции/метода; конфликты `inline`×`noinline` и
  `always_inline`×`noinline` (в т.ч. на методе). Применимость и аргументы проверяет
  `semantic/decl/attr_applicability` (единая матрица), поэтому сам пул только регистрирует флаги.
- **⚠ Носитель различает область переменной:** `Variable` — только модульная, `LocalVariable` —
  автоматическая. На локальной выразимы `deprecated`/`maybe_unused`/`aligned`; `used`/`section`
  требуют non-local storage, `visibility` у локальной игнорируется — эти сочетания отвергаются.
  `aligned(N)` ограничен 2^28 (предел объектного файла второго компилятора целевой матрицы).
  Цели `a, b := ...` — те же локальные переменные; skip `_`, `a, b = ...` и rest-мутация — не объявления (`DestructureNonDeclarationTarget`).
- **⚠ Члены `:Enum`/`:Variant` — отдельный носитель `EnumMember`:** для `Wrapped :Enum` (нецелый тип
  значений) и `:Variant` выразимы `deprecated`/`maybe_unused`/`unused`/`visibility`/`aligned`/`section`
  (атрибуты на `static const` объявлении члена) и `used` — ТОЛЬКО на out-of-class определении (clang
  игнорирует его на не-определяющей декларации). Для целочисленного `:Enum` (CPlain, члены —
  перечислители C++ `enum`) атрибуты генерируются ПОСЛЕ имени перечислителя; `used`/`section`
  (свойства переменной) невыразимы — конфигурируемая `EnumMemberAttr` (`-Wenum-member-attr=ignore`).
  Атрибуты элемента переносятся в AST при конверсии словаря (`appendDictElementsFromArgs`).
- **⚠ `comptime` на ветви `if` → C++ `if constexpr`:** `@[comptime@]` (и его keyword-алиас `constexpr`)
  применим к носителю `IfStatement` (матрица `semantic/decl/attr_applicability`); кодоген печатает
  `if constexpr (...)` (`cppIfConstexpr`, `emit_common.hpp`). Keyword `constexpr` — DSL-макрос-алиас
  `@[comptime@]` (`stdlib/core/dsl.src`), второго атрибута/имени нет.
- **⚠ `comptime` на ветви `if` БЕЗ условия (cond-маркер `_`) → C++ `if consteval`:** тот же атрибут
  `comptime`; `isNoneMarker(m_cond)` отличает consteval от constexpr (`StmtEmitter::generateIfToFile`,
  `stmt_control_emit.cpp`). DSL-макрос `@@ if consteval @@ @_CHECK_AREA_(function); [ _ ] @[comptime@] -->`
  («только внутри функции» через `@_CHECK_AREA_`). Требует C++23 (семантическая проверка `CppFeature::IfConsteval`).
- **⚠ `@[cpp_std("<min>"[, "<removed>"])@]` — декларативное требование стандарта:** регистрируется
  (analyzer+codegen), два аргумента (min обязателен; removed — стандарт deprecated/удаления); применимость —
  `semantic/decl/attr_applicability` (AttrKind::CppStandard, значения — `parseCppStandard`). Распространение
  по ОБЛАСТИ имён (локальный приоритет) — конвертер (`termToAst::propagateScopeCppStd`, материализует требование
  на объявления). Проверка при использовании под меньшим/устаревшим `--cpp-standard` — ошибка
  `SemanticCppStandardTooLow`/`SemanticCppStandardRemoved` (`semantic/verify/representation_checks`:
  сайт вызова + использование типа).
- **⚠ Носители без C++-декларации отвергают стандартные атрибуты явно:** `FunctionAlias` (`:-`),
  `NativeImport` (`:= %cpp ...`), `NativeMember`, `TypeSynonym`, `TypeUsage`, `LiteralElement`,
  `DestructureNonDeclarationTarget` — никакого тихого игнора.
- **⚠ Единая матрица покрывает и языковые C++-квалификаторы:** `const` (переменная/поле/параметр,
  **TypeUsage**, член нативного интерфейса `^`, метод — C++ `const`; на ctor/dtor запрещён),
  `thread_local` (модульная/локальная переменная), `comptime` (функция → `consteval`; модульная
  переменная → `constexpr` при `const`, иначе `constinit`), `virtual`/`override`/`final`
  (только метод; `final` — также тип `:Class` для запрета наследования). Тихий игнор на прочих носителях запрещён; захват лямбды — отдельный носитель
  `LambdaCapture` (атрибуты отвергаются). Синтетический элемент литерала (invalid range) с `Const`
  — внутренний маркер `$^`-capture, а не пользовательский атрибут; матрица его пропускает.
- **⚠ `inbounds` — атрибут ОПЕРАТОРА, а не объявления (analyzer+codegen):** `obj @[inbounds@] [i]`
  (продукция `lval_obj`, `syntax/grammar`) — opt-out проверки границ индексного доступа (прямой
  `(obj)[i]` вместо `trust::seq_at`). Единственные обработчики — `semantic/typer/access_resolver`
  (применимость: только Array/строка, не срез `a[i..j]`) + `semantic/typer/binary_typer` (запрет на
  прочих операторах) и `transpiler/emit/expr_container_emit` (эмиссия).
  В матрице применимости объявлений записан с carriers=0 → использование на объявлении/типе — ошибка.

- **⚠ `@[format("<archetype>", [strIdx], [firstToCheck])@]`** — wildcard-параметры (1..3 аргумента):
  строка `"printf"` — единственный архетип (printf); числовые параметры или отсутствие параметров —
  стиль `std::format` (`@[format@]`, `@[format(1)@]`, `@[format(1, 2)@]`). Формат-строка — ЛЮБОЙ
  аргумент объявления: `strIdx` (1-based, дефолт 1) задаёт её позицию; `firstToCheck` (1-based,
  дефолт `strIdx + 1` — следующий за форматом) — первый проверяемый аргумент-значение. Архетип и
  индексы разбирает/валидирует единый `format_check::parse_format_decl_args` (вызывается из
  `checkFormatArgs`), не `matches_params`;
  на объявлении функции контракт явный (из объявления/типа способ не выводится). На строковом
  литерале-вызове допускается `@[format@]`/`@[format("printf")@]` — явный способ при неоднозначности;
  выбранный способ материализуется записью выбора вызова ([call.single-entity-and-axes]).

- **⚠ `@[export@]` — НЕ C++-эмитирующий атрибут и НЕ для членов:** назначение — выбрать C/C++-символ свободной сущности (манглинг/`extern "C"`). Применимость — в единой матрице `semantic/decl/attr_applicability`: carriers `Function|Variable|NativeImport`. На члене C++-имя структурно (`<owner>::<member>`, проекция владельца) — `@[export@]` там отвергается ([fact.owner]/[antipatterns.forbidden]; второе имя-хранилище).

## Relations

- Разбор `@[...@]` → `AttrId` и привязка к узлам — `ast`; владелец `AttrPool` — `Context` (`session`).
