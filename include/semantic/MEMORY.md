# MEMORY.md

> scope: include/semantic (public API)
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

Семантика **однопроходная**: имя обязано быть объявлено до использования. Ядро — `NameResolutionPass`
(обход и скоуп-стек, события), анализаторы — через `InlineAnalysisHook`; `SemanticPassRunner` держит
упорядоченный реестр хуков, НЕ понижает AST и НЕ строит HIR. После прогона AST неизменяема (кроме
ErrorExpr-recovery), факты — в ПОЛЯХ узлов, полноту проверяет `verifyTypedAst`. Производные представления
(buildHir→verifyHir→buildMir→DA/dependent) — у `Pipeline`. Проверка/материализация формат-вызовов —
отдельная зона `typer/format_call` (`checkFormatArgs`/`checkFormatStringArgs`/`checkPrintFormatFamily`/
`bindFormatArguments`/`builtinSignatureOf`/`applyRuntimeBuiltinSelection`). Детали зон — в `MEMORY.md` internal-подкаталогов
`semantic/*/`.

## Facts and invariants

- **⚠ Перегружаемый `.` (`_dot_`)** — `types/call/operator_registry.hpp` (`Arity::kDot`, `dotFunctionName()`, member-only, `std::string`), `target` без `operator.` (именованная реализация `_dot_`); разрешение и все ошибки — семантика (`Typer`), кодоген только печатает готовый вызов по `MemberAccess::selection` (единый факт выбора `CallSelection`, [call.single-entity-and-axes]).
- **⚠ Адрес функции (C++-проекция):** свободная/native-функция — `&<C++-имя><targs>`; static-метод (`resolvedStaticOwner`) — qualified-static `C::<member>` (не extension-namespace); выбор из набора перегрузок (`RefMakeExpr::m_overloadCast`) квалифицируется `static_cast<ptrType>(&name)` — иначе C++ неоднозначен. Тип указателя берётся из `m_resultType` (`Ret(*)(Args...)`).
- **⚠ Значение-вариант `:Variant`: единственный путь создания — явный вызов альтернативы `Shape.Member(args)`** (зона `typer/variant_access`, `resolveVariantConstruction(actx, core, n)`); извлечение payload — `v.Member` (тип = payload; кодоген `std::get<I>`); `~`-match по альтернативе — сравнение ИНДЕКСА (`NominalRuntimeMode::kVariantMemberIndex`, паттерн `Shape.Member`). Неявного биндинга нет; ошибочные формы (payload без аргументов, извлечение из bare, константа как конструктор) — диагностика без fallback.
- **⚠ Единственность фактов проверяется в точке записи:** `verifyTypedAst` видит только корневой AST
  (`ModuleNode` — без слотов), поэтому инварианты формы импортируемых модулей проверяет писатель ([write-point-check]).
- **⚠ Использование `@[deprecated@]` — единая точка `semantic::reportDeprecatedUse`**
  (`semantic/core/deprecated_use.hpp`): сообщение = текст атрибута, иначе общее; дедупликация по
  (сообщение, range.begin). Хуки — `NameResolutionPass::lookupOrError` (значения/типы) и `doCall` (вызовы);
  кодоген не участвует.
- **⚠ Снимок реестра в `SemanticModel` действителен только до `TypeSystem::reset()`:** модель запоминает
  `generation()`, `typeSystem()` сверяет и даёт `EXPECT` при расхождении ([fact.lazy-projection]).
- **⚠ Канон объявления — через `SemanticModel::canonicalDeclOf(node)`:** проекция факта таблицы символов
  по `DeclId`; нужна потребителям HIR-клона (`optimize`, `pipeline`). Второго хранилища канона нет ([fact.owner]).
- **⚠ C++-доступ к члену класса проверяется ЕДИНОЙ точкой `checkMemberAccess`** (`typer/member_access.hpp`):
  поля — в `AccessResolver`, методы — в `MethodCallTyper`; «текущий класс» — `currentTypeBodyId()`.
  `protected` дополнительно требует, чтобы объект доступа был типа наследника.
- **⚠ Шаблонная позиция `Name<...>` в СИГНАТУРЕ резолвится ДО site-binding импорта:** `lookupTypeName`
  имеет реестровый фолбэк по уникальному экспортируемому имени, видимость проверяет
  `SymbolTable::findVisibleFromModule` (маска скрытого типа обязана остаться невидимой).
- **⚠ Пост-семантические проверки — тот же набор узлов, что анализировала семантика:** тела импортируемых модулей живут в `ModuleNode::parts()[].body` (вне `children()` корня). `SemanticPassRunner` собирает их единым `collectPostCheckRoots` (дедуп по телу части; stdlib-части пропускаются — свой пакет компиляции) и передаёт в `checkRepresentationConstraints`/`reportUnhandledAttributes`/`reportThrowNotException`/`reportIndexTypeWarnings`. Иначе диагностика в импортируемом модуле не выдаётся и пользовательский ввод уходит в кодоген ICE ([ice.only-unreachable]).
- **⚠ `verify/representation_checks` — единый владелец контекстной валидности/представимости ([codegen.not-validator]):** на
  успешной типизированной AST ДО HIR/кодогена проверяет то, что выразимо в `.src` (область/скоуп блоков,
  rethrow/catch, `Base.field` только в методе, экспорт-имя/C-ABI, `@[comptime@]`-строка, вариадический
  оператор, multi-dim/абстрактный tensor, набор типов как значение/структурная ветка, вложенные
  объявления, атрибуты на нативном классе-проекции, целевой C++-стандарт `CppFeature`/`@[cpp_std@]` на
  использовании). Кодоген — не валидатор ([diag.layer-matches-check]/[ice.only-unreachable]).
- **⚠ `verify/ast_checks` — пост-семантические проверки AST** (`-Wunhandled-attr`, `-Wthrow-not-exception`/
  `-Wempty-throw`, `-Wunchecked-ptr-index`/`-Wfloat-index`): вызываются `SemanticPassRunner` (пост-проход
  `unhandled-attr` также из parse-only пути pipeline).
- **⚠ `TypeSet`-узел в позиции типа маркируется в `TypeResolution`** (`markTypeSetType`/`isResolvedTypeSetNode`);
  неразмеченный `TypeSet` в `ExprTyper` — набор как значение.
- **⚠ ICE — политика `reportInternalError`:** CLI → `Fatal` + backtrace, код 1; LSP → `Error` и продолжение
  с частичным AST. Тихий `Error` в CLI ЗАПРЕЩЁН (маскирует баг).
- **⚠ `_` — контекстный none-литерал:** в выражениях допустим только при цели `Optional`/`shared`/
  `weak`/`unique` (пустое значение) и `Void` (пустой возврат); иначе `SemanticNoneUnsupported`
  (проверки — `checkFunctionReturnValue`, `checkArgumentFamilyMismatchForValue`,
  `arrayElementValueCompatible`). Fix-it текст берётся из диапазона исходника, не из `requiredText`.
- **lowering НЕ мутирует AST:** решения материализуются в HIR; синтетические узлы имеют невалидный range
  (детали — `ir/hir/MEMORY.md`).
- **⚠ UNKNOWN-тип не должен доходить до кодогенерации:** при `INVALID_TYPE_ID` — диагностика + FAULT.
- **⚠ Транспилятору локальные символы недоступны:** семантика сохраняет на узлах тип результата, вид
  операнда и lowering — иначе кодоген не выберет `*(c.lock())` vs `checked_deref(...)`; `*` — без UB на
  nullptr (детали — `ref`/`typer`).
- **⚠ Разименование ССЫЛКИ — встроенный deref, приоритетнее пользовательского `*`:** `isUserOperatorType`
  разворачивает `shared<Class>` к целевому классу; поэтому `ref_typer` проверяет ref-kind
  (shared/weak/unique/ptr/ref) ДО пользовательского оператора — иначе оператор класса ложно
  перехватывал бы `*ref`.
- **⚠ Операторы проверки типа (`~`/`~~`/`~~~`/`<~`/`<~~`) на ССЫЛОЧНОМ LHS проверяют POINTEE, а не ref:**
  `typeCheckBinaryResult` разыменовывает ссылочный тип операнда (`getPointeeType` при
  `typeRefOf(lhsType).has_value()`) — иначе `b ~ :T` при `b: T&` шло бы по базовым классам pointee
  (теряя сам pointee: `Derived& ~ :Derived` давало бы false). Единый путь для выражений и `match`.
- **⚠ Условие управляющей конструкции (`if`/`while`/`do-while`) обязано нести логическое значение**
  (`checkConditionHasLogicalValue` в `core/name_resolution.cpp`): скаляры/строки/`:Any`/контейнеры/
  native-типы эмитятся как есть (свой C++-bool); от **trust-класса/записи** (`isRecordType`) требуется
  ОБЪЯВЛЕННАЯ конверсия `Bool()` (классификатор `hasLogicalValue`/`classifyLogicalConversion`,
  `typer/binary_typer`, общий с `!x`). **`Optional` — НЕ неявный bool:** голое `if (opt)` → ошибка
  `SemanticOptionalCondition`; наличие проверяется ЯВНО (`!!opt` — оператор `!` делает `Optional`→bool;
  `opt.has_value()`; `:Bool(opt)`). Преобразование `Optional`→bool РАЗРЕШЕНО (`!`/`&&`-операнды уже
  требуют строгий `isBoolType`), запрещено лишь НЕЯВНОЕ использование как условия. Запись без `Bool`
  как условие → ошибка; `if consteval` (маркер `_`) не проверяется.
- **⚠ `*opt` — проверенное снятие значения builtin-`Optional<T>`** (`typer/ref_typer` →
  `TakeLowering::OptionalUnwrap`, кодоген `(op).value()`; `*^opt`/const → `std::as_const(op).value()`):
  пусто → fail-closed исключение (не UB), зеркало `.value()`. Единственный путь извлечения без sentinel;
  flow-narrowing `if (opt)` НЕ реализуется (явный доступ обязателен).
- **⚠ Нативный индекс-оператор `_getitem_` — единственный член нативного (`::-`) класса, которому
  разрешена нативная привязка:** `:= %seq_at` регистрирует method-delegate (`SubscriptForm::kFreeFunction`) →
  кодоген эмитит проверяемый `trust::seq_at` (границы/отрицательный индекс) вместо сырого `operator[]`;
  прочие `%`-привязки на члене нативного класса — `SemanticNativeExportIs` (owner-projection).
- **⚠ Срезающая копия (`-Wslicing`, `DiagId::Slicing`):** by-value копия значения СТРОГОГО подтипа,
  полиморфного (есть виртуальный метод), в переменную базового типа → предупреждение (динамический тип
  теряется); ref/ptr-направления и неполиморфные базы не диагностируются. **Ссылочная цель НЕ слайсит:**
  `shared<Base> := Derived()` и ковариантность `shared<D>`→`shared<B>`/`ptr<D>`→`ptr<B>` (при `D <: B`)
  разрешены во ВСЕХ позициях (аргумент/возврат/init/assign/поле/элемент) — единый владелец правила
  `isCovariantRefConversion` (`types/type_subtype.hpp`), используемый и рангом перегрузки, и
  `checkAssignmentNarrowing`; динамический тип сохраняется (кодоген — `trust::ref_from_value<Owner>`).
- **⚠ Guarded `shared`/`weak` — fail-closed для динамических форм:** `~>`-каст (`SemanticCastSourceUnsupported`),
  runtime-проверка `~` и match-биндинг по синхронизированной ссылке диагностируются ДО кодогена
  (`TypeCheckRequest::sourceGuarded`): `shared_downcast` определён для `std::shared_ptr`/`std::weak_ptr`,
  не для `AccessShared`.
- **⚠ trust-контракты:** обработка — `verify/MEMORY.md`; обход — `core/MEMORY.md`.
- **⚠ Полнота `match` и биндинг-сужение — семантика-владелец:** `checkTypeMatchExhaustive` (диагностика
  `type-match-not-exhaustive`, Error, отключаема) проверяет закрытую trust-иерархию по
  `closedSubtypesOf` (`types/type_subtype.hpp`), альтернативы набора-значения/`:Variant` и требует
  `default`/`:Any` для открытых/стёртых/типовых-параметров/интерфейсов; `:Any`-образец номинального `~` —
  catch-all (`planTypeCheck` фолдит его в `true` для не-`:Any` кандидата). `prepareMatchAnalysis`
  выполняется в `doBranch` ДО анализа тел ветвей (temp, matcher, планы, биндинги); scrutinee-кандидат
  отношения для ссылочных видов — pointee (единый `unwrapMatchScrutinee`, как в выражениях), а вид
  ссылки (`sourceRef`) планировщик кладёт в `NominalRuntimeMode::kDynamicPtr`/`kDynamicShared`. Перечисления:
  `enum-match-not-exhaustive` — Error; недоказуемое покрытие без `default` — тоже диагностика.

## Decisions

- **Единые точки конвейера вызова ([fact.owner]/[fact.single-derivation]):** `buildArgumentCasts` (`arg_casts.hpp`) — единственный сборщик целей приведения аргументов (call/DictLiteralNode/альтернатива [call.runtime-dispatch]/операторы `_setitem_`/`[]`/`*`; identity-слот хранит сам тип цели); `makeSoleOutcome` (`call_resolver.hpp`) — единственная сборка `CallOutcome` для вырожденного набора (инварианты — `EXPECT`: валидные `DeclId`/эффективная сигнатура/оси; вырожденный набор — ровно один кандидат, `candidateCount = 1`; выбор с ранжированием/унификацией — только `resolveCallSite`/`resolveCall`); `resolveCallSite`/`selectCallCandidate` требуют интернированную функциональную сигнатуру кандидата через ЕДИНЫЙ `candidateFunctionType` (`overload_resolve.hpp`; неинстанцируемые `INVALID`-сигнатуры диагностируются производителем набора); `finalizeCallSite` (`call_resolver.hpp`) — единый финиш разрешённого вызова (`finalizeResolvedCall` + bound-аргументы + non-const ref-проверка) для всех носителей `CallSelection`; `finishUserOperator` (`operator_resolve.hpp`) — финиш объявленных операторных форм (`finalizeCallSite` + array-литералы объявленных аргументов), слоты объявленных аргументов оператора — ЕДИНЫЙ маппинг `operatorDeclaredArgumentValues` (`overload_call.hpp`); `signatureAcceptsArgCount` (`types/call/function_type_match.hpp`) — единственный предикат достаточности арности (variadic/pack учитываются; `minimumArgs` — опущенные default-слоты); форма сигнатуры — там же (`signatureShapesEqual`), `makeSoleOutcome` получает `OverloadResolution` через `resolveCall` (вырожденный набор из 1 кандидата); `symbolHasAnyDefault`/`methodHasAnyDefault` (`call_binding.hpp`) — ввод в binding-стадию; диагностика оператора поддерживает произвольное число операндов (`_setitem_` N индексов + значение; >2 операндов — `SemanticNoMatchingOverloadForWith`/`SemanticCallTo`). `typeTrustFunctionCall` возвращает `true` после обработки (включая `analyzeCallFilling` при многоточии); `typeGenericCallable` финализируется общим `finishCallForm` (производный факт «сигнатура шаблонная» вычисляется по сигнатуре `signatureHasTemplateParams`, не хранится в записи `Callable`; у синтетического call-operator'а без `FuncDecl`-узла `templateArguments` снимаются общим правилом финишера). Многоточие в аргументах static-члена/native-функции/явного template-вызова/альтернативы `:Variant`, а также в `[]`/`[]=` (`rejectOperatorEllipsis`), диагностируется форменно (`SemanticEllipsis`), а не общим пост-проходом (у `()` многоточие разворачивается); политика многоточия форм — единая классификация `classifyCallEllipsis` (`ellipsis.hpp`). `x.f(y)` — один путь `resolveMemberExtensionCallSite` (`member ∪ type-scope extension`, общий с рантайм-планом [call.runtime-dispatch]); `typeExtensionCall` как отдельная реализация устранена; многоточие не выводит форму из объединённого набора (допустим ровно один кандидат набора, отдельная extension-ellipsis реализация устранена). Запись `Callable` синтетической сущности регистрируется ДО `resolveCallSite` (политика `callResolutionFactPolicy` читает метаданные по `DeclId`). Отказ binding-стадии — типизированный `ArgumentBindingFailure` (текст формирует единый маппинг `formatArgumentBindingFailure` в диагностике, [call.single-entity-and-axes]).
- **`AnalysisContext` — агрегат без логики:** зона (данные + правила) — отдельный класс
  (`NamespaceScope`/`TypeResolution`/`ExprFacts`/`AnalysisState`).
- **Многопроходные оптимизации — отдельный MIR/CFG-этап, не semantic.** `QualType` — flow-sensitive
  type-state, в AST мержится вручную.

## Relations

- `ast`, `symbols`, `ir`, `types`, `attrs`, `session`, `pipeline`, `module_loader`; детали — MEMORY
  подкаталогов `core|decl|typer|ref|verify`.
