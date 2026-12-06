# MEMORY.md

> scope: include/semantic (public API)
> role: persistent-memory
> last_reviewed: 2026-12-14
> review_period: 30

## Architecture

Семантика **однопроходная**: имя обязано быть объявлено до использования. Ядро — `NameResolutionPass`
(обход и скоуп-стек, события), анализаторы — через `InlineAnalysisHook`; `SemanticPassRunner` держит
упорядоченный реестр хуков, НЕ понижает AST и НЕ строит HIR. После прогона AST неизменяема (кроме
ErrorExpr-recovery), факты — в ПОЛЯХ узлов, полноту проверяет `verifyTypedAst`. Производные представления
(buildHir→verifyHir→buildMir→DA/dependent) — у `Pipeline`. Публичные заголовки корня: `analysis_api.hpp`,
`semantic_model.hpp`, `diag.hpp`, `solver.hpp`, `literal_type_name.hpp`.

| internal-подкаталог | ответственность |
|---|---|
| `semantic/core/` | обход/скоуп-стек, `AnalysisContext`, resolution, импорт/видимость, макросы |
| `semantic/decl/` | анализаторы объявлений, сигнатуры, полнота типов, record/class |
| `semantic/typer/` | вывод типов, перегрузка/вызовы, операторы, `argCasts`, многоточие |
| `semantic/ref/` | ссылочные виды, DA, dependent/инвалидация, рекурсивные ссылки, stack-check, thread-контракты |
| `semantic/verify/` | `verifyTypedAst`, lint, format-check, trust-анализ, функциональные атрибуты (`function_attrs`) |

## Facts and invariants

- **⚠ Значение-вариант `:Variant`: единственный путь создания — явный вызов альтернативы `Shape.Member(args)`** (зона `typer/variant_access`, `resolveVariantConstruction(actx, core, n)`); извлечение payload — `v.Member` (тип = payload; кодоген `std::get<I>`); `~`-match по альтернативе — сравнение ИНДЕКСА (`NominalRuntimeMode::kVariantMemberIndex`, паттерн `Shape.Member`). Неявного биндинга нет; ошибочные формы (payload без аргументов, извлечение из bare, константа как конструктор) — диагностика без fallback.
- **⚠ Единственность фактов проверяется в точке записи:** `verifyTypedAst` видит только корневой AST
  (`ModuleNode` — без слотов), поэтому инварианты формы импортируемых модулей проверяет писатель (R13).
- **⚠ Использование `@[deprecated]` — единая точка `semantic::reportDeprecatedUse`**
  (`semantic/core/deprecated_use.hpp`): сообщение = текст атрибута, иначе общее; дедупликация по
  (сообщение, range.begin). Хуки — `NameResolutionPass::lookupOrError` (значения/типы) и `doCall` (вызовы);
  кодоген не участвует.
- **⚠ Снимок реестра в `SemanticModel` действителен только до `TypeSystem::reset()`:** модель запоминает
  `generation()`, `typeSystem()` сверяет и даёт `EXPECT` при расхождении (R7).
- **⚠ Канон объявления — через `SemanticModel::canonicalDeclOf(node)`:** проекция факта таблицы символов
  по `DeclId`; нужна потребителям HIR-клона (`optimize`, `pipeline`). Второго хранилища канона нет (R1).
- **⚠ C++-доступ к члену класса проверяется ЕДИНОЙ точкой `checkMemberAccess`** (`typer/member_access.hpp`):
  поля — в `AccessResolver`, методы — в `MethodCallTyper`; «текущий класс» — `currentTypeBodyId()`.
  `protected` дополнительно требует, чтобы объект доступа был типа наследника.
- **⚠ Шаблонная позиция `Name<...>` в СИГНАТУРЕ резолвится ДО site-binding импорта:** `lookupTypeName`
  имеет реестровый фолбэк по уникальному экспортируемому имени, видимость проверяет
  `SymbolTable::findVisibleFromModule` (маска скрытого типа обязана остаться невидимой).
- **⚠ ICE — политика `reportInternalError`:** CLI → `Fatal` + backtrace, код 1; LSP → `Error` и продолжение
  с частичным AST. Тихий `Error` в CLI ЗАПРЕЩЁН (маскирует баг).
- **lowering НЕ мутирует AST:** решения материализуются в HIR; синтетические узлы имеют невалидный range
  (детали — `ir/hir/MEMORY.md`).
- **⚠ UNKNOWN-тип не должен доходить до кодогенерации:** при `INVALID_TYPE_ID` — диагностика + FAULT.
- **⚠ Транспилятору локальные символы недоступны:** семантика сохраняет на узлах тип результата, вид
  операнда и lowering — иначе кодоген не выберет `*(c.lock())` vs `checked_deref(...)`; `*` — без UB на
  nullptr (детали — `ref`/`typer`).
- **⚠ Разименование ССЫЛКИ — встроенный deref, приоритетнее пользовательского `*`:** `isUserOperatorType`
  разворачивает `shared<Class>` к целевому классу; поэтому `ref_typer` проверяет ref-kind
  (shared/weak/unique/ptr/ptrptr/dependent/ref) ДО пользовательского оператора — иначе оператор класса ложно
  перехватывал бы `*ref`.
- **⚠ Операторы проверки типа (`~`/`~~`/`~~~`/`<~`/`<~~`) на ССЫЛОЧНОМ LHS проверяют POINTEE, а не ref:**
  `typeCheckBinaryResult` разыменовывает ссылочный тип операнда (`getPointeeType` при
  `typeRefOf(lhsType) != kValue`) — иначе `b ~ :T` при `b: T&` шло бы по базовым классам pointee
  (теряя сам pointee: `Derived& ~ :Derived` давало бы false). Единый путь для выражений и `match`.
- **⚠ Условие управляющей конструкции (`if`/`while`/`do-while`) обязано нести логическое значение**
  (`checkConditionHasLogicalValue` в `core/name_resolution.cpp`): скаляры/строки/`:Any`/контейнеры/
  native-типы эмитятся как есть (свой C++-bool); от **trust-класса/записи** (`isRecordType`) требуется
  ОБЪЯВЛЕННАЯ конверсия `_bool_()` (классификатор `hasLogicalValue`/`classifyLogicalConversion`,
  `typer/binary_typer`, общий с `!x`). **`Optional` — НЕ неявный bool:** голое `if (opt)` → ошибка
  `SemanticOptionalCondition`; наличие проверяется ЯВНО (`!!opt` — оператор `!` делает `Optional`→bool;
  `opt.has_value()`; `:Bool(opt)`). Преобразование `Optional`→bool РАЗРЕШЕНО (`!`/`&&`-операнды уже
  требуют строгий `isBoolType`), запрещено лишь НЕЯВНОЕ использование как условия. Запись без `_bool_`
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
  `checkAssignmentNarrowing`; динамический тип сохраняется (кодоген — `trust::shared_wrap<V>`).
- **trust-контракты:** обработка — `verify/MEMORY.md`; обход — `core/MEMORY.md`.

## Decisions

- **`AnalysisContext` — агрегат без логики:** зона (данные + правила) — отдельный класс
  (`NamespaceScope`/`TypeResolution`/`ExprFacts`/`AnalysisState`).
- **Многопроходные оптимизации — отдельный MIR/CFG-этап, не semantic.** `QualType` — flow-sensitive
  type-state, в AST мержится вручную.

## Relations

- `ast`, `symbols`, `ir`, `types`, `attrs`, `session`, `pipeline`, `module_loader`; детали — MEMORY
  подкаталогов `core|decl|typer|ref|verify`.
