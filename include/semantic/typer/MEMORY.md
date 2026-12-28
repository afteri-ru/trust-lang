# MEMORY.md

> scope: include/semantic/typer
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

`ExprTyper` — фасад над профильными типизаторами (Var, Call, MethodCall, Container, Binary, Ref); общий
доступ к сервисам драйвера и проверкам присваивания — `TyperBase`; `AccessResolver` — доступ к
полям/элементам. Перегрузка — единый `resolveCall` (`types/call.hpp`); ВЫЗОВ (сбор кандидатов → bind
named/default как стадия → один билдер `OverloadCandidate` → `resolveCall` → единый маппинг `Failure →
диагностика` → единый формирователь фактов `CallResolution`) — ЕДИНЫЙ конвейер `typer/call_resolver.hpp`
(`resolveCallSite`/`reportCallFailure`/`writeCallResolutionFacts`; кандидат — одна запись `CallCandidate`:
сигнатура+`DeclId`+форма/владелец+уровень предпочтения+template-aware, [fact.no-ordinal-coupling]; метаданные параметров
НЕ хранятся в кандидате — читаются по `DeclId` из `CallableRegistry` ([fact.owner]/[call.single-entity-and-axes]); аргументы
сайта — одна запись `CallArgSite` на позицию (`type`/`node`/`charLiteral`, единый сборщик
`collectCallArgSites`, проекция узла-значения — `makeCallArgSite`); `CallSite` builder-only (приватные поля, фабрики `makeCallSite`, чтение
аксессорами; `charSites` выводятся из `CallArgs`/raw, поэтому не теряются в формах); субъект
диагностики — `CallSubject` с явной `CallDiagnosticForm` и ЛЕНИВЫМ форматированием (форма не
выводится из комбинации полей; готовых текстовых каналов нет); низкоуровневый писатель фактов на узле —
`finalizeResolvedCall` (единая запись `CallSelection`/
`CallResolution`/`resolvedDecl`/типа результата для `CallExpr`/`Binary`/`DictLiteralNode`; форма и владелец —
из результата конвейера `CallOutcome`, НЕ параметры вызова); ЕДИНЫЙ финишер всех носителей —
`finalizeCallSite` (`finalizeResolvedCall` + запись bound-аргументов + проверка не-const нативной ссылки;
`CallFinishingSpec`); `CallTyper::finishCallForm` строится над ним и добавляет материализацию
array-литералов и запись типа результата (имя/variant/`closed_dispatch` идут
через `finalizeCallSite`/`finishCallForm`, а не ручными блоками); **операторные формы** (`+`, `[]`, `[]=`,
`()`, `*`, `++`, `.`) финализируются `finishUserOperator` (`operator_resolve.hpp`) = `finalizeCallSite` +
материализация array-литералов объявленных аргументов; владельцы объявленных аргументов операторной
формы — ЕДИНЫЙ маппинг `operatorDeclaredArgumentValues` (`overload_call.hpp`; он же — слоты проверки
не-const нативной ссылки для `Binary`/`RefTakeExpr`); `applyResolvedConstructor` пишет те же `CallResolution`-факты,
что и `finalizeResolvedCall`; агрегатная инициализация без конструктора — единый writer `applyAggregateInitialization`
(`kAggregate` + bound-аргументы); перепривязка `IdentName::resolvedDecl` — только
для именуемых форм callee, НЕ для operator/indirect, где callee — выражение-получатель); писательский API
`CallSelection` — `applyCallSelection` (именуемая форма), `applyAggregateSelection`/`applyIndirectSelection`
(без `callee`), `applyResolvedConstructor`; прямые присваивания полей `selection` на узлах запрещены (уникальный
писатель, [fact.owner]/[call.single-entity-and-axes]). Кандидаты member-формы `x.f(y)` (члены типа ∪ type-scope расширения) собираются ЕДИНЫМ
`memberUnionExtensionCandidates` (обычный method-call и closed-dispatch); финиш свободного расширения —
`CallTyper::finishCall`; финиш именуемых/нативных/операторных/метод/variant/`[]`-форм — единый
`finishCallForm`/`finalizeCallSite`/`finishUserOperator` (финализация + материализация array-литералов + non-const ref-проверка
(обобщена до `(signature, paramOffset, count, valueAt)`; перегрузки CallExpr/DictLiteralNode/Binary/RefTakeExpr) + тип
результата); цели приведения аргументов операторов/`[]`/`*` строит тот же `buildArgumentCasts`, что и call;
маппинг `Failure → диагностика` — один switch (операторная форма по операндам — явная
`CallDiagnosticForm::kOperator`; member-only `[]`/`()` — `kOperatorMember` с типом-владельцем;
`argCount` member-only формы — по ОБЪЯВЛЕННЫМ аргументам, получатель неявный).
Признак template-aware — ЕДИНЫЙ предикат по кандидату
(`callableCandidateIsTemplateAware`), не зависит от формы вызова. Type-scope расширения ищутся только
по области объявления типа-владельца; ключ `<область>::<имя>` кодирует ЕДИНЫЙ владелец
`SymbolTable::resolveTypeScopeMember(ownerDecl, typeScopeNamespace, shortName)` (склейка
квалифицированного имени потребителем запрещена; short-name fallback запрещён). Запись `Callable` конструктора record регистрируется при объявлении типа
(`record_decl_analyzer`, фаза 1) и читается bound-резолвером по `DeclId`; набор конструкторов —
индекс владельца `MethodTable::constructorDecls(TypeId)` ([fact.delegated], без сканирования AST тела). Конструктор по имени типа разрешается по
`TypeId` (`IdentName::resolvedTypeId` → `TypeResolution::declarationNodeOf`), без обязательного `Symbol`:
injected-class-name в теле собственного типа (`c := C(3)` в методе `C`) не имеет symbol-записи, но
обязан резолвиться как конструктор `C`.
Встроенная операция описана единым дескриптором
`BuiltinCallableDescriptor` (каталог `analysis/builtin_catalog.hpp`: вид/имя/`DeclId`/вид сигнатуры/
`ArgumentLowering`/проверочный хук); идентичность материализует name resolution (`IdentName::resolvedBuiltin`,
владелец квалифицированного члена — `IdentName::resolvedStaticOwner`), типер/верификатор текст callee не
разбирают. Конструктор bound-резолвер (`resolveRecordConstructorBound`/`resolveNativeConstructorBound`)
возвращает `ResolvedBoundConstructor{outcome,...}`: диагностика — `reportConstructorFailure` по сохранённому
`outcome` (причина отказа — производное `hasFailureReason()`/типизированный `ArgumentBindingFailure`, текст не хранится), без повторного `resolveCallSite` ([fact.single-derivation]).
Политика записи фактов `CallResolution` выводится из записи `Callable`
(`callResolutionFactPolicy`), не задаётся сайтами; второго входа/резолвера нет). Привязка аргументов,
приведения, многоточие, наборы типов — отдельные зоны
(`typer/call_binding`, `arg_casts`, `ellipsis`, `type_set`).
Конструирование значения-варианта `:Variant` — отдельная зона `typer/variant_access` (симметрично
`decl/variant_decl_analyzer`); единственный путь создания значения ([fact.owner]).

## Facts and invariants

- **⚠ Член типа через `.` ([call.single-resolver]):** `x.f(y)` — кандидаты только из поверхности членов типа: члены
  типа и видимые **type-scope расширения** (свободные функции в области имени типа-получателя или его
  баз: `Type:: { f(recv: Type, ...) }`), без простого имени и без ADL; обычная свободная функция через
  точку не вызывается. Конверсии получателя type-scope расширения — только точное совпадение, привязка
  ссылки, upcast к базовому классу; шаблонный параметр-получатель связывается унификацией
  (generic-расширение). Явная замена существующего определения члена — `@[supersede@]`
  (`CallableOverload::isSupersede`, `OverloadPreference::kSupersede` побеждает заменяемый член); коллизия
  без атрибута/атрибут без цели/атрибут вне type-scope — ошибки; успешная замена — Warning
  `MemberSuperseded` (при объявлении/импорте). `typeScopeNamespaceOf` — единый предикат сопоставления
  области имени типу (в т.ч. шаблон-владельца); `ExtensionCandidateSet` — один контейнер записей;
  `extensionCallCandidates` — один владелец адаптации и уровня `kSupersede`;
  `extensionSignatureMatchesMember` — предикат совпадения с членом. Единый владелец поиска и сборки
  type-scope-кандидатов — `extension_lookup`. Резолв идёт на узлах вызова и получателе; единственный факт формы вызова — ортогональные оси `CallExpr::selection.axes` (`syntax`/`calleeKind`; у free-extension — syntax=kDot + calleeKind=kFunction + `methodOwner` пуст); у free-extension `selection.callee` — `DeclId` выбранного объявления (C++-имя/default-scope кодоген проецирует по `DeclId`). `boundArguments` — объявленные параметры с позиции 0: у free-extension получатель — параметр 0 сигнатуры (входит), у method-форм получатель — неявный объект (`ImplicitObject`, отдельный компонент ранжирования, НЕ в `arguments`/`boundArguments`); явная instance-форма `X::m(x, args)` хранит получателя отдельно (`explicitInstanceReceiver`, синтаксический аргумент 0), а `boundArguments`/`argumentCasts` — только объявленные параметры с 0; явная instance-форма разрешается тем же ядром instance-метода, что и точечная. Многоточие НЕ выводит форму из объединённого набора: `member ∪ type-scope extension` строится и при многоточии, допустим ровно ОДИН кандидат объединённого набора (иначе `classifyCallEllipsis` → форменная диагностика); `_dot_`-fallback — только если не найдено ни члена, ни type-scope расширения. Диагностика на сайте
  вызова при выборе члена/расширения не выдаётся: замена члена явная (`@[supersede@]`) и диагностируется
  при объявлении (`MemberSuperseded`). C++-проекция: `callee(receiver, args...)`; extension-namespace-сегмент, совпадающий с именем типа, кодируется единым scope-aware целевым кодеком (`Class$`; `target/cpp_name_codec.hpp`, [target.facts-owner]/[call.single-resolver]). Класс/тип с именем namespace-области в той же области — семантическая ошибка.
- **⚠ Scope-aware границы generic ([call.scope-aware-bounds]):** удовлетворение границы проверяется в лексической области ОБЪЯВЛЕНИЯ ограниченной сущности (definition-site): провайдер `BoundExtensionScope` (`bound_extensions`) даёт кандидатов type-scope расширений через `SymbolTable::resolveInDeclarationScope` (persistent `ScopeStack` + `LookupCursor`, без ADL); `types` владеет отношениями/требованиями (`BoundFreeExtensionProvider` в `template_bound.hpp`, `freeExtensionRequirementMatch`: у свободной функции получатель — параметр 0). Провайдер прокидывается через `OverloadCandidate`/`TemplateDeduction::freeExtensions` в `resolveCall`; параметр провайдера обязателен (без `nullptr`-дефолта) на всех путях `resolveCall` — конструкторы, native overload-ы, variant access, `[]`/`()` строят его из области объявления. Требование-метод структурной границы, обеспеченное type-scope расширением, НЕ переносится в C++ `requires` (источник истины — семантическая проверка; поля проектируются).
- **⚠ Рантайм-выбор ([call.runtime-dispatch]):** только при статической неопределённости типа получателя и только для закрытых множеств, перечислимых из носителя: `:Variant` (индекс альтернативы) и набор-значение (`:Variant`/std::variant — индекс ветки); план (`CallExpr::runtimeDispatch`, `RuntimeDispatchPlan` в `ast`) строит `closed_dispatch` (`planClosedDispatch`) через ТОТ ЖЕ `resolveCall` по каждой альтернативе (единый набор: члены типа ∪ type-scope расширения; `@[supersede@]` побеждает заменяемый член). Неполнота покрытия — `SemanticRuntimeDispatchIncomplete` (неявного default/fallback нет). Открытые множества (`:Any`, неограниченный/стёртый типовой параметр) — `SemanticRuntimeDispatchOpen` (к `match`/касту); замкнутая иерархия классов — `SemanticRuntimeDispatchUnsupported` (статическое разрешение [call.single-resolver]/@[virtual@]-vtable/`match`). Диспетчер не хранится как сущность; при статической определённости — прямой вызов.
- **⚠ Факт выбора метода для кодогена ([call.single-resolver]/[call.single-entity-and-axes]):** выбранная запись `MethodRef::entries` (по исходному индексу) материализуется в `CallSelection` (`callee` — `DeclId`, `methodOwner` — `MethodRef::owner`, нужен делегату унаследованного метода на базе); `projectMethodTarget(objType, methodDeclId, methodOwner)` берёт имя-ключ из объявления (`DeclNodeIndex`) либо `DeclCppFacts` (синтетика/builtin) и не ищет метод в `MethodTable`. Синтетические методы (`count`/`fromName`/`fromValue`, builtin-перенос) получают синтетический `DeclId` (`location::syntheticDeclId`) и целевое имя (`DeclCppFacts`); tensor-методы с формо-зависимой сигнатурой регистрируются как синтетические `CallableOverload`-методы (`signatureDependent`, эффективная сигнатура вычисляется при вызове) — не `BuiltinOp`; формат-вызов — обычный вызов выбранной функции (`std::format` — синтетическое объявление с `signatureDependent` и целевыми C++-фактами, `formatPrintf`/`formatDynamic` — `BuiltinOp::kRuntimeSymbol`); интринсики/рантайм-символы — `BuiltinOp`; call-operator типа значения и альтернатива `:Variant` — синтетические `CallableOverload`-объявления (`ensureOverload`) с детерминированными `DeclId` (`types/registry/builtin_callables.hpp`, `builtinCallOperatorDeclId`/`builtinVariantAlternativeDeclId`). Семантика пишет `DeclId` в `CallSelection.callee`; оси формы — `CallAxes` (категория builtin-операции читается из записи `Callable`, а не из осей, [call.single-entity-and-axes]); целевое C++-имя tensor-методов сидится владельцем target (`Pipeline`). Перегруженный статический член и неявный вызов метода типа-тела выбирают `callee` по идентичности выбранного кандидата (`OverloadResolution::chosenIdentity`, [fact.no-ordinal-coupling]) либо по сигнатуре (не представитель символа); альтернатива `RuntimeDispatchPlan` несёт `CallSelection` (`callee`/`effectiveSignature`/`axes`/`methodOwner`) той же идентичности (проверяется `verifyTypedAst`). Формы с набором кандидатов (free/extension/метод/оператор/конструктор/нативный/статический) идут ЕДИНЫМ конвейером `resolveCallSite` (`typer/call_resolver.hpp`); вырожденный единственный кандидат без ранжирования собирается `makeSoleOutcome` (с `EXPECT`-инвариантами) там, где выбор уже сделан формой (значение функционального типа, единственная нативная сигнатура, многоточие); `typeFunctionValueCall` проверяет значение функционального типа своим путём (не через `resolveCallSite`). Авторитетная эффективная сигнатура — `OverloadResolution::effectiveSig` (без перезаписи `chosen`). `CallOutcome` несёт `axes`/`methodOwner` (выбранные кандидатом), `boundBinding` (optional — только в bind-режиме), `templateArguments` и `candidateCount`; идентичность выбранной сущности — производное `decl()` от единственного владельца `OverloadResolution::chosenIdentity` ([fact.owner]), `targetDirected` — поле `OverloadResolution`; формирование фактов `CallResolution` для разрешённого кандидата — `writeCallResolutionFacts` (агрегатная инициализация и формат-синтез аргументов пишут writer-хелперами `applyAggregateInitialization`/`bindFormatArguments`); форменные типизированные сообщения — данные (`CallSubject`/`OperatorFailureInfo`) одного маппинга `reportCallFailure` (`call_resolver.cpp`); отложенная диагностика конструктора хранит `CallSiteData` (владеющий снимок сайта, `callSiteOfData`), а не копии полей сайта.
- **⚠ Отклонение получателя type-scope расширения ([call.single-resolver]):** при отсутствии применимого кандидата, но наличии видимого type-scope кандидата, отклонённого конверсией получателя, — диагностика `SemanticExtensionReceiver` с причиной (`collectExtensionCandidates` пишет `ExtensionReceiverRejection`).
- **⚠ [call.runtime-dispatch]: ограниченный типовой параметр** (`<T:Bound>`, `boundViewOf(reg, canon) != canon`) не является открытым множеством: `planClosedDispatch` возвращает `kNotApplicable`, отсутствие метода — `SemanticTypeHasNo`; открыты `:Any` и неограниченный/стёртый параметр.
- **⚠ [call.scope-aware-bounds] области definition-site — фабрики:** `BoundExtensionScope::{forSymbol,forMethod,forCandidates,forMemberAndExtensions,none}` и `appendBoundDeclarations` — единый сборщик объявлений области (в т.ч. объединённого набора `member ∪ extension` — `forMemberAndExtensions`, [call.single-resolver]/[call.scope-aware-bounds]); вручную векторы объявлений не собираются. Для инстанциации record/native-шаблонов из `TypeResolution` (нет `AnalysisContext`) — конструктор `BoundExtensionScope(TypeReadModel, SymbolTable, declarationNode)` по якорю `TypeDescriptor::typeDeclaration`.
- **⚠ Форменная arity-диагностика единственной сигнатуры — осознанное исключение из единого маппинга:** `typeCallOperator` (`()` с единственной сигнатурой → `SemanticOperatorOfType`) и `typeNativeCall` (единственная нативная сигнатура, путь без `resolveCallSite` → `SemanticNoMatchingOverloadForWith`) выдают форму-специфичную диагностику арности до общего `reportCallFailure`; ранжирование/типы при этом идут общим выбором, арность — единым `signatureAcceptsArgCount` (`types/call/function_type_match.hpp`). Тексты закреплены lit (`native_single_arity_diag.src`, `typed_form_diagnostics.src`).
- **⚠ Позиционная агрегатная конструкция record без объявленного конструктора валидируется семантикой (fail-closed):** `resolveConstructorCall` до `applyAggregateSelection` отвергает лишние аргументы и несовместимые с типом поля аргументы (недобор допустим — C++ value-инициализирует опущенные поля; `T()` — value-init; типы с базами не переопределяются). Именованный путь — `bindAggregateFields` (типизированная причина `AggregateFieldBindingError`, единый форматтер). Целевой C++ конструкцию не валидирует ([codegen.not-validator]).
- **⚠ Выбор в `resolveInstanceMethodFacts` — однократный:** после успешного `resolveCallSite` арность уже гарантирована выбором; отдельной arity-проверки после финиша нет (только форменные pre-check `()`/native single, см. выше).
- **⚠ [call.single-resolver]/[call.single-entity-and-axes] факт владельца метода для кодогена:** `MethodCallTyper` материализует `CallSelection::methodOwner` (`MethodRef::owner`) рядом с `CallSelection::callee`; `RuntimeDispatchAlternative::selection` (тот же `CallSelection`) несёт `methodOwner` для метода-альтернативы; `projectMethodTarget(objType, methodDeclId, methodOwner)` ищет делегат у владельца объявления (наследованный метод на базе).
- **⚠ Перегружаемый `.` (`_dot_`) — fallback + разрешение только семантикой:** `_dot_(name: std::string): T` (member-only, ровно 1 параметр `std::string`) вызывается ТОЛЬКО если обычное поле/метод не найдены (`AccessResolver::tryDotMemberAccess`, `MethodCallTyper::typeMethodCall`); реальный член приоритетен. Имя члена — compile-time литерал, результат статически известен; для `obj.m(args)` результат `_dot_` обязан быть `:Function<...>` и вызов разрешается семантикой (`CallTyper::typeFunctionValueCall`). ЕДИНЫЙ резолвер — `resolveDotOperator` (`operator_resolve`, возвращает состояние `kNotDeclared/kFailed/kResolved` и сам выдаёт диагностики); все ошибки — до кодогена; выбранный факт пишется `finishUserOperator` на `MemberAccess` (единый финишер операторных форм) и кодоген печатает готовый `(obj)._dot_("name")[ (args) ]` (в C++ нет `operator.`).
- **⚠ Ключ FunctionAttrsPass — канонический `DeclId` (без адресного fallback):** `keyOf` = `canonicalDeclOf(f.declId())`, отсутствие id — ICE; `SemanticModel::symbolOf` ищет символ по `DeclId`, а не по адресу узла.
- **⚠ Неявный вызов метода своего типа из тела (`m(args)` внутри класса/record) — [call.single-resolver], C++-модель
  «член скрывает внешнее имя»:** неквалифицированный `m(args)` в теле типа, если у типа-тела есть
  instance-метод `m`, разрешается ОБЩИМ method-путём (`MethodCallTyper::typeImplicitMemberCall` →
  `resolveInstanceMethodFacts`/`resolveCall`, получатель — `this` без узла), а не свободной функцией;
  `selection.methodOwner` = тип-тело, кодоген печатает `m(args)` без получателя. Вне тела типа
  `f(x,y)` — всегда свободная функция.
- **⚠ Fix-it текст — из исходного диапазона, не `requiredText` узла:** вычисляемые выражения не несут
  интернированного текста; `requiredText` в построении fix-it даёт ICE. Единый помощник —
  `TyperBase::fixitTextOf` (`ctx.source().textOf(range)`), пустой/невалидный диапазон → fix-it не
  строится (диагностика остаётся).
- **⚠ Числовая потеря точности — единый владелец `isLossyNumericConversion`** (`types/type/numeric_conversion.hpp`):
  `Float* → Int*`/`UInt*`, сужение float; применяется в присваивании/инициализации/возврате, элементах
  литералов и аргументах вызова.
- **⚠ Контекстная `Optional`-совместимость — единый `optionalInnerCompatible`** (`optional_compatible.hpp`):
  используется инициализацией/присваиванием и элементами литералов (`Vector<Optional<T>> := [1,]`).
- **⚠ `_` (none-литерал) — контекстно-типизированный:** допустим для целей `Optional`/`shared`/`weak`/
  `unique` (пустое значение) и `Void` (пустой возврат); для прочих — `SemanticNoneUnsupported`
  (аргумент — `checkArgumentFamilyMismatchForValue`, возврат — `checkFunctionReturnValue`, элемент —
  `arrayElementValueCompatible`).
- **⚠ Целевой тип как источник вывода (return-type deduction):** `AnalysisState::setExpectedType`/
  `takeExpectedType` — единственный владелец «ожидаемый тип конкретного узла выражения» (ставится
  `VarDeclAnalyzer` при явной аннотации, `handleReturnStmt` по объявленному возврату, `doAssign` для
  явно-типизированной цели, `ContainerTyper` для `:T(expr)`, `doCall` для аргумента с конкретным
  типом параметра; не течёт через произвольные выражения). Потребляется ОДИН раз на узел в точке входа
  типизатора; `ExprTyper::typeExpr` (выражения) и `ExprTyper::typeMethodCall` (member-call из
  `AccessResolver`, МИМО `typeExpr`) — разные входы, не двойное чтение: `takeExpectedType` снимает
  запись, поэтому маршрутизация member-call через `typeExpr` потеряла бы цель. `OverloadCandidate::expectedReturn` →
  фаза цели в `unifyTemplateSignature` (`returnType ~ target` структурно); голый цель-связанный
  параметр-аргумент проверяется конверсией (`overloadConversionRank`), внутри конструкторов типов —
  строгим равенством (инвариантность). Привязка из цели (`OverloadResolution::targetDirected`)
  требует явных типовых аргументов в кодогене (`CallResolution::isExplicitTemplateArgsRequired()`) для
  native-import и generic-методов.
- **⚠ `resolvedTypeId` аннотации материализуется ОДИН раз (D4/[fact.single-derivation]):** `TypeResolution::recordTypeName`
  EXPECT-ит неизменность (повтор с иной identity — ICE), кэш входа — `resolveTypeRef`.

- **⚠ Операции ссылочных видов — запрос к таблице `types/type/ref_operation.hpp` ([reference.operation-contract]):** `ref_typer` берёт `kDeref`/`kAddressOfLvalue`/`kBindMutableRef` (lowering/диагностика; изменяемая привязка и `kBindMutableRefToConst`), `checkAssignmentNarrowing` — `refConversionRule` (`types/type/ref_conversion.hpp`), `AccessResolver` — `kMemberAccess`, `binary_typer` — `kWriteThrough`, `overloadConversionRank` — `refConversionRule` как viability аргументной позиции. Диагностический ключ → `ErrorId` — единственный маппинг `typer/ref_op_diag.hpp`. Собственные ветвления по `RefType` в этих проверках запрещены ([fact.owner]/[fact.single-derivation]). `binary_typer` для `*r = ...` берёт диагностический ключ ячейки `kWriteThrough` (`kWriteNotAllowed`), константность цели проверяет отдельно. Lowering `& expr` материализован в `RefMakeExpr::m_lowering` (`kReference`/`kWeak`/`kFunctionPointer`), кодоген ветвится только по нему (не по `RefType`).
- **⚠ `resolveTypeRef` fail-closed:** `nullopt` = «не разрешено, диагностики ещё нет» — потребитель ОБЯЗАН выдать диагностику (`SemanticTypeNot` + note о нетранзитивности импортов), а не подставлять `INVALID_TYPE_ID` (`TypeResolution::resolveAnnotationWithDiagnostic` — ЕДИНСТВЕННАЯ точка `type not found` у аннотаций; её используют container_typer/decl-анализаторы/type_declaration). Значение `INVALID_TYPE_ID` ВНУТРИ `optional` означает «причина уже диагностирована» — не дублировать. Кодоген не должен получать неразрешённую аннотацию (иначе ICE, [ice.only-unreachable]/[codegen.not-validator]); `buildFuncType` сам по себе НЕ диагностирует возврат — диагностирует вызывающий анализатор объявления.
- **⚠ Конструктор record-класса разрешается ЕДИНЫМ резолвером:** `CallExpr` (`T(args)`) и типизированная конструкция `DictLiteralNode` (`:T(args)`) с объявленным конструктором проходят `resolveRecordConstructorBound` (`semantic/typer/call_resolver.hpp`; native-конструктор — `resolveNativeConstructorBound`): выбирается сигнатура и `DeclId` выбранного конструктора (`ResolvedBoundConstructor::outcome`; аксессоры `decl()`/`signature()`/`boundArguments()`), `DictLiteralNode::selection` (`callee`/`effectiveSignature`)/`argumentCasts`/`boundArguments` (или `CallExpr::selection` → `materializeArgCasts`) задают приведения аргументов, включая ковариантный `shared<D>→shared<B>`. Кодоген эмитит `T(args)`/`ref_from_emplace` (не `checked_cast<T>(x)`); без объявленного конструктора именованные аргументы — агрегатная инициализация полей (`bindAggregateFields`: designated initializers C++20+, без смешивания позиционных/именованных).
- **⚠ `:T(args)` с конструктором = in-place `shared`:** `emitValueForTarget` для цели оси shared и конструкции-конструктора эмитит `ref_from_emplace<Owner>`/`ref_from_emplace_as<Owner, Actual>` (без временного объекта/копии при пользовательском деструкторе); для готового значения — `ref_from_value<Owner>`.
- **⚠ Литерал вне диапазона цели — ошибка компиляции:** `intFitsTarget` (`typer/literal_annotation.hpp`) учитывает машинные целые/беззнаковые И семейства `Char` (Char знаковый 8-бит, Char8/16/32 беззнаковые; WChar/TChar платформозависимы — не судятся); `:Char(0xC3)` → `SemanticIntegerLiteralRange`.
- **⚠ `ref<T>` в аргументе/касте читается как ЗНАЧЕНИЕ:** `checkArgumentFamilyMismatch` и явный каст `analyzeDictLiteral` разворачивают `kRef` к pointee (единое правило с `overloadConversionRank`/`nativeRefOperandValue`), иначе `ref<std::string>` ложно давал family mismatch; `dependent` не разворачивается.
- **⚠ `shared_from_this`/`weak_from_this` — интринсики класса с `@[enable_shared_from_this@]`:** вызов допустим только в методе такого класса, результат — `shared<Self>`/`weak<Self>` (`applyRefType`), а в `@[const@]`-методе — `shared<const Self>`/`weak<const Self>` (`pointeeConst`, зеркало C++ const-перегрузок `std::enable_shared_from_this`); кодоген эмитит `this->shared_from_this()/weak_from_this()`, класс наследует `std::enable_shared_from_this<C>`.
- **⚠ Handle-API ссылок (`shared`/`weak`):** `has_value^()`/`reset()` объявлены в `stdlib/core/mem.src` на builtin-маркерах `SharedHandle`/`WeakHandle` (единый предикат наличия/жизни; `expired` на уровне языка не предоставляется); владелец методов — `memberOwnerBuiltinOf` по `typeRefOf` (политика/impl не входят: контракт единый, REFType.md §10 L2). `AccessResolver` пропускает member-call только если метод найден у владельца; члены pointee на ссылке запрещены (нужно `*`). Кодоген `has_value` — свободный `trust::has_value(x)` (std/guarded overload); `= _` на `weak`/`shared`/`unique` эмитит `.reset()`, на `Optional` — `std::nullopt`.
- **⚠ Объявленная конверсия по целевому типу `T(): T` у record/native-источника:** `:T(x)` и `!x`→`Bool()` — вызов члена-конверсии; выбор — `CallSelection` (`axes.calleeKind=kConversion`, `callee`=`DeclId` члена, `effectiveSignature`, `methodOwner`), без отдельного bool-поля и без повторного извлечения имени; кодоген: нативный источник → `static_cast<CppTarget>(x)`, record → `(x).<member>()` (`projectMethodTarget` по `DeclId`).

- **⚠ Константность получателя метода — единый предикат `isConstReceiver` (`semantic/core/type_predicates.hpp`):** у ссылочного типа константность цели закодирована pointee-const identity (`isConstView`; `ref<T^>`, `ptr<const T>`, `shared<const T>`), а top-level `^` умного вида — константность ПРИВЯЗКИ (через const `shared_ptr` pointee мутировать можно); у значения const-объект — `QualType::isConst()`. Проверка метода на const-получателе использует ЕГО, а не `.isConst()`.
- **⚠ Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`) — используется как ЗНАЧЕНИЕ (`kRef`):** доступ `r.field`/`r.m()`/`r[i]`, арифметика/сравнение (`r + 1`, `r == 0`) и передача `f(r)` — БЕЗ `*`; разыменование `*r`/`*^r` для `kRef` — **ошибка** (кроме цепочки ref-видов: `ref<shared/weak/unique/ptr<T>>` — `*` снимает ОДИН уровень и разыменовывает ВНУТРЕННИЙ вид по его lowering; fix-it не предлагается). `kRef`-операнд разворачивается к pointee в `BinaryTyper` (`unwrapNativeRefOperand`) и в позиции аргумента (`callArgTypes`/call_typer, `nativeRefOperandValue`). `dependent` — отдельная сущность (lifetime), к правилу НЕ относится. `with`-биндинг ссылочного вида без `*` — предупреждение `WithWithoutCapture` («копия без захвата», любой ссылочный вид; для `kRef` fix-it `*` НЕ предлагается).

- **⚠ Недоказуемый `~>` делится ПО ЗАМКНУТОСТИ иерархии:** `typeCastBinaryResult` — если отношение не доказано и НЕ `:Any`, то для ЗАМКНУТОЙ trust-иерархии (оба типа — trust record) это ошибка `SemanticCannotDynamically`, а если иерархия НЕПОЛНА (любая сторона — нативный `::-`-импорт (`isNativeClassType`/`isNativeTemplateType`) либо типовой параметр (`isTemplateParamType`, CRTP)) — предупреждение `DiagId::UnprovenDowncast` + runtime-`dynamic_cast` (`castDowncast`). Второго места решения «native/param» нет; проверка полиморфности источника сохраняется для обоих путей.

- **⚠ Каст `~>`: сохранение вида ссылки — по контракту:** результат сохраняет вид источника только для ковариантных неохраняемых видов (`kCapCovariant` && `refAccessPolicyOf == INVALID`: `ptr`/`shared`/`weak`); нативные `ref`/`rref` дают значение `T`; `unique`, guarded `shared`/`weak`, `mptr` как источник — fail-closed `SemanticCastSourceUnsupported`. Кодоген следует за видом `resultType` (для `?`-форм — `Optional<outcome>`), а не пересчитывает его по виду источника.

- **⚠ Явные типовые аргументы вызова — форма `:f<:T>(args)` через СИГИЛ `:`:** парсится грамматикой
  `tmpl_ctor` как префиксный `DictLiteralNode` (`m_type = IdentType(f<...>)`). Если имя резолвится в
  ФУНКЦИЮ (не тип), `ContainerTyper::analyzeDictLiteral` подставляет типовые аргументы в сигнатуру
  (вместо вывода), пишет `CallSelection` (`axes.syntax=kExplicitTemplate`, `callee` — выбранная перегрузка,
  `effectiveSignature`), кодоген эмитит `f<targs>(args)` по `DeclId`. Отдельной грамматики/маркера нет
  (иначе конфликт `<` со сравнением).

- **⚠ Value-параметр шаблона (`<N:Int32>`) — значение, НЕ типовой параметр:** различение «value-параметр
  vs граница `T:Bound`» — ЕДИНЫЙ предикат `semantic::valueTemplateParamType` (`typer/template_param.*`):
  аннотация-ФУНДАМЕНТАЛЬНЫЙ встроенный скаляр (не алиас!) с группой kIntegers/kUnsigned/kNumbers/kLogical/
  kChars ⇒ значение; набор/класс/структура ⇒ типовой параметр с границей. **⚠ Алиас — это ГРАНИЦА, а не
  значение:** `:Integer`/`:Byte`/`:Double`/… (`registerBuiltinAlias`) desugar'ятся в скаляр, поэтому признак
  «value» требует `desugaredTypeId(id) == id` (не алиас); иначе существующий идиом числовой границы
  `<T:Integer>` → `std::integral<T>` ломается. Факт несёт `TemplateParam::isValueTemplateParam`
  (ставит `desugarTypeSetSignature`). Следствия: параметр НЕ интернируется как TemplateParam
  (`pushFuncTemplateParamScope`/`appendResolvedTemplateArgs` его пропускают), НЕ проверяется на
  «использован в сигнатуре», в скоупе ТЕЛА регистрируется как ЗНАЧЕНИЕ своего типа
  (`FuncDeclAnalyzer::declareFuncParams`), а кодоген эмитит `template <int32_t N>`
  (`cppTemplateParams` через резолвер типа значения) и вызов `f<5>()`.

- **⚠ Авто-`@[inbounds@]` для `@[comptime@]`-коллекции:** `AccessResolver` при индексном доступе к
  `@[comptime@]`-переменной (`IdentName::resolvedDecl` → `VarDecl` с `attr::Comptime`) с КОНСТАНТНЫМ
  индексом, доказуемо лежащим в `[0, N)` (`arrayDimensions`), добавляет `attr::Inbounds`
  (`manual=false`) — кодоген эмитит прямой `[]` без проверки границ. Рантайм-индекс и явный
  `@[inbounds@]` не затрагиваются (проверка сохраняется, [safety.observability]): снятие оправдано только статичностью и
  доказанной в-границах индекса.

- **⚠ «Написание литерала → базовый тип» — один публичный предикат:** `semantic/literal_type_name.hpp`
  (`literalTypeNameOfText`); AST-типизация `literalType` решает по kind, потребители без узла (LSP)
  читают тот же предикат. Второй классификации текста нет; согласованность путей — тест. Предикат покрывает
  raw-формы lexer'а (`R"`, `R'`, `u8R`/`U8R` → std::u8string, `uR`/`UR`, `LR`) и обычные префиксы.
- **⚠ Семейство `Char`/`std::basic_string<Element>` — часть идентичности в проверке присваивания:**
  `checkAssignmentNarrowing` (`typer_base`) отвергает присваивание между разными семействами одной
  группы (`Char`≠`Char16`, `std::string`≠`std::u16string`, …) — неявных конверсий нет; явная — методы семейства
  (`toNarrow`/`toWide`/`toUtf8`/`toUtf16`/`toUtf32`, `c_str`). Арифметика над `kChars` в `binary_typer` — явная ошибка, а у строк есть
  встроенные операторы `+`/`*` (`+=`/`*=`) — `BinaryTyper::typeStringBinary` (конкатенация одного семейства;
  повторение строка×целое), прочие арифметические операторы над `kStrings` — ошибка
  (иначе `resultTypeBinary → INVALID` молча давал `Any`). Кросс-семейный АРГУМЕНТ вызова проверяет
  единый `checkArgumentFamilyMismatchForValue` (`typer/arg_casts`) при разрешённой сигнатуре (методы/нативные
  перегрузки, `CallExpr`, `DictLiteralNode`-конструкторы через `fillDict`, default-выражения) и
  `typeNativeCall` для единственной нативной сигнатуры (там нет `selection.effectiveSignature`). Односимвольный
  строковый литерал в char-параметре (позиционно, по имени или в default) получает `convertedCharType`.
  Предикат группы — `types/group.hpp::isCharStringFamilyGroup` (единственный для присваивания/аргумента).
  Прямой каст `:std::basic_string<Element>(s)` между семействами отвергается в `analyzeDictLiteral` (конверсия — методы;
  источник `:Any` разрешён — извлечение по тегу). **⚠ `[]=` (append) — ОБЪЯВЛЯЕМЫЙ оператор `_appenditem_`:**
  `typeAppendStmt` разрешает его ЕДИНЫМ `resolveUserOperator` (символ `[]=`/`spell::kAppend`, как `[]`→`_getitem_`);
  для строк объявленный `_appenditem_(s: std::basic_string<:Char, :Traits, :Alloc>)` требует ТОГО ЖЕ семейства (кросс-семейный RHS — ошибка).
- **⚠ `resolveUserOperator` — ЕДИНЫЙ резолвер ВСЕХ операторных форм** (`types/call`-резолвер +
  `semantic/typer/operator_resolve`): вход — символ+арность, операнды как записи `CallArgSite`
  (получатель первым `operands[0]`, `type`+`node`), `declaredRaw` (сырые узлы объявленных аргументов
  без получателя — источник binding named/default member-форм `[]`/`()`/`[]=`/`.`; `nullptr` — binding
  не применяется), `postfix`, типизированная форма диагностики (`form`/`owner`/`ownerStyle`; `[]`/`()` —
  `kOperatorMember`), `MapperRange`. Возврат — `CallOutcome` конвейера `resolveCallSite`; финиш —
  `finishUserOperator` (не `CallSelection`). Member-only формы (`[]`/`()`, `allowFree=false`) разрешаются ПОЗИЦИОННО
  (объект НЕ ранжируется; у abstract-builtin `member->owner` ≠ конкретный получатель — `std::string` и
  т.п.), member+free (бинарные/унарные/deref) — модель `arguments[0]=получатель` (C++
  [over.match.oper]). Guard: `любой операнд user-op-типа ИЛИ получатель имеет объявленный оператор`
  (builtin-контейнеры Array/строка/Tensor не user-op-типы, но идут тем же путём). Форменные неуспехи —
  единый `reportCallFailure` (`typer/call_resolver`, общий для всех форм).
  Точки входа: `resolveUserOperator` напрямую (`binary_typer` — бинарные/унарные/`[]=`/`++`/`--`,
  `ref_typer` — `*`, `access_resolver` — `[]` и `_dot_`, `call_typer::typeCallOperator` — `()`);
  второго дублирующего конвейера для named/default `[]` нет. **Многоточие в `[]`/`[]=`** не
  разворачивается — `rejectOperatorEllipsis` (форменная диагностика `SemanticEllipsis`, элементы
  вычищаются); у `()` многоточие разворачивается как раньше (`acceptCallEllipsis` `kOperatorMember` +
  `expandCallEllipsis` после выбора).
- **⚠ `s[i]`/`a[i]` — ЕДИНЫЙ оператор `_getitem_`, НЕ dict-путь:** `строка`/`Array`/`Tensor` объявляют
  `_getitem_(i: Int64|UInt64): Elem := %seq_at|%at ...;` (проверяемый доступ: отрицательный индекс —
  от конца, границы проверяются; `trust::seq_at`); `AccessResolver::resolveObjectAccess`
  маршрутизирует `a[i]` через `resolveUserOperator` (арность `kIndex`, по реестру `_getitem_`),
  кодоген печатает форму из привязки (`trust::seq_at((obj), i)` / `(obj).at(i)`, [target.facts-owner]); цели приведения
  индексов — единые `CallResolution::argumentCasts` (`materializeArgCasts`, как у call/deref).
  Тихих фоллбэков НЕТ: без загруженной реализации — явная ошибка «operator '[]' … is not available».
  `resolveArrayAccess` обслуживает ТОЛЬКО статический индекс `a.0`. Мульти-индекс тензора `t[i,j]` —
  ТОТ ЖЕ оператор (форма `(t).at(i, j, …)`); ранг и постоянные границы элемента проверяет тензорная
  зона `checkTensorElementIndices`. Срез тензора `t[a..b]` — полуоткрытый `[a,b)`, ОБСЛУЖИВАЕТСЯ ТЕМ ЖЕ
  единым `[]`-входом (`resolveSubscriptOperatorAccess`; число элементов — общий `rangeLiteralElementCount`).
  Расширенный индекс `t[..., i]`/`t[_, i]` (`...` — остальные оси, `_` — новая ось) разбирает ЕДИНЫЙ помощник
  `expandTensorIndex` (AST, общий с кодогеном); результат — под-тензор по оставшимся осям. Статическая проверка
  постоянного индекса — `reportStaticIndexOutOfRange` (границы по умолчанию).
- **⚠ Форма источника тензора/литерала — ЕДИНОЕ правило `semantic/typer/tensor_source_check.hpp`**
  (`inferTensorShapeFromNesting`, `stringLiteralElementCount`, `rangeLiteralElementCount`, `tensorSourceShapeError`): общий для ОБЕИХ
  поверхностей конверсии источник→тензор — присваивания (`TyperBase::checkAssignmentNarrowing`) и конструкции
  `:Tensor[dims](src)`. Несовпадение длины строки-литерала / формы dict-литерала со статической формой цели —
  ошибка компиляции; непрямоугольный вложенный dict-литерал — тоже ошибка. Второго места проверки размерности нет ([fact.single-derivation]).
- **⚠ Тензорные бинарные операции (`BinaryTyper::typeTensorBinary`):** арифметика `+ - * /` (⊗tensor, ⊗скаляр)
  сохраняет dtype, форма результата — `broadcastTensorShapes` (типы); сравнения `== != < <= > >=` (в т.ч. `===`/`!==`) и
  логические `&&`/`||` дают поэлементный `Tensor<Bool, broadcastShape>` (логика — только два Bool-тензора;
  `LogicalOp` с тензорным операндом маршрутизируется в тензорную зону ДО `typeLogicalBinary`). Несовместимые формы
  и разный dtype сравнения — явная диагностика.
- **⚠ Методы тензора с зависящей от формы сигнатурой — обычные методы `:Tensor`/`:SparseTensor` со
  `signatureDependent` ([call.single-resolver]/[call.single-entity-and-axes]):** `sum/matmul/reshape`, `abs/exp/log/sqrt/neg`, редукции `max/min/mean`,
  `transpose/flatten/squeeze/unsqueeze(axis)`, `toSparse/toDense` зарегистрированы в `MethodTable`
  абстрактных builtin-тензоров (ключ `name^`); выбор — общий method-путь (`resolveCall`). Конкретную
  сигнатуру (ad-hoc прототип `Auto(...)->Auto` заменяется до ранжирования) вычисляет ЕДИНЫЙ вычислитель
  `semantic/typer/tensor_method_signature::resolveTensorMethodSignature` по `tensorMethodIdOfDecl(entry.decl)`
  в `resolveInstanceMethodFacts`. Форма результата выводится статически (неизвестная — пустая);
  `exp/log/sqrt/mean` — только float-тензоры. Кодоген эмитит `(obj).<name>(args)` (делегата нет).
 **⚠ Срез `a[i..j]` (Array/строка) — отдельная форма (view `std::span<Elem>`), НЕ через
  оператор `[]`:** `AccessResolver::resolveContainerSlice` (маршрут по предикату `isRangeIndexAccess` до
  операторного пути) строит инстанциацию native-шаблона `std::span<Elem>` (`findType(type::Span)`);
  результат — не владеющий буфером view; кодоген — `trust::seq_slice((obj), start, stop)`.
  Требование стандарта view-типа (`@[include("<span>", "c++20")]`) проверяется здесь же:
  под c++17 срез — диагностика `SemanticCppStandardTooLow` до кодогена (fail-closed).
  **⚠ Границы диапазона анализируются по ИСХОДНЫМ слотам `RangeExpr::m_body` ОБОИХ индексных узлов**
  (`analyzeSliceBoundaries`): `Binary::m_right` и `Binary::m_indices` — РАЗНЫЕ узлы-дубли первого
  индекса, обход (HIR) посещает ОБА; анализ только одного оставлял второй неразрешённым → ICE в
  HIR-верификаторе. `analyzeNode` может ЗАМЕНИТЬ узел — анализ копии-псевдонима потерял бы замену.
  Литерал коллекции (`resolveUnionType`, ненулевой узел-литерал) диагностирует смешение семейств той же
  группы; контекст enum/destructuring передаёт `nullptr` (правило не применяется), гетерогенность ГРУПП
  остаётся замкнутым variant (T2).
- **⚠ `materializeArgCasts`:** после ядра и ДО lowering заполняет `CallResolution::argumentCasts` на узлах вызова (`CallExpr`/`Binary`/`DictLiteralNode`/`RefTakeExpr`) по выбранной
  сигнатуре — кодоген только печатает. Для `Binary` — только `emitOperatorDispatch`. Второго вывода нет.
  Целью параметра `:Any` записывается САМ тип `Any` (не INVALID): кодоген конструирует носитель с точным
  trust-тегом значения — C++-приведение тег не выражает; INVALID — только Auto/неразрешённый вызов.
- **Обход type-графа — ЕДИНЫЙ исчерпывающий** (`types/types.hpp`): перечень type-полей не дублируется по
  потребителям; списковость pack'а — из ВИДА РОДИТЕЛЯ, не из поля.
- **Enum:** члены сравниваются по значению, но type-safe (`Weight.ZERO == 0` нельзя); Enum — единый тип у
  членов, Variant — каждый член своего типа.
- **Тип переменной — монотонное расширение** (`x := expr` — тип из инициализатора, join по присвоениям);
  невозможный вывод — явно `std::any`. Голый тип-имя справа в `:=` — ошибка (тип через `::=`).
  **⚠ Несовместимые категории в одной переменной/поле (число ↔ строка) ПО УМОЛЧАНИЮ → Error
  (смена группы — НЕ разрешённое авто-расширение): auto-variant (`std::variant`) включается только
  через `-Wwiden-variant=warning`;** открытое множество (есть `Any`/нетипизированный источник) → ошибка
  с требованием `:Any`. Путь вывода переменной и ПОЛЯ ЕДИН (финальный тип поля материализуется
  во ВЛАДЕЛЬЦА-форму, `record_decl_analyzer`).
  Владелец сведения — `closedUnionOf(..., kRepresentableTypes)` (types): сведение ТОЛЬКО арифметики;
  иерархия записей НЕ сводится к базе (by-value копия срезала бы значение) — замкнутый, но невыразимый
  набор даёт ОТДЕЛЬНУЮ диагностику «нужна аннотация», не «набор не замкнут». **⚠ Финальный тип выводимой цели материализуется
  на ВСЕ её сайты простой записи** (отложенный перестамп `Binary::lhsType` при расширении —
  `recordInferredWriteSite`/`widenInferredTarget`); без этого кодоген видел бы у ранних записей
  до-widening тип и не выбирал альтернативу variant ([target.executability]).
- **⚠ Наборы типов (`:A + :B`, исключения `-`) — валидация комбинаций + разворот параметра:** ведущий `-`;
  `-` лишь для подтипа начального типа; дубль корня; пересечение головных типов (обязаны быть из разных
  цепочек). Составной (шаблонный) член (`vector<Int32>`) допустим: резолвится в identity; набор-ЗНАЧЕНИЕ
  с составной альтернативой материализуется в `std::variant<...>`, а контейнерный литерал-инициализатор
  коэрцируется к КОНТЕЙНЕРНОЙ ветке набора (`coerceArrayInitToTarget`). Набор в параметре СВОБОДНОЙ функции
  разворачивается в скрытый типовой параметр с границей-набором (`desugarTypeSetSignature`; ≡ `<T:combi> f(x:T)`),
  вызов разрешается членством аргумента. Набор в параметре МЕТОДА тоже поддержан: скрытый типовой
  параметр добавляется к параметрам метода, а вызов метода с типовыми параметрами резолвится УНИФИКАЦИЕЙ
  (единый конвейер `resolveCallSite` в `method_call_typer`), как у свободных generic-функций.
  Набор в ПОЗИЦИИ ВОЗВРАТА: если его тип СОВПАДАЕТ с набором-параметром (позиционное сопоставление),
  тип возврата — сам скрытый типовой параметр `T` (не `std::variant`; инстанциация подставляет тип
  аргумента); иначе — замкнутый набор-значение (`std::variant`).
- **⚠ Связка границы = вид предиката:** `<T:X>` и `<T ~ :X>` дают ОДИН TypeId (синоним, номинал),
  `<~ :X`/`<~~ :X` — ИНТЕРФЕЙСНАЯ граница (все/ровно публичные методы образца), `~~ ( … )`/`~~ :X` —
  ПОЛЕВАЯ; `~~~` в наборе/границе — ошибка. Объединение веток
  разрешено, но члены через границу видны только при ЕДИНСТВЕННОЙ ветке (иначе «cannot access members
  through a union bound»); в наборе-ТИПЕ (`Name ::= …`) структурная ветка ДОПУСТИМА и означает
  интерфейс (набор с одной `~~`-ветвью в позиции параметра разворачивается в скрытый типовой параметр с
  этой границей; в позиции значения — явная ошибка «no C++ representation»). Проверка границы — ОДНА
  функция `boundViolationReason` (`nullopt` = членство выполнено); из неё же берётся ТЕКСТ причины для
  диагностики вызова (какого члена не хватает), `templateParamBoundSatisfied` = отсутствие причины.
- **⚠ Проверки = предмет × сила:** `~` — номинал (наследование, владелец `isSubtypeOf`); `~~`/`~~~` —
  ПОЛЯ (есть все / ровно); `<~`/`<~~` — ИНТЕРФЕЙС по классу-образцу (все методы / ровно методы). `~~`/`~~~`
  с литералом — требования к ПОЛЯМ (`name` — «есть», `name: Type` — точный тип). Утиный субъект НЕ
  выводится из вида RHS: поля — полевая семья, методы — интерфейсная. `<~` — с ПРИВЕДЕНИЕМ типов
  (возврат ковариантен, параметры контравариантны), `<~~` — точные сигнатуры; строгая форма — равенство
  наборов членов (`memberSetSatisfiesStrict`, wildcard «поле без типа»).
  **⚠ `~~`/`~~~` — только compile-time:** на полиморфном/стёртом/неизвестном типе — Error (рантайм-полей
  нет). `<~`/`<~~` статически — по `MethodTable`; динамически — только при наличии method-таблицы, иначе Error.
  `~` на полиморфном/native типе — runtime (`trust::typeMatches<T>`), на `:Any` — по ЗАПИСАННОМУ trust-тегу
  носителя (`anyTypeMatches(value, TypeId)`: подтип trust-типа без RTTI), а для стёртого тега — точечный
  `anyTypeMatches<T>`/подтип `nominalMatches` (динамический `typeid`); сопровождается отключаемым
  `-Wdynamic-type-check`; `-fno-runtime-type-info` запрещает динамическую форму. `<~`/`<~~` динамически —
  `trust::interfaceMatches` по сгенерированной method-таблице (номинальные trust-типы и `:Any`);
  `-fno-method-tables` запрещает. Строковое имя типа — opt-in `-freflection` (`nominalMatches`/
  `interfaceMatchesByName`), иначе Error.
- **⚠ Динамический каст `~>` — от ЛЮБОГО типа (не только `:Any`/`ptr`):** результат — тип-цель (не `Bool`).
  Ссылочный источник сравнивается по POINTEE (ЛЮБОЙ ref-вид, не только `kPtr`). Upcast/identity
  (`isSubtypeOf(src, target)`) → `Binary::m_castStatic=true` (кодоген `static_cast`); downcast
  (`isSubtypeOf(target, srcPointee)` — refDown, либо `valueDown` для значения) → `Binary::m_castDowncast`
  (`dynamic_cast<T*>` для `ptr`, иначе `dynamic_cast<T&>` → значение `T`); источник `:Any` — runtime
  `anyTypeMatches`+`getAs` (провал→`Error`). Вид ссылки РЕЗУЛЬТАТА сохраняет только `ptr` (`T*`);
  прочие источники дают ЗНАЧЕНИЕ `T`. `Binary::m_castTarget`/`m_castStatic`/`m_castDowncast` — семантика
  единственный писатель, кодоген только читает. **⚠ Identity — static, а не dynamic:** `Derived&` даёт
  `refUp && refDown` ОДНОВРЕМЕННО, поэтому `m_castDowncast = (refDown||valueDown) && !m_castStatic`
  (иначе `const Derived& ~> :Derived` ошибочно шёл бы в `dynamic_cast<Derived*>`). Несвязанные наследованием
  типы (ни upcast, ни downcast, не `:Any`) — ошибка компиляции. `~>?` (CastSafe) → `Optional<T>` (значение
  или пусто); статически доказанный случай — непустой Optional.
  Не путать с `~` (Bool-проверка) и `~~`/`<~`
  (структурные проверки членов — НЕ каст). **`:T(x)` (type-call) для `:Any`→class/record ЗАПРЕЩЁН**
  (номинальный каст — только `~>`/`~>?`); numeric/string-конверсии и `:T(dict)`-конструктор — НЕ каст,
  остаются (проверка в `container_typer::analyzeDictLiteral`).
- **⚠ Единый планировщик `semantic/core/type_check_planner`:** `planTypeCheck` — ОДНО решение
  «статика/рантайм» для выражений и `match` (включая `Any`-кандидата и capability-флаги). Отношение
  берётся из `typeRelationOfGlyph` (`types/call`); второго switch по глифам нет. `TypeCheckPlan.pattern` —
  канонический TypeId; `NominalRuntimeMode` различает dynamic-cast / Any-exact / Any-descriptor / Any-presence.
- **⚠ Литеральный образец-ГРАНИЦА (`<T ~~ ( n: Int32, )>`) — те же требования к ПОЛЯМ**, что и в выражении,
  но интернируется в `RequirementTypeData` (ветка набора: `TypeSetBranchData.root` = id требования).
  Роль образца ставит name resolution (как для `~~`-выражения); `parseTypeSetMembers` распознаёт член-
  `DictLiteral`; `boundViewOf` для такой ветки возвращает САМО требование (поиск полей), кодоген —
  `requires(T p) {
    {p.n}->... }`.
- **⚠ `isCompoundAssignOp` — ЯВНЫЙ список `op=` , НЕ по суффиксу `=`** (иначе `==`/`<=` трактовались бы как
  составные и расширяли тип LHS до Bool).
- **⚠ Контроль переполнения — классификация в семантике (`Binary::m_overflowCheck`):** `typeBinaryResult`
  решает для `+ - *`/`+= -= *=`, возможна ли детекция (знаковые машинные целые), пишет `optional<bool>`;
  unsigned wrap/BigInteger/Rational/не-целые → `false`, вне класса → `nullopt`.
- **Bool в арифметике запрещён** (`+ - *`, `+=…`, `++`/`--`); `true`/`false` = `1:Bool`/`0:Bool`, литералы 0/1 — Int8.
- **⚠ `&&`/`||` — только `Bool`-операнды** (truthiness нет); результат `Bool`. XOR для `Bool` — `a != b`.
  **⚠ `!x` — логическое приведение к `Bool`:** операнд приводится к логическому значению, затем инвертируется;
  `!!x` = само логическое значение (`Bool`). Формы: `Bool` — identity; число/символ — «не ноль»; строка —
  непустота; `Optional` — наличие; `:Any` — runtime `trust::anyToBool`; пользовательский тип — объявленная
  конверсия `Bool(): Bool` (member, без параметров). Форма приведения — `Binary::m_logicalConversion`, при
  `UserConversion` идентичность конверсии (`DeclId` члена) и сигнатура — в `CallSelection` (`axes.calleeKind=kConversion`).
- **⚠ Строгое равенство `===`/`!==` — «один канонический тип» в `typeBinaryResult`:** для встроенных
  скаляров (нет user-перегрузки) десугаренные типы операндов обязаны СОВПАДАТЬ — неявных числовых
  преобразований нет (`Int8 === Int32` — ошибка); при равенстве — обычный путь `Eq/Ne` (C++ `==`/`!=`).
  Для user-типа резолвится объявленный `_eqexact_`/`_neexact_` (`resolveUserOperator`, как `==`).
  `match` `ValueExact` синтезирует `BinaryOp::EqExact` (тот же путь).
- **⚠ Битовые и `//` — только целые операнды:** бинарные `.&. .|. .^. .<. .>>. .>.` и `//`/`//=` при
  float-подобном операнде (kNumbers/BFloat/Complex) — ошибка компиляции (иначе C++ `double & double`
  / усечение `//`); Bool/AP/символы/строки/`:Any`/тензор обрабатываются своими ветками выше.
- **⚠ Совместимость операндов сравнения — единый `types/call/comparison_match.hpp::comparisonOperandsCompatible`:** встроенные скаляры сравнимы только
  внутри числового/Bool семейства либо при СОВПАДЕНИИ типа (число vs строка — Trust-ошибка, а не C++);
  структурные/placeholder-типы не судятся; пользовательские — через `resolveUserOperator`. Типизатор
  (`typeBinaryResult`) лишь вызывает это отношение и диагностирует; второго вычисления нет ([fact.single-derivation]).
  Value-шаблоны `match` проверяются тем же путём (`NameResolutionPass::analyzeMatchPatterns` синтезирует `==`).
- **⚠ `Optional<T>`:** маркер `x?` — syntactic sugar; `Optional<T> ← T` разрешено рекурсивно по внутреннему
  типу, `T ← Optional<T>` и `Optional<T> ← Optional<U>` (`T != U`) — ошибки. `x? := _` — deferred-вывод
  внутреннего типа; `x? := someOptional` — диагностика.
  **⚠ Параметр `a? : T`** оборачивается в `Optional<T>` в `FuncDeclAnalyzer::declareFuncParams` (тип СИМВОЛА
  в теле), не только в `buildFuncType`; `_`/`none` в позиции optional-аргумента кодоген эмитит как
  `std::nullopt` (`isOptionalCppTarget`, emit_common).
- **Константность:** `^` — `QualType::isConst()` (type-state, не identity); `@[const@]` — type-level const.
  Поле записи хранит объявленный `QualType` → const-поле типизируется как const, запись в него — ошибка.
- **Сужение** — только в явно-типизированную цель по ширине (inferred-цели — нет). Цель-ссылка + значение ок
  (обёртка), weak из значения — ошибка; источник-ссылка → цель-значение — ошибка; обе ссылки — оси/pointee совпадают.
- **⚠ `literal :Type` — ЕДИНЫЙ решатель** всех путей (выбор типа + причина) БЕЗ диагностики и БЕЗ fallback
  (невалидный → INVALID). ЕДИНСТВЕННЫЙ репортёр — `typeExpr`; провизионные читатели решают им же, но не репортят.
- **⚠ Generic-функции/МЕТОДЫ/шаблонный native-import:** типовые параметры активируются в
  `TypeResolution::m_templateParamScopes` (НЕ SymbolTable) до `analyzeFuncDecl`/регистрации метода —
  ЕДИНЫМ `pushFuncTemplateParamScope(FuncDecl)` (парная — `popTemplateParamScope`); `resolveTypeRef`
  сначала смотрит этот стек. Type-packs `<T...>` — один trailing; pack-значение в теле запрещено; в возврате
  — только списковый контекст. Non-trailing/zip/pack в class-шаблонах — явные ошибки.
- **⚠ нетипизированная локальная `x := _;` — монотонный вывод по записям:** несовместимая категория → Error
  с требованием `x:Any := _`; без записей/использований → Error «cannot infer type» при выходе скоупа (НЕ
  `-Wunused-variable`); нелокальная untyped `:= _` → Error «requires an explicit type».
- **⚠ Перегрузка — ЕДИНЫЙ резолвер; применяется ВСЕГДА**, в т.ч. при единственной сигнатуре. Результат —
  `CallExpr::selection.effectiveSignature` (ЭФФЕКТИВНАЯ; ставится и для МЕТОДОВ — иначе не материализуется `argumentCasts`).
  Через `argumentCasts` фиксируются приведения аргументов к объявленным типам (C++-имя = trust-имя).
  Повторный резолв по имени запрещён.
  **⚠ Факт «выбранный оператор» — единый факт выбора `CallSelection` (`callee`=`DeclId`, `effectiveSignature`,
  оси `axes.calleeKind=kOperator`; member vs free — по `methodOwner`) на узле** (`Binary`/`CallExpr`/`RefTakeExpr`; конструктор и
  свободная функция/метод — тот же `CallSelection`), писатель — единый `finishUserOperator`/`finalizeCallSite`
  ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]);
  `effectiveSignature`/`callee` ставятся ВСЕГДА (в т.ч. единственная сигнатура, `typeUserOperator`/`typeIncDec`/
  `[]`/`()`/`*`). Кодоген только читает оси (`isOperatorCall(selection.axes)`) и проецирует имя/область
  по `callee` (единый explicit-dispatch: `emitOperatorDispatch`, `emitIncDec`, call/index/deref) —
  перепроверка «пользовательский ли оператор» в кодогене запрещена ([fact.owner]/[fact.single-derivation]): иначе built-in путь (`//`/`%` →
  проверка делителя; C++-выбор `operator…`) был бы ошибочно применён к пользовательскому оператору.
  `overloadConversionRank` зеркалит неявные C++-конверсии; `INVALID` и параметр `:Any` = низший ранг;
  `Any→Any` exact, `Any→concrete` not viable.
- **⚠ Ранжирование односимвольного литерала `Char`/`std::string` (`overloadArgumentRank`):** для аргумента —
  строкового ЛИТЕРАЛА длины 1 (`OverloadArgument::charLiteralElement` = его элемент-тип, пишет
  `callArgCharLiterals`/`singleCharLiteralElementOfArg`) цель-`Char` СВОЕЙ семьи считается ТОЧНОЙ
  (`kExact`); его же строковая цель (tg=kStrings, в т.ч. абстрактный шаблон с семейством 0) — тоже `kExact`.
  Цель-`ptr<const Char>` (C-строковая перегрузка) `kExact` НЕ получает (ссылочный узел наследует группу pointee;
  явно исключён) — ранг `kRepresentation`, поэтому литерал выбирает строковую перегрузку. Итог: при ЕДИНСТВЕННОЙ перегрузке
  неоднозначности нет (`f("Z")`→`Char`, `g("Z")`→`std::string`); при наличии ОБЕИХ перегрузок `Char`/`string` выбор
  НЕОДНОЗНАЧЕН — **явная ошибка** (`call to overloaded … is ambiguous`), а НЕ «тихий» каст. Длина >1 флага
  не ставит (`std::string`). Тип аргумента НЕ меняется. То же правило применено к конструкторам
  (`resolveConstructorCall` / `resolveRecordConstructorBound`): ctor-набор резолвится для всех
  вызовов record-класса (с сохранением диагностики неоднозначности и fix-it на односимвольном
  литерале); именованные аргументы без конструктора — `bindAggregateFields` (designated initializers).
- **⚠ Нативные (`%`) вызовы:** для метода анализатор проверяет арность/типы; для НАБОРА перегрузок выбирает
  сигнатуру; для единственной конверсию делает C++. Имя нативного символа НЕ манглируется; перегрузка
  C-символа (`extern "C"`) — запрещена, C++-имя (`%lib::f`) — перегружается.
- **⚠ Привязка аргументов (`typer/call_binding`):** позиционные/именованные (`.name=`) раскладываются по
  `CallableParamInfo`; все кандидаты ранжируются ЕДИНЫМ `resolveCall`; результат — `CallResolution::boundArguments` в
  порядке параметров. Опущенный слот с default заполняется выражением объявления (полная арность; именованные —
  в любом порядке, пропуск default в середине допустим). Generic: binding выполняется ДО унификации шаблонов
  (перегрузки тоже; binding каждого кандидата до унификации, `rankedDeclaredArgTypes` включает
  default-слоты для полной арности, ранжируются только явные; **⚠ в унификации `unifyTemplateSignature`
  default-слоты НЕ участвуют** — `deduceSlots[i]=0`, иначе тип default-выражения (напр. `T`) конфликтует с
  уже связанным `T`). Default может ссылаться только на ПРЕДЫДУЩИЕ параметры (`Parameter::defaultParamRefs`;
  self/later — диагностика; `self` и ссылка на параметр в ЛЯМБДЕ — явные диагностики, т.к. C++-default-аргумент
  не имеет объекта и не может ссылаться на параметр). native-функции/методы/конструкторы и generic `()`/`[]`
  проходят тот же bound-путь. Конструктор record-шаблона: сигнатуры ctor инстанцируются `<T>`-аргументами
  инстанциации (`resolveRecordConstructorBound(..., targetType)`); без известной цели named-аргументы
  конструктора — fail-closed диагностика. **⚠ Default-значения не входят в функциональный тип:** через `std::function`/вызов значения требуется
  полная арность; опущенные default допустимы только при немедленном inline-вызове `( lambda )(args)`
  (проверка обоих путей — `typeFunctionValueCall`).
- **⚠ Целевой тип аргумента до типизации — единый pre-pass (`name_resolution.cpp`: `setExpectedFromCallParams`/`callParamSource`/`propagateMethodArgumentExpectedTypes`):** маппинг позиция/`.name` → объявленный параметр (именованные и позиционные; free/static-функция, метод, конструктор, call-оператор); цель ставится только для конкретных типов параметров (без template-параметров), дедукция шаблонов остаётся resolveCallSite. Метаданные параметров копируются по значению (не указатель в временный `MethodRef`).
- **⚠ Адрес функции (`RefTyper`): перегрузка выбирается по `expectedType`/явным `<...>` (C++-модель: не-шаблон предпочтительнее шаблона, без цели перегруженное имя — `SemanticCannotTakeTheAddress`); выбранный `DeclId` — в `IdentName::resolvedDecl`; `resolvedStaticOwner` — владелец static-метода (кодоген: qualified-static `C::st`), `RefMakeExpr::m_overloadCast` — квалифицировать `static_cast` к типу указателя; `callResolution.templateArguments` — выведенные типовые аргументы.
- **⚠ Два РАЗНЫХ кейса многоточия:** (1) вариативный прототип `f(...)` кодируется
  `FunctionTypeData::variadicType` (=Any), НЕ лишним параметром; (2) разворот в АРГУМЕНТАХ — capacity-driven
  материализация (`typer/ellipsis`), нужна КОНКРЕТНАЯ сигнатура → только при ЕДИНСТВЕННОЙ (иначе ошибка).
- **⚠ Замыкающее многоточие (Fill/Repeat/Spread) — ЕДИНЫЙ примитив** для аргументов вызова и элементов
  массива. Fill/Repeat семантика МАТЕРИАЛИЗУЕТ (capacity из типа-цели/paramTypes), кодоген многоточия НЕ
  знает; Spread не материализуется — диагностика пост-проходом. ⚠ аргументы метода анализируются ОТДЕЛЬНО
  (ранний return MemberAccess); диагностика «diagnose-then-discard» (без каскада).
- **⚠ Эффективные сигнатуры набора — `effectiveMethodSignatures`:** подставляет T→Elem для Range/Array/Tensor
  и типовые аргументы native-template, СОХРАНЯЯ порядок (индекс выровнен с набором) — на этом держится
  `DeclId` кандидата (запись кандидата несёт сигнатуру и идентичность вместе). `INVALID` в позиции — инстанциация невозможна, диагностирует вызывающий.
  Подстановки КОМПОНИРУЮТСЯ в фиксированном порядке (array → tensor → native-template): `Vector<T>` одновременно array-подобен и нативный шаблон, поэтому взаимоисключение НЕ предполагается.
- **⚠ Валидация операторов — единая `validateOperatorDecl`:** из `analyzeFuncDecl` (СВОБОДНЫЕ),
  `record_decl_analyzer`, `class_decl_analyzer` — у членов иначе объявление принималось бы МОЛЧА. Форма
  member/free — `insideTypeBody()`. Дубликат — по ЭФФЕКТИВНОЙ сигнатуре; postfix dummy — ровно `Int32`;
  свободный оператор обязан иметь ≥1 параметр пользовательского типа. **⚠ Свободный СОСТАВНОЙ оператор
  (`+=`…): получатель (1-й параметр) обязан быть изменяемой ссылкой** (`@[reftype("ref")@]`→`T&`), иначе
  мутация теряется (тихий no-op) — явная ошибка (модель C++/Swift). **Свободные `++`/`--`** (dunder `_inc_`/`_dec_`) поддержаны и тоже требуют получатель-ссылку (C++ free `operator++(T&)`/`operator++(T&, int)`). Регистрация — `m_isOperator` ⟺ имя
  зарегистрировано; «неизвестное системное имя» отсекает `validateReservedFuncName` (в `validateOperatorDecl`
  повторной проверки имени нет).
- **⚠ `resolveUserOperator` — единая точка ДО numeric/ref-веток:** вход — операнды в ИСХОДНОМ порядке, postfix
  (dummy `Int32`). member + free → ОДИН набор кандидатов (member несёт неявный object-параметр), ранжируются
  одной шкалой (C++ [over.match.oper]). Guard — ЛЮБОЙ операнд пользовательского типа (`5 == p` законен).
  Dunder оператора ищется по СИМВОЛУ И АРНОСТИ (арность выводится из числа операндов; `++`/`--` — свой класс):
  различает совпадающие глифы (`*` mul/deref, `-` sub/neg).
  **Generic-оператор (собственные `<T>`):** кандидат template-aware; `signature`/`returnType` — ЭФФЕКТИВНЫЕ
  (инстанцированные) и кладутся в `selection` (единый explicit-dispatch). Свободный
  generic-оператор требует границы-пользовательского типа (`boundViewOf`, модульная изоляция); пак в
  объявлении оператора — ошибка; `[]`/`()` разрешаются общим конвейером `resolveCallSite` (template-aware).
- **⚠ Generic-лямбда/closure:** вызов значения идёт по сигнатуре closure-типа
  (`ClosureTypeData::signature`); generic (TemplateParam-вхождения) — template-aware
  `typeGenericCallable`, иначе `typeFunctionValueCall`; closure НЕ конвертируется в `:Function` при
  generic-сигнатуре (иные closure-типы несовместимы номинально).
- **⚠ Регистрация/резолв операторов:** member-оператор живёт ТОЛЬКО в таблице методов под dunder-именем;
  `analyzeFuncDecl` имя в скоупе НЕ регистрирует (иначе `resolve("_eq_")` внутри класса путал его со
  свободным → ложный ambiguous); свободный оператор — обычная функция; отдельной таблицы операторов НЕТ.
  ⚠ **Свободный оператор живёт в модуле типа одного из операндов** (нет синтаксиса модульной квалификации);
  кодоген изолирует его namespace'ом модуля. `a(args)`/`a[i]` → `_call_`/`_getitem_` (без него — ошибка).
- **⚠ Native single-signature операторы/методы НЕ обходятся:** всегда проходят единый конвейер; одиночная
  native free-функция получает `CallSelection`/`effectiveSignature` через общий финишер (набор из одного
  кандидата). C++-делегирование преобразований аргументов остаётся свойством целевого вызова ([fact.delegated]), но не
  отменяет факт выбора. Статические перегрузки native-класса — набор сигнатур, C++-имя фиксировано.
- **⚠ Унарный оператор: member/free разрешаются РАЗДЕЛЬНО** — обе жизнеспособные формы → явный ambiguous;
  ранги между формами не сравниваются (у member неявный `this` не входит в `arguments`).
- **⚠ const-форма метода — отдельный ключ `^`:** при вызове без явного `^` const-перегрузка выбирается по
  const-квалификатору получателя (const-объект → const-метод, не-const → не-const; `isConstReceiver`), при
  отсутствии нужной формы возвращается имеющаяся. Const-correctness вызовов не проверяется (native-методы).
- **⚠ Статический вызов через тип-узел `:Type<args>::m(...)`:** левый операнд — TypeName без значения
  (`AccessResolver` не ранний-выходит по невалидному `exprType` для такого вызова); тип-левый резолвится и
  вызывается статический метод; типовые аргументы `Ident`-узла материализуются `recordTypeName` в
  `resolveTemplateArgument` (иначе кодоген печатает неразрешённый тип → ICE).
- **⚠ C++-вставка `{
    % ... %}`:** `RawText::embedNames` заполняет семантика; кодоген конвертирует маркер через
  trust-namespace имени. `$`-локальные не квалифицируются.

- **⚠ Диапазон `a..b[..step]` — упорядоченная арифметика + дефолтный шаг `+1`:** (`types/call/promotion.hpp`: `commonArithmeticType`/`arbitraryPrecisionArithmeticType`, владелец `ContainerTyper::analyzeRangeExpr`): целые, вещественные (Float16→Float32), Rational, BigInteger; Bool изолированно — Bool, Bool с числами — НЕСОВМЕСТИМОСТЬ. `:Any`/комплексные/нечисловые — ОШИБКА (нужен полный порядок; `range.hpp` — `static_assert` на arithmetic). **Дефолтный шаг ВСЕГДА `+1`**: обратный диапазон — только явным отрицательным шагом; литеральные `start>stop` без шага — `-Wempty-range` (Error по умолчанию), рантайм — пусто. Число элементов: runtime `Range::count()` (в `range.hpp`) и статическая оценка `rangeLiteralElementCount` (в `tensor_source_check.hpp`): статически — по группе литералов: целые → `uint64`, вещественные → `double` (допуск 1e-9, как `floatCount_`), Rational → `trust::Rational` (та же арифметика, что `Range<Rational>::count`); переменные/унарный шаг/смешение → `nullopt` (runtime reshape). Компилятор использует `trust::Rational`/`BigInteger` из `stdlib/core/builtin` (ребро `semantic->stdlib` объявлено в манифесте; GMP линкуется как внешняя либа). Не вводить второй вывод элементного типа/числа позиций внутри одной зоны.

- **⚠ Статические члены (метод и данные) trust-класса — канон адресации `Type::name`, точечная `Type.name` диагностируется `-Wstatic-member-as-field`:** данные-`Type.CONST` резолвит единый `access_resolver` ДО поиска поля (`findStaticMethod` → тип из returnType, `lhsType` = владелец, `resolvedStaticOwner` = факт статического доступа для кодогена); вызов статического метода `Type.name(...)`/`Type::name(...)` — `method_call_typer`/`CallTyper::typeStaticMemberCall`, и выбор несёт `CallSelection::methodOwner` = тип-владелец. Адресация `Type::name` вне тела типа требует глобальной регистрации символа статического члена (`record_decl_analyzer` → `declareGlobal`, как у нативного класса). Кодоген эмитит `<Cpp>::<member>` по `selection.methodOwner`/`selection.axes.syntax` (kQualifiedStatic); статический метод в теле класса — `static` + баре-имя.

- **⚠ Формат-вызов литерала/строкового значения (`CallTyper`):** callee-литерал `std::string`/`std::wstring` —
  способ (printf/format) по содержимому или явному `@[format("printf")@]`/`@[format@]` на литерале;
  выбранный способ — обычный callee в `CallSelection.callee`: синтетическое объявление `std::format`
  (`builtinStdFormatDeclId`, целевые C++-факты `DeclCppFacts`) либо runtime-функция `trust::formatPrintf`,
  а не отдельный вид callable ([call.single-entity-and-axes]). Формат-строка материализуется обычным АРГУМЕНТОМ 0 (`boundArguments`;
  узел callee): пересчитанная format-строка (named→позиционные индексы `{
    N}`) переписывает текст
  литерала (`setTextInterned`), отдельного поля в `CallSelection` нет. `effectiveSignature` валидна для
  всех трёх путей: `std::format` — concrete `(fmt, args...)→fmt`, printf/dynamic — вариативная
  `(fmt)→fmt` с хвостом `Auto`; понижение аргументов (printArg) — факт записи `Callable`
  (`argumentLowering`, аксессор `CallableRegistry::argumentLoweringOf`), `argumentCasts` не материализуются.
  Строковое ЗНАЧЕНИЕ-формат `fmt(args...)` (std::string/std::wstring) → динамический format:
  callee-runtime-символ `trust::formatDynamic`; именованные аргументы для runtime-строки — ошибка.
  Атрибут `@[format("printf")@]`/`@[format(1,2)@]` на объявлении — явный контракт; формат-строка —
  ЛЮБОЙ аргумент объявления (`strIdx`; `firstToCheck` по умолчанию `strIdx + 1`) — позицию читает
  единый разбор `format_check::parse_format_decl_args` (в записи `Callable` позиция не дублируется).
- **⚠ Доступ к члену строкового литерала (`"ab".size()`):** литерал материализуется в typed-строку
  в `member_emit`; `CallTyper` для литерал-вызова проверяет формат и материализует способ.

- **⚠ Target-directed коллекционные литералы — `array_literal_target.hpp` + `ContainerTyper::coerceArrayInitToTarget`:**
  единое правило совместимости `arrayLiteralTargetCompatible`/`arrayElementValueCompatible` (форма + элементы)
  используется и материализатором (пишет типы литерала/элементов, диагностирует), и ранжированием перегрузок
  (`adaptedCandidateArgTypes` → точное совпадение; после выбора `materializeCallArrayLiterals`). `Array<Elem,N>`
  без заполнителя — строго `N` элементов; заполнение только `... expr ...`/`...` (capacity=N, существующий ellipsis).
  Вложенные контейнеры рекурсивны. Вызовы из var init/assign/return/поля/аргументов — единый материализатор.
- **⚠ N3 (`Vector<T>[i]`):** `templateParamsNeedingDeduction(reg, sig, receiver)` исключает типовые параметры,
  фиксированные типом получателя (класс-шаблон/внешний generic-контекст); только оставшиеся требуют унификации.
  Используется в `method_call_typer` и `operator_resolve`; для free-операторов фильтр не применяется.
- **⚠ Диагностика перегрузок:** список кандидатов — единый `reportOverloadCandidates` (notes) для всех форм;
  DEF-4 fix-it односимвольного литерала — `attachCharLiteralAmbiguityFixits` (ambiguous `Char`/`std::string`).

- **⚠ Statement-only в позиции значения (`x := {
    ... }`):** единая точка `TyperBase::rejectStatementInValuePosition`
  (kindCategory == StmtOnly) — диагностика до кодогена; применяется в `VarTyper` и `BinaryTyper`.
- **⚠ `_iif_`/`iif` (ленивый выбор значения):** 3 позиционных аргумента, условие — общий
  `semantic::checkConditionHasLogicalValue`, общий тип ветвей выбирается по `overloadConversionRank`;
  void-ветвь у функции без аннотации определяется по `CallExpr::selection.effectiveSignature` (`returnType == INVALID`),
  т.к. в модели `INVALID == Void`; кодоген эмитит C++ `?:` (лениво, без вызова интринсика).

- **⚠ Границы native-шаблонов с functor-параметром:** пользовательский `Compare`/`Hash`/`KeyEq` (`operator()`, системное имя `_call_`) в любом типовом аргументе снимает bound-проверку ключа K (C++-семантика std::map/unordered_map); без функтора default-ключ проверяется fail-closed. `sizeof`/`alignof` — интринсики (результат UInt64, операнд-тип/выражение, layout делегирован C++).

- **⚠ `RefTyper`:** `&?` от sync `shared` наследует `accessPolicy`/`impl` в `weak`; `&` — единый
  address-of/borrow (`dependent`) для любого lvalue (включая `shared`-хендл), `&?` — weak только из
  `shared` (`kObserveWeak`); неявное `shared→weak` запрещено; `x :=: _` (move-discard) допустим в
  инициализаторе/присваивании `unique`; проверка `return` идёт тем же `checkAssignmentNarrowing`
  (через `ExprTyper::checkAssignmentType`).

- **⚠ Адрес generic-функции (`RefTyper::typeRefExpr`):** явная форма `&:f<:T,...>` — операнд-`IdentType` нормализуется в `IdentName` с `resolvedDecl` (HIR-verify/кодоген/`thread_check` видят обычную ссылку на функцию), явный AST-список хранится в `RefMakeExpr::m_explicitTemplateArgs` (Internal-слот); сигнатура инстанцируется `instantiateDeclaredSignature` (единый владелец в `types/subst`: разворот type-pack из привязок, без фактических аргументов вызова). Вывод из цели (`&f`) берёт целевую сигнатуру `callableSignatureOf(reg, expectedType)` (разворачивает алиасы `::-` и `ptr`-на-функцию), объявленную — из `Symbol::primarySignature()` (`overloads`, владелец; `buildFuncType` не используется), привязки — `deduceTemplateBindingsFromFunctionTarget`, затем подстановка + `functionValueTypesCompatible`; выведенные типовые аргументы — `CallResolution::templateArguments` (единый `semantic::appendResolvedTemplateArgs` с `CallExpr`). Value-параметры шаблона и type-pack из цели не выводятся (только явные аргументы). `&:nonGeneric` с `<...>` — ошибка 12626, без `<...>` — обычный адрес. Тип-позиционный `RefMakeExpr` аннотации (`r : &Int32`) отличается по материализованному `m_resultType` (`resolveRefAnnotation`) — явная форма `IdentType` обрабатывается только для выражения. Результат — `ptr<Function<concrete>>`.
- **⚠ Declared value template param vs bound:** различение — `semantic::valueTemplateParamType` (см. выше); адрес функции с value-параметром требует явных аргументов (`&:getn<5>`).

- **⚠ Единая политика многоточия (`acceptCallEllipsis`, `ellipsis.hpp`):** `CallEllipsisForm` (function/method/operator-member/unsupported) — единственный маппинг `classifyCallEllipsis → диагностика` + очистка элементов; формы не дублируют switch. `()`-оператор значения — единственный конвейер `resolveCallSite` (subject `kOperatorMember`/`kOfType`); точная диагностика арности единственной сигнатуры (`SemanticOperatorOfType`) — pre-check формы. `resolveInstanceMethodFacts` держит ОДИН путь объединённого набора `member ∪ extension` (в т.ч. с многоточием: ровно один кандидат набора; расширение разворачивает `receiver + args`), отказ многоточия — одна точка `invalidAfterEllipsis`, shape-зависимые tensor-сигнатуры — `applyTensorMethodSignatures`. Конструкторская диагностика — `reportCallFailureForSignatures` (по готовым сигнатурам, без пересборки `CallCandidate`); нативная функция без записи `Callable` — fail-closed `SemanticNoMatchingOverloadForWith`. Формат-проверки — зона `typer/format_call`.

## Relations

- `semantic/core` (обход/резолв), `types` (`resolveCall`/TypeData), `semantic/decl` (объявления),
  `semantic/ref` (ссылочные формы), `transpiler` (читает материализованные факты).
