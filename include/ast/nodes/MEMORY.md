# MEMORY.md

> scope: include/ast/nodes
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

Определения классов узлов (expr/decl/stmt/contract) и общие помощники. Публичный путь —
`ast/ast_nodes.hpp`; части извне компонента не включаются.

## Facts and invariants

- **⚠ Идентичность узла-объявления:** `DeclId` хранится на объявлении (`Decl`) или на `TypeDecl`-обёртке
  (alias без объявления-ребёнка); обобщённый аксессор узла — `declarationIdOf(node)`, типизированный —
  `Decl::declId()`. У `TypeDecl` с телом приоритет всегда у объявления-ребёнка (одна идентичность на
  объявление). Вычисление идентичности по адресу запрещено; синтетика получает `DeclId` только через
  `location::syntheticDeclId` (детерминированный ключ, зарезервированный диапазон).
- **⚠ Выбор вызова, аргументные факты и план рантайм-выбора — единственные факты на узле вызова:** `CallResolution callResolution` (аргументные факты: `boundArguments`, `argumentCasts`, `templateArguments`, `isExplicitTemplateArgsRequired`, `isNativeOverloadResolved`; поля приватны, чтение только через аксессоры, запись — писательский API семантики; писатель — семантика; на `CallExpr`/`Binary`/`RefTakeExpr`/`RefMakeExpr`/`DictLiteralNode`) и `CallSelection selection` на `CallExpr`/`Binary` (вкл. `MemberAccess`)/`RefTakeExpr`/`DictLiteralNode` (данные приватны — чтение только аксессорами `callee()`/`effectiveSignature()`/`methodOwner()`/`axes()`, читатели — через фасад `ast::callSiteOf`; `callee` — `CallableId`=`DeclId` выбранной сущности, зарегистрированной в `CallableRegistry` (`CallableOverload` либо `BuiltinOp`), `effectiveSignature` — эффективная сигнатура, `axes` — ортогональные оси формы вызова (`CallAxes`: `CallSyntax` — direct/dot/explicit-instance/qualified-static/explicit-template; `CallCalleeKind` — function/operator/conversion/constructor/aggregate/indirect; метод — `function` с `methodOwner`; ctor включает альтернативу `:Variant`; `aggregate` — без callable; `indirect` — callee-выражение), `methodOwner` — владелец объявления метода (для qualified-static — тип-владелец статического члена); писатель — семантика через единый writer-API (`applyCallSelection` для именуемой формы, `applyAggregateSelection`/`applyIndirectSelection` — без `callee`, `applyAggregateInitialization` — агрегат + bound-аргументы, `finalizeResolvedCall` — из `CallOutcome`), прямые присваивания полей `selection` на узлах запрещены (оператор пишет через `applyCallSelection`), кодоген читает); `RuntimeDispatchPlan runtimeDispatch` ([call.runtime-dispatch]: `kind` `kVariant`/`kTypeSet`, альтернативы с `alternativeIndex` в носителе и `selection` — тот же единый факт `CallSelection` (`callee` — `CallableId` реализации, `effectiveSignature`, `axes`, `methodOwner`), `argumentCasts`, `templateArguments`; писатель — `semantic::planClosedDispatch`, читатель — `transpiler`). Второго представления формы нет. Оси описывают ТОЛЬКО форму выражения/проекции вызова (имя по `DeclId` или callee-выражение для `isValueCalleeCall`); категория callee (объявленная перегрузка либо builtin-операция: intrinsic/runtime-символ) читается из записи `Callable` по `DeclId` (`builtinOpOf`), а не из осей ([call.single-entity-and-axes]); tensor-методы, call-operator и variant-конструктор — синтетические `CallableOverload`-объявления, `std::format` — синтетическое объявление с `signatureDependent`; понижение аргументов (print/format/варargs-runtime) — факт записи `Callable` (`argumentLowering`). `IdentName::resolvedDecl` — узел объявления для value-ссылок/имени; `resolvedBuiltin` — идентичность встроенной вызываемой операции (`DeclId` дескриптора каталога); `resolvedStaticOwner` — тип-владелец квалифицированного члена `Type::member` (статическая ссылка/вызов и явная instance-форма).
- **⚠ `CallResolution::boundArguments` — записи `BoundArgument{value, defaultDecl}` ([fact.no-ordinal-coupling]):** узел значения
  невладеющий; `defaultDecl` валиден ⇔ аргумент подставлен из default-выражения объявления. Кодоген
  эмитит для такого слота вызов аксессора (не выражение). Единая проекция — `ast/value_slots.hpp`.
  Материализованный формат-вызов хранит формат-строку как `boundArguments[0]` (ссылка на узел callee:
  литерал или выражение runtime-строки) — отдельного поля формат-строки в `CallSelection` нет.
- **⚠ Наборы типов (`:A + :B`) — узел `Sequence` (kind `TypeSet`), НЕ отдельный класс:** члены — `TypeSetMember`,
  знак — в тексте. Разворота в N `FuncDecl` нет: комбинации проверяет семантика; в кодоген набор попадает
  только как ЗНАЧЕНИЕ и даёт явную ошибку.
- **⚠ `IncDecOp` (`++`/`--`) — kind класса `Binary`, УНАРНЫЙ:** глиф один, позицию кодирует СЛОТ операнда
  (постфикс → `m_left`, префикс → `m_right`). `Binary::m_op` заполняется один раз из Term; неизвестный глиф —
  `EXPECT`.
- **`RefTakeExpr::TakeLowering::UserOperator`:** `*obj` для типа с объявленным `` `*` ``; вариант выбирает
  СЕМАНТИКА (до ссылочной ветки).
- **⚠ `<T...>` у `FuncDecl`/`RecordDecl`/`ClassDecl` — `Parameter::isTypePack`/`TemplateParam::isTypePack`:** обязан сохраняться из
  `pterm->m_isPack` при построении template-параметров.
- **⚠ Роль позиции списка — типизированный УЗЕЛ, не поле-форма:**
  `Parameter` (`m_params`, плюс `resultType`/`isTypePack`), `TemplateParam` (`m_templateParams`,
  `m_type`/`isTypePack`/`isValueTemplateParam`/`isTemplateDefault`), `Capture` (`m_captures`,
  `m_refCapture`/`resolvedDecl`), `CallArgument` (kind `PositionalArgument`/`NamedArgument`,
  `m_type`+`m_value`), `ElementMember` (kinds `DictElement`/`EnumMember`/`VariantMember`,
  `m_type`+`m_value`+`resultType`), `TypeSetMember` (`m_type`, знак в `text()`). Структуры классов
  различаются по роли; kind↔класс N:1 только при совпадающей структуре. Потребитель не проверяет
  роль по наличию `m_value`/пустоте `text()`.
- **⚠ Системные имена — типизированные листья исходного вида:** `$N` — `ArgRefExpr` (семантика
  понижает `$0` в `SelfExpr`), `$^` — `SystemRefExpr` kind `LastResultRef` (переписывается
  `captureLastResult`), `$$`/`$*` — `SystemRefExpr` kind `ParentRef`/`ArgsDictRef` (в неподдержанной
  роли — диагностика `SemanticSystemRefUnavailable`, НЕ текстовая проверка IdentName).
- **⚠ многоточие — kind `Filling`/`Ellipsis` на классе `Sequence`:** операнд — единственный/последний
  ребёнок `m_body`; список МАТЕРИАЛИЗУЕТ семантика, полей capacity/fillCount нет. `Sequence::lower` понижает
  их `m_body` как ОПЕРАНДЫ.
- **`CallExpr::resultType`** — тип результата конструктора record-шаблона, разрешённый семантикой по
  типу-цели (`Box(...)` → инстанциация); кодоген не полагается на CTAD.
- **`RecordDecl` (kind `StructDecl`) — единый Struct/Class:** отличие — имя абстрактной базы, не флаг.
  `m_body = nullopt` — forward.
- **Лямбда — `FuncDecl`:** признак `isLambda()`; синтетическое имя `_lambda_<idx>_<offset>` (в скоуп не
  регистрируется, C++ не эмитится); захваты вне `children()`. Вид захвата — `Capture::m_refCapture`
  (единственный владелец; value/reference). **⚠ Тип ЗНАЧЕНИЯ лямбды — `FuncDecl::inferredValueType`
  (писатель — `VarTyper::typeLambdaNode`):** обычная лямбда — `FunctionTypeData` (`std::function`);
  generic-лямбда — номинальный closure-тип (`ClosureTypeData`). `ExprFacts::exprState` только читает
  факт. **⚠ Атрибуты захвата переносятся в
  `Parameter`/`Capture` (`attachTermAttrs`)** — для ref-формы атрибут лежит на ИМЕНИ-цели (`&`-терм его не несёт),
  поэтому переносятся оба источника; иначе атрибут молча теряется и матрица применимости
  (`LambdaCapture`) не может его отвергнуть.
- **Сравнение типов (`~`/`~~`/`~~~`/`<~`/`<~~`) — единый факт `Binary::m_typeCheck` (`TypeCheckPlan`):**
  `kFolded` — статический ответ; `kRuntimeNominal` + `NominalRuntimeMode` — runtime `~`;
  `kRuntimeInterface` — method-таблица `<~`/`<~~`; `kRuntimeName` — строковое имя; `kUnclassified` — ошибка.
  `pattern` — КАНОНИЧЕСКИЙ TypeId образца.
- **⚠ Type-ветви `match` — тот же план на КАЖДЫЙ паттерн:** `MatchCase::patterns` — один контейнер
  записей `MatchCasePattern{node, check}` ([fact.no-ordinal-coupling]); семантика пишет `check`, кодоген только читает. `~~`/`~~~`
  динамической формы не имеют; `<~`/`<~~` динамически требуют method-таблицы.
- **⚠ Биндинг `case(x:T)` — запись паттерна `MatchCasePattern::binding` (`VarDecl`, слот `Internal`) +
  `MatchNarrowForm`:** связь «паттерн ↔ биндинг ↔ план» — одна запись ([fact.no-ordinal-coupling]). Форму извлечения
  (`dynamic_cast`/`std::get_if`/`ptr`/`shared`) пишет ТОЛЬКО семантика (`analyzeMatchBindings`), кодоген
  читает ([fact.owner]/[fact.single-derivation]); биндинг допустим лишь в одиночном номинальном `~`-паттерне, источник — значение/ссылка/
  `ptr`/`shared` (не `:Any`). `VarDecl::m_isMatchBinding` → `initKind()==Bound` (значение даёт конструкция).
- **Переполнение — `Binary::m_overflowCheck`:** классифицирует семантика, кодоген читает; `nullopt` — вне
  класса, `true` — знаковая машинная.
- **⚠ `CallExpr::selection.effectiveSignature` — ЭФФЕКТИВНАЯ сигнатура вызова** (подставленные типы, пак развёрнут):
  авторитетна для арности/типизации и — через `argumentCasts` — для приведения аргументов. Ставится и для
  МЕТОДОВ; `boundArguments` — элементы `CallArgument::m_value` в порядке параметров (кодоген читает `boundArguments`).
- **⚠ Оси формы вызова `CallAxes` — валидность комбинации ([call.single-entity-and-axes]):** `isValidCallAxes(axes)` — не-именуемые формы
  (operator/conversion/constructor/aggregate/indirect) существуют ТОЛЬКО с `CallSyntax::kDirect`; `kFunction`
  допускает все syntax. Оси строятся ТОЛЬКО именованными фабриками (`directFunctionAxes`/`dotFunctionAxes`/
  `operatorCallAxes`/…); `verifyTypedAst` проверяет валидность.
- **⚠ `CallResolution::argumentCasts` (CallExpr/Binary/DictLiteralNode/RefTakeExpr/RuntimeDispatchAlternative) — материализованные цели неявных конверсий** (`materializeArgCasts`); эмиттеры печатают строго по слотам.
- **⚠ Оператор-объявление — `FuncDecl` с `m_isOperator`;** отдельных kind/классов нет, идентичность —
  системное имя. `_..._` зарезервировано. Факт «выбранный оператор» — единый факт выбора `CallSelection`
  ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): `callee` (`DeclId`), `effectiveSignature`, оси `axes.calleeKind=kOperator` (member vs free —
  по `methodOwner`);
  ставится ВСЕГДА (в т.ч. для единственной сигнатуры) — единый explicit-диспетч. `native`/`namespacePath`
  в узел не копируются: кодоген читает их по `callee` из объявления/реестра (`DeclCppFacts`/`CallableOverload`).
  Конструктор (`CallExpr`/`DictLiteralNode`) и оператор несут тот же `CallSelection` (единый владелец факта выбора).
- **⚠ `Binary::m_indices` (ArrayAccess) и `m_right` — РАЗНЫЕ узлы:** `m_right` — отдельный узел первого
  индекса (его читают SMT- и C++-кодоген), `m_indices` — полный список индексов (`a[i,j]`). Это не один
  объект: анализировать нужно ОБА, иначе `m_right` остаётся неразобранным (тип не выведен).
- **⚠ `isRangeIndexAccess(Binary)` — ЕДИНЫЙ предикат СРЕЗА `a[i..j]`:** единственный индекс —
  `RangeExpr`; срез Array/строка (view) и тензора (Tensor-срез). Читают семантика (`AccessResolver`) и
  кодоген для маршрутизации спецпутей ([fact.owner]: одно решение — один предикат). Мульти-индекс `a[i,j]`
  спецпутём НЕ маршрутизируется — идёт единым оператором `_getitem_`.
- **⚠ Расширенный тензорный индекс (`...`/`:None`) — ЕДИНЫЙ разбор `expandTensorIndex` + предикат
  `isExtendedTensorIndex`:** `...` раскрывается в «остальные оси» (`Keep`), `_` (`:None`) вставляет новую ось
  (`NewAxis`), прочие — `Select`. Общий для семантики (тип под-тензора) и кодогена (цепочка `select`/`unsqueeze`;
  [fact.owner]/[fact.single-derivation]). `:None` распознаётся каноническим `isNoneMarker` (не текстовым сравнением `"_"`).
- **⚠ Вариант наследования баз — ПОЛЕ рядом с базой:** `RecordDecl`/`ClassDecl` хранят базы как
  `TypeBase{type, access}` / `NativeBase{cppName, access}` (`access` — `trust::Visibility`). Маркер в
  синтаксисе — standalone-элемент списка (`::`/`_::`/`__::`), действует на все последующие базы до нового;
  дефолт — Public для ВСЕХ типов. Признак маркера — по ТЕКСТУ терма, не TermID.
- **⚠ Видимость ЧЛЕНОВ тела класса — `AstNodeBase::visibility` (member-смысл):** единый
  `convertClassMembers` трактует standalone-маркер как уровень для ВСЕХ последующих членов и в
  `m_body`/`m_definition` НЕ кладёт; каждому члену ставится текущий уровень (дефолт Public). Кодоген
  печатает `public:/protected:/private:` при смене уровня В ПОРЯДКЕ ОБЪЯВЛЕНИЯ.
- **⚠ `IdentName::resolvedTypeId` — материализованный тип-имя:** пишет семантика, кодоген рендерит без
  резолва; `INVALID` = не тип. `IdentType::resolvedState` — ПОЛНЫЙ тип аннотации, материализуется один раз
  `resolveTypeRef`; кодоген НЕ переприменяет квалификаторы.
- **⚠ `IdentType::m_memberPath` — ссылка на ЦЕПОЧКУ член-ТИПОВ владельца-инстанса** (`Owner<...>::A::B`,
  grammar `t_member_core`): имена членов — структурированный путь (не строка), владелец — сам узел
  (имя + типовые аргументы). Квалифицированное имя члена (`A::B`, единый `ns_part`) разворачивается в
  компоненты СТРУКТУРНО из `m_left`-цепочки терма; НЕ разбирается из текста. Резолв — семантика
  (`resolveMemberTypeOf`, свёртка по владельцу); `resolvedTypeId` — КОНЕЧНЫЙ член-тип.
- **⚠ MemberAccess: тип vs значение:** `lhsType` одинаков у `s.field` и `MyStr.field`; тип-операнд
  определяется `IdentName::resolvedTypeId`, иначе кодоген эмитит `(obj).field`.
- **⚠ Единое определение `Definition` (`FuncDecl::m_definition`, `RecordDecl::m_definition`):** payload'ы
  (`m_body` XOR `m_forwardedTo`) приватны, задаются только фабриками (`fromBody`/`forwardTo`);
  `DefinitionKind` — ПРОИЗВОДНЫЙ. Нативная привязка — `Decl::m_bindsNativeCpp`; C++-имя — у владельца
  `target::DeclCppFacts` под `DeclId` (до назначения id — `m_pendingNativeCppName`). Доступ —
  `definitionKind()`, `isDefinition()`, `body()`, `forwardingTarget()`; `hasImplementation()`.
  `isNativeImport()/isNativeExport()` — производные в базе `Decl`. Пустое тело `f() := {};` — определение.
- **⚠ `VarDecl::initKind()` — ПРОИЗВОДНЫЙ факт, поля-состояния нет:** `Forward`, `DeferredInit` (`x := _`),
  `Uninitialized` (`x:T := _`), `Initialized`, `Bound` (`catch(e:T)`, `m_isCatchBinding`). Экспорт требует
  `Initialized`; роль (`nativeRole()`) — производная от `initKind()` и нативного имени.
- **⚠ `SystemName` — отдельный узел литерала системного имени, не идентификатор:** создаётся конвертером
  только для аргумента-символа (`funcname(`==`)`); как значение не разрешается.
- **⚠ `TryCatchStmt::m_finally` — тело `finally`; контроль передач запрещён:** `return/throw/break/continue`
  внутри диагностируются при конвертации (вложенные `FuncDecl` не считаются внешним переходом).
- **⚠ Init-условия — `IfStmt`/`WhileStmt`/`MatchStmt::m_init` (список `VarDecl`):** else-if — вложенный
  `IfStmt` в `m_else`, а не список ветвей; видимость — как в C++. `$^` в init/условии запрещён.
- **⚠ `optional` (`VarDecl`/`Parameter`) — builtin-атрибут:** `x?` — сахар; семантика материализует
  `Optional<T>`; `x? := _` — `DeferredInit` с отложенным выводом. Иные позиции диагностируются.
- **⚠ Два уровня факта «определение»:** вид — свойство узла (производный payload); полнота СУЩНОСТИ —
  производный факт `Symbol`/`CallableOverload`. Обратной ссылки «узел → завершающее объявление» нет:
  AST клонируется/пересоздаётся; потребитель полноты идёт через символ.
- **⚠ Контрактные термины — НЕЙТРАЛЬНЫЙ словарь (`nodes/contract_term.hpp`):** `ContractTermKind`/
  `CONTRACT_TERM_LIST` описывают формы (`old`/`forall`/…) без принадлежности решателю; маппинг в
  SMT-оператор — единственная таблица в `solver`. Имя терма — тот же X-macro источник (round-trip).
- **`dump()` trust-контрактов — единый формат `dumpContractList` (`nodes/ast_helpers.hpp`):** копии
  цикла в базовом узле и объявлении запрещены.

- **⚠ Виртуальная база (`@[virtual@]` перед базой-типом) — `TypeBase::isVirtual`:** атрибут привязан к
  терму базы (грамматика `attr type_name_tmpl`), конвертер читает его в `RecordDecl`/`ClassDecl`
  (`baseIsVirtual`). Факт далее живёт в каноне `BaseClass::isVirtual` (реестр типов) → кодоген
  (`: virtual public Base`). Применимость атрибута на базе проверяет матрица по носителю `BaseClass`.

## Relations

- `ast/slots` (состав слотов), `ast/convert` (создание узлов), `types` (identity/state), `semantic`
  (материализация фактов), `transpiler` (чтение фактов), `target` (C++-факты объявления).
