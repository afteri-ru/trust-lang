# MEMORY.md

> scope: include/semantic/verify
> role: persistent-memory
> last_reviewed: 2026-12-22
> review_period: 30

## Architecture

Пост-проверки после ядра: `verifyTypedAst` (полнота фактов, ICE-политика), `lint` (неиспользуемые
переменные), `format_check` (`@[format("printf", …)@]`), `trust_analyzer` (обработка trust-контрактов),
`function_attrs` (вывод/проверка `func_const`/`func_pure`/`@[thread@]`).
`LintHook` включается `FlagKind::Lint`; `format_check` и `trust_analyzer` вызываются из обхода;
`function_attrs` — отдельный пост-проход `SemanticPassRunner` после `core.finalize()`.

## Facts and invariants
- **⚠ `@[noexcept@]` и C-строковый возврат:** строковый литерал в теле функции с возвратом
  `ptr<const Char>`/`ptr<const WChar>` считается скаляром (статический указатель) в `bodyIsScalarOnly`
  (`function_attrs`), иначе ручной `@[noexcept@]` отвергался бы у нативных override (`what()`).
- **⚠ Модель исключений: `what()` = `@[reftype("ptr")@] Char^` (C++ `const char* what() const noexcept`):**
  объявления в `exceptions.src`/`stdcpp/stdexcept.src`/`stdcpp/system_error.src` — `@[noexcept@] .what^()`;
  `Error::message()` остаётся `StrChar`.

- **⚠ `NamingHook` — opt-in анализатор рекомендаций именования, НЕ включён по умолчанию:** гейт —
  feature-флаг `semantic::FlagKind::Naming` (`-Wnaming`); при выключенном флаге хук не входит в активный
  список (`isEnabled()`), накладных расходов нет. Находки — severity-диагностики
  `naming-class/-template/-function/-local` (default `Warning`; `-Wnaming-<кат>=error` повышает). Вид
  объявления: тип `::=` приходит как узел `Binary` с kind `TypeDecl` (НЕ сам `RecordDecl`; см.
  `completeForwardTypeName`) — категория/шаблонность по RHS; `ClassDecl`/`RecordDecl` — напрямую;
  `FuncDecl` — функция/шаблон (dunder-операторы camelCase не проверяются); `VarDecl` с `$` — локальная.
  **Пропускаются** библиотечные файлы (`stdlib`/`builtin` в пути) и макро-порождённые объявления
  (непустой `expansionChain` — иначе синтетическая entry `<модуль>_main_` ложно срабатывала бы).
  `as<Binary>()` — проверяемый каст (ICE при несовпадении kind) → вызывается ТОЛЬКО под `kind()==TypeDecl`.

- **⚠ `verifyTypedAst` — гейт полноты типизированной AST:** вызывается только на УСПЕШНОЙ семантике;
  нарушение — ICE-политика `reportInternalError` (Fatal в CLI, Error в LSP), не Warning. Проверяет и
  `FuncDecl::m_captures` (Internal-слот не входит в `children()`): каждый захват обязан быть
  `Capture` с `resolvedDecl` и валидным `resultType` — их читает dependent-flow/кодоген.
  `RefMakeExpr`: `m_lowering` выражения (тип-позиционная аннотация — `kUnset` при валидном `m_resultType`),
  `kFunctionPointer` — операнд `IdentName` с `resolvedDecl`=`FuncDecl`, валидность
  `templateArguments` и взаимоисключаемость явной (`m_explicitTemplateArgs`) / выведенной форм.
  Инварианты `CallSelection`/`CallResolution`: для разрешённого callable-таргета (кроме `kAggregate`, неразрешённого
  `kIndirect`, intrinsic и вызова с активным `runtimeDispatch`) `selection.callee` зарегистрирован в `CallableRegistry`,
  а `effectiveSignature` — материализованный функциональный тип; валидность `templateArguments`; `isExplicitTemplateArgsRequired` ⇒
  непустые `templateArguments`; `isNativeOverloadResolved` ⇒ материализованная `effectiveSignature`;
  согласованность размера `argumentCasts` с аргументами (и пустота при `argumentLowering != kDeclared`);
  `boundArguments` без `nullptr`-значений (кроме агрегатной формы); `RuntimeDispatchAlternative::resolution`
  — те же инварианты template-аргументов.
- **⚠ `verifyTypedAst` не видит тел импортированных модулей:** `ModuleNode` объявлен `AST_NO_SLOTS`,
  обход идёт по `children()`; инварианты формы импортируемых record проверяются в точке записи ([write-point-check]).
- **⚠ `format_check` не хранит проекцию `TChar`:** `TChar` — builtin БЕЗ встроенного C++-имени. `%ls`
  совместим только при фактической проекции `wchar_t`, которую даёт владелец целевых фактов
  (`TargetContract::typeCppFacts()`, ключ `TypeStore::cppFactsKeyOf`); аксессор —
  `format_check::tcharCppElementOf`. Второй записи «какой сейчас TChar» нет: u16/u32-проекция —
  явная диагностика семейства, не тихое понижение.
- **⚠ `{% ... %}` (`EmbedExpr`) — непрозрачно для анализа эффектов (как native-вызов):** тело, содержащее
  `{% ... %}`, даёт `Summary::unknownEffects`, поэтому авто-`func_const`/`func_pure`/`noexcept` НЕ выводятся,
  а ручной функциональный атрибут на таком теле даёт `-Wfunc-attr-unverified` (Warning). Иначе ложный
  `__attribute__((const))` сворачивает вызовы при `-O2` (молчаливый мискомпил).
- **⚠ `function_attrs` — ЕДИНЫЙ владелец эффектов тела (чистота и потокобезопасность):** summary-based
  IPA (локальные факты + неподвижная точка по единому AST-графу вызовов `AstCallGraph`
  (`semantic/verify/call_graph.hpp`); сходимость — SCC в обратном топопорядке, утилита
  `utils::graph.hpp`) ПОСЛЕ `core.finalize()`, ДО `verifyTypedAst`,
  только на AST БЕЗ семантических ошибок. Таблица эффектов временная (проход), постоянный результат —
  атрибут на узле (`manual`/auto бит). Авто-атрибуты: `func_const`/`func_pure` (только C++-безопасные
  скалярные не-шаблонные функции без `throw`/checked-арифметики/native-вызовов И без не-скалярных
  значений/копий в теле) и `@[thread@]` (доказанная потокобезопасность; методы и лямбды разрешены, но не
  шаблоны, `virtual`/`override`, корутины, `main`, конструкторы/деструкторы). Ручные атрибуты проверяются
  на непротиворечие (`-Wfunc-attr-mismatch`, Error); непрозрачное тело (native/import) — `-Wfunc-attr-unverified`
  (Warning). `mayThrow` — эффект (clang иначе теряет исключения). **Классификация «операция может бросить» НЕ дублируется:**
  единый предикат `analysis::throwsAtRuntime` (владелец — `analysis`; включает рантайм-проверки,
  `.at()`-bounds, any_cast, аллокацию).
  **Виртуальный вызов / generic-приёмник непрозрачны** (`CallableOverload::isVirtual`): тело статической
  реализации не контракт. Ручной атрибут — код пользователя и НЕ удаляется: противоречие только
  диагностируется (Error по умолчанию, отключаемая). Авто-атрибуты снимаются в начале прохода
  (`removeAutoAttr`), чтобы повторный прогон не сохранял устаревший вывод. `@[thread@]` к типу
  возврата не относится; launch-контракт (Void/параметры) проверяется в точке запуска
  (`semantic/ref/thread_check`; ошибка точки запуска — `-Wthread-unsafe-launch`). Тела импортированных модулей/методы вне основного AST — opaque
  (авто-атрибуты не выводятся); ручные атрибуты импорта — доверенный контракт.
- **⚠ Const-корректность (`function_attrs`, классический C++):** метод C++-`const` — ровно `^`/`@[const@]`.
  Такой метод пишет поле приёмника ТОЛЬКО если поле помечено `@[mutable@]` (→ C++ `mutable`), и вызывает
  на приёмнике (`$0`/неявно) — только const-методы СВОЕГО класса. Проверка опирается на ПРЯМЫЕ факты тела
  (`Summary::writtenReceiverFields` — VarDecl-поля; `nonConstReceiverCalls`), а НЕ на транзитивный
  `writesReceiver` (иначе ложная ошибка на «const-метод вызывает const-метод, пишущий mutable-поле»);
  транзитивность замкнута рекурсивно. `@[mutable@]` применим ТОЛЬКО к полю. Диагностики: 12524 (вызов
  мутирующего метода на const-приёмнике, в т.ч. неявном `this`), 12525 (запись непомеченного поля).
  `writtenReceiverFields` хранит пару `{fieldDecl, writeRange}` (место записи — для диагностики);
  поле явного `self.<field>`/`$0.<field>` находит `receiverFieldOf` по `IdentName::resolvedDecl`,
  который материализует `AccessResolver` через `findFieldAccess` ([fact.owner]) — не полагаться на его пустоту.
  На const-ОБЪЕКТЕ — только const-методы (владелец — `semantic/typer/method_call_typer`, код 12524).
- **⚠ Единственный SCC, мемоизированный в графе:** `AstCallGraph::components()` считает Tarjan ОДИН раз
  (`m_components`) и отдаёт const-ref; обе решётки (`solve`/`analyzeThreadSafety`) и признак рекурсии
  (`recursiveFlags`, потребитель `stack_check_infer`) используют один результат — повторного Tarjan нет.
- **⚠ Эффекты тела дают контракты по памяти, throw и путям выхода:** `func_const`/`func_pure` (память),
  `noexcept` (не бросает), `noreturn` (`[[noreturn]]`), `willreturn` (analyzer-only, без эмиссии).
  Пути выхода — структурный анализ (`exitsOfNode`): `try` имеет обработчик (пойманный бросок продолжает
  выполнение ПОСЛЕ блока — иначе ложный noreturn); именованный исход `%| value |%` (`ReturnStmt`) —
  возврат, неименованный (`ThrowStmt`) — бросок. Владелец
  метода (`MethodOwner`) — поле `FunctionRecord` ([fact.no-ordinal-coupling]: нет второго контейнера по тому же `FuncDecl*`).
- **⚠ Эффекты «внешних» данных разделены по ПРОИСХОЖДЕНИЮ (C++-контракт `func_const`):**
  `Target::Receiver` — приёмник (`$0`/поля this), `Target::RefArg` — pointer-like значение
  (ссылочный параметр, reference-like локальный handle, ссылочный захват). `Summary` хранит
  `readsReceiver/writesReceiver` и `readsRefArg/writesRefArg`. При вызове
  callee его эффекты приёмника переносятся на цель приёмника вызывающего (`edge.receiver`), эффекты
  ref-параметров — на ref-like аргументы (`edge.argTargets`/`argRefLike`); Local игнорируется.
  **⚠ Ручной `func_const` запрещает `readsRefArg`** (gcc/clang вправе оптимизировать чтение через
  указатель как отсутствующее — иначе небезопасная эмиссия `const`), но `readsReceiver` разрешает;
  авто-вывод `const` требует отсутствия ОБОИХ external-чтений, иначе ставится `pure`. Записи
  receiver/refArg запрещены и для `const`, и для `pure`. `func_const`/`func_pure` несовместимы с
  `noreturn` (безусловная ошибка, не отключается `-Wfunc-attr-mismatch`).
- **⚠ Provider-gate — НЕ ICE и НЕ в `SemanticPassRunner`:** `verifySemanticProviders` (semantic/verify/
  provider_check) вызывается Pipeline ПОСЛЕ успешной семантики и ДО HIR; ошибки — пользовательские `Error`
  (missing implementation / зависимая реализация), после них кодоген не запускается. Единый энумератор
  type-полей (`forEachNodeTypeField`) включает `RefMakeExpr` (`m_resultType`, `templateArguments`,
  типы явных `m_explicitTemplateArgs`) — provider-gate и `TypeCollector` видят те же поля.
- **⚠ Форматирование — единый владелец разбора/проверки `semantic/verify/format_check`:** архетипы
  `printf`/`format` (не связаны с типом строки/параметра). `@[format("<archetype>", [strIdx], [first])@]`
  — только явный на объявлении функции (индексы 1-based, по умолчанию 1 и 2; 1..3 параметра — wildcard).
  Для строкового литерала-вызова способ выводится по СОДЕРЖИМОМУ (`%...` vs `{...}`/`{$name}`), при
  неоднозначности — диагностика с требованием явного атрибута `@[format("printf")@]`/`@[format@]` на литерале;
  выбранный способ — обычный callee в `CallSelection` (`std::format` — синтетическое объявление
  с целевыми C++-фактами, либо runtime-функции `formatPrintf`/`formatDynamic`, [call.single-entity-and-axes]); атрибут `attr::Format` на узел вызова НЕ копируется (единственный факт — запись, [fact.owner]/[call.single-entity-and-axes]),
  гейт C++20 в `representation_checks` читает выбранный callee (`kFormatDynamic` и `std::format` — C++20; `kFormatPrintf` — без гейта; `@print`/`@eprint` — по выбранному runtime-символу `kTrustPrint`/`kTrustPrintErr`). Недостаток аргументов/тип/
  индекс/имя/синтаксис — `Error` (`DiagId::Format`); избыток/неиспользованные аргументы — `Warning`
  (`DiagId::FormatExtraArgs`, `-Wformat-extra-args`), как в C printf/`std::format` (лишние аргументы
  легальны). format-стиль: типы-спецификаторы — типизированный `FormatArgType` (символ грамматики —
  единственный `formatArgTypeFromChar`); именованные `{$name}` + `name=value` пересчитываются в явные
  позиционные индексы (`rewrite_format_string` по span'ам парсера) и материализуются переписыванием текста
  литерала-аргумента (порядок аргументов/вычисления сохраняется); смешение auto и явных числовых индексов запрещено. Runtime-строка format проверяется
  динамически (`trust::formatDynamic`, fail-closed), printf-стиль литерала — `trust::formatPrintf`
  (типизированный `PExpect` + проверка типов).
- **`@[format("printf", strIdx, firstToCheck)@]`** — индексы 1-based (GCC); `strIdx` по умолчанию 1,
  `firstToCheck` — `strIdx + 1` (формат-строка — ЛЮБОЙ аргумент объявления; по умолчанию следующий
  за ней). Разбор — единый `format_check::parse_format_decl_args` (используется `checkFormatArgs`);
  `%s` ожидает `const char*`, StrChar-значение требует `.c_str()` (литерал допустим).
- **⚠ trust-контракты:** `collectChildren()` их не отдают — ядро обрабатывает явно; severity `-Wsolver`
  действует только когда `--solver-mode` НЕ задан. В Pre имя самой функции — ошибка; в Post имя функции
  = возврат. **Защита от авто-вывода:** тип с trust-условиями не выводится автоматически — ошибка с
  требованием явной аннотации.
- **Lint:** `-Wlint` / `-Wlint=aggressive` (значение — строковая политика флага, не severity-набор).

## Relations

- `semantic/core` (обход), `semantic/typer` (факты типов), `diag` (опции/severity), `analysis`
  (`RuntimeCheckKind` — не здесь).
