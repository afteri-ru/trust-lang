# MEMORY.md

> scope: include/types
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Закрытая система типов: `TypeKind` — идентификация без реестра; `TypeSystem` — метаданные
пользовательских/параметризованных типов; `TypeId` — identity-view, `QualType` — qualifier-view того
же raw (определение и представление — `types/type/MEMORY.md`). Наружу — `TypeReadModel` (read-only) и
зоны записи; разрешение вызова — из `types/call`.

Детали зон — в `MEMORY.md` internal-подкаталогов `types/*/`.

## Facts and invariants
- **⚠ `@[final@]` — семантический факт на `types`, не чтение AST:** переопределение/наследование проверяются по `CallableOverload::isFinal` (перегрузка, вкл. операторы) и `TypeStore::isFinalType` (импортированные базы читаются без AST-узла).
- **⚠ Низкоуровневый const типового аргумента (`:T^`) — identity `const T` (не qualifier):** бит 26 TypeKind на не-ссылочном значении (`isLowConstValueType`/`withLowConst`/`withoutLowConst`, `types/type_id.hpp`); `TypeStore::desugaredTypeId` переносит его на канонический тип алиаса; `substituteTypeParamsImpl` сохраняет const при подстановке; `instantiateNativeTemplateMethod`/`instantiateNativeTemplateMemberType` затухают top-level const (decay значения — `T`); реф-узел нормализует `const T` в pointee-const (`structural_interner_ref`); `collectTemplateParams`/`unifyTemplateType` трактуют `const T` как паттерн. Единственное применение — типовой аргумент (`std::pair<const K,V>`, `std::span<const T>`); с top-level `kConstFlag` (qualifier-байт) не смешивать.
- **⚠ Контракт операций ссылочного вида — ЕДИНАЯ таблица `types/type/ref_operation.hpp` ([reference.operation-contract]):**
  X-macro `TRUST_REF_OPERATION_TABLE` (7 видов) + `TRUST_REF_VALUE_OPERATION_TABLE` (строка
  типа-значения, `std::nullopt`) (`allowed, diagnostic, lowering`), объединённые в
  `kRefOperationTable` (8 строк × операции); перечень операций/имён — X-macro
  `TRUST_REF_OPERATION_TYPES`. Доступ — `refOperationRule`/`refOpAllowed` за O(1) по
  `[вид][операция]` (отсутствие ячейки — FAULT, полнота проверяется unit-тестом).
  Строка типа-значения читается той же таблицей (`refOperationRule(std::nullopt, op)`).
  Диагностические ключи НЕЙТРАЛЬНЫ (types не зависит от semantic), единственный маппинг ключ → `ErrorId` —
  `semantic/typer/ref_op_diag.hpp` (полный switch без fallback). Запрещённая ячейка обязана иметь ключ
  (кроме `kNotApplicable` — операция не относится к виду). Единый вход разрешения ref-конверсии в
  позиции (init/assign/return/поле/элемент и viability аргумента в `overloadConversionRank`) —
  `types/type/ref_conversion.hpp::refConversionRule`; потребители не переписывают правила по виду ссылки
  ([fact.owner]/[fact.single-derivation]/[reference.operation-contract]). `kExpiredCatch` — extension point без текущей языковой поверхности.
- **⚠ «Единый контракт ссылки» — `types/type/reference_contract.hpp` + `types/registry/reference_contract_of.hpp` ([fact.owner]/[fact.single-derivation]/[reference.operation-contract]):**
  `ReferenceContract` — единственное описание поведения ссылочного типа: оси `ownership`/`access`/`guard`/`capabilities`;
  `borrow` — capability (аннотация `@[dependent@]` на типе/классе/методе); ось `access` — режим доступа
  (`none`/`guarded`), guarded-механизм задают модификаторы `RefTypeData` (`policy`/`impl`). Встроенный `RefType`
  проецируется в контракт (`referenceContractOf`); capability — из таблицы `RefType × RefOperation`
  (второго перечня нет; вывод — единый helper `detail::referenceCapabilities`); контракт типа-значения —
  `valueReferenceContract()` (capability из строки value единой таблицы). Ось владения (`RefOwnership`) и её
  группировка `RefAxis` — единственная X-macro-таблица (`TRUST_REF_OWNERSHIP_TABLE` в `typekind.hpp`,
  проекция `RefType → RefOwnership` — `TRUST_REF_TYPE_OWNERSHIPS`); `refOwnershipOf`/`refAxisOf`/
  `isSmartRefKind`/`isViewRefKind`/`isLvalueNativeRefKind` (`kRef`=`T&`, без `rref`)/`isTrivialRefKind` — производные одной таблицы. Импортируемые
  шаблоны объявляют контракт в `.src` атрибутом `@[ref_contract(<ownership>[, <access>[, <guard>]])@]` (факт
  `TypeAnnotationFacts::refContractOf`, наследование `templateOf`/базы); `resolveReferenceContract` —
  единый аксессор контракта (`RefCycleHook`, DA `kCapInitTracking`, view/borrow, конверсии, const/представимость;
  guarded-встроенный ref экспонирует `access=guarded`/`guard=locker`, `@[dependent@]` — `kCapBorrow`).
- **⚠ C++-факты вида ссылки — `target` ([target.facts-owner]):** C++-имя шаблона обёртки и include (`RefCppFacts`,
  `builtinRefCppSeed`, `TypeCppFacts::refCppTemplateOf`/`refIncludesOf`) объявляются в `target`, а не в
  языковой модели; `types/type/ref_type.cpp` строит обёртку по переданному `templateCpp`.
- **⚠ Handle-API ref-kind — builtin-маркеры `SharedHandle`/`WeakHandle`:** `memberOwnerBuiltinOf`
  отображает `typeRefOf == kShared` → `SharedHandle`, `kWeak` → `WeakHandle` (политика/deleter/impl —
  параметры `RefTypeData`, не отдельные владельцы). `MethodTable::findMethodInfo` для ref-kind handle
  ищет методы ТОЛЬКО у маркера (не у pointee); сами типы `shared`/`weak` остаются `RefType`-осью, не
  `NativeTemplateTypeData` ([fact.owner]/[antipatterns.forbidden] сохраняются).

- **⚠ «Поле record по имени» — единый аксессор `TypeStore::findFieldAccess` (обходит базы):** возвращает `{владелец, QualType, видимость, DeclId поля}`. И проверка доступа к члену, и рефлексия атрибутов поля идут этим путём; узла AST по полю — через `Context::declNodes()` по `DeclId`. Второго поиска поля (линейный скан тела record) нет ([fact.owner]/[fact.single-derivation]/[fact.no-ordinal-coupling]).

- **⚠ Значение `:Variant` — полноценный тип:** `VariantTypeData` (единственный владелец членов) хранит `VariantMemberData{name,type,alternative,value}`. Альтернатива значения — член БЕЗ `=value` (`type` = payload, bare → INVALID); член СО значением — константа-член, её ВЫЧИСЛЕННОЕ значение хранится в `value` (реестр — единственный владелец значения; AST-узел `ElementMember::m_value` — исходная проекция, читается кодеком `memberValueCpp`). Список альтернатив `std::variant` = типы ВСЕХ членов (тип константы-члена / payload / bare). Второго хранилища членов/значений нет ([fact.owner]).
- **⚠ Член сумы-типа (`:Enum`/`:Variant`/`:Tuple`/record-поля) — ЕДИНЫЙ состав у владельца:** члены хранятся в дескрипторе типа (`EnumTypeData::members`/`VariantTypeData::members`/`TupleTypeData::elements`/форма record). Значение константы-члена (`EnumMemberData::value`/`VariantMemberData::value`) — ТОЛЬКО реестр; AST-значение — проекция. Статическая рефлексия (`enumeratornames`/`alternativenames`/`fields`) и LSP-каталог читают состав через аксессор владельца (`findMember`/`fieldsOf`/единый `sumMemberNamesOf`), а не из собственного перечня ([fact.owner]/[fact.ownership-model-completeness]).
- **⚠ Отношение ПОДТИПА — единственный владелец `types/type_subtype.hpp` (`isSubtypeOf`):** его
  делегируют проверка наборов типов и граница типового параметра; вторая реализация подтипа запрещена ([fact.owner]). **⚠ Базы (`basesOf`) обходятся для record- и НАТИВНЫХ классов (C++-иерархия `std::out_of_range <: std::logic_error <: std::exception` в `.src`; корень может быть builtin-исключением `std::exception`); тот же derived→base обход включён в `overloadConversionRank` для нативных классов.**
  Там же — единственный владелец «замкнутость и потомки» (`closedSubtypesOf`): `nullopt` = иерархия открыта
  (native-база/неполный тип/типовой параметр), иначе полный набор возможных динамических типов root
  (включая сам root) по именованному реестру; потребитель (полнота `match`) не перечисляет типы сам ([fact.owner]/[fact.single-derivation]).
  **⚠ Внутригрупповое отношение — сравнение ЗАКОДИРОВАННЫХ свойств типа (`Data`) через готовые
  предикаты кодирования (`group.hpp`, владелец классификации; имена групп в `isSubtypeOf` НЕ вписаны):**
  `isArithmeticGroup` — `Data` УПОРЯДОЧЕННАЯ МЕРА (ширина): `Int8 <: Int32`, абстрактный корень (0)
  широчайший; `isCharStringFamilyGroup` — `Data` код СЕМЕЙСТВА (символы/строки): широчайший только
  абстрактный корень (`std::string <: :std::basic_string`/`:Strings`); иначе подтип лишь при равенстве. **Разные группы:**
  корень — абстрактная КАТЕГОРИЙНАЯ умбрелла (`group.hpp::isCategoryUmbrellaGroup`, напр. `:Arithmetics`)
  → подтип = принадлежность КАТЕГОРИИ корня (сравнение масок `categoryMaskOf`). Класс-подобные умбреллы
  (`:Classes`/`:Native`) — НЕ подтип значений (метатип).
- **⚠ Capability политик доступа принадлежит `types`:** `types/access_policy.hpp` — единственный путь
  чтения (`isThreadSafeAccessPolicy`/`isSingleThreadAccessPolicy`); `semantic` имена политик не хардкодит.
- **⚠ Три уровня видимости — ЕДИНЫЙ источник `types/visibility.hpp`** (`TRUST_VISIBILITY_LEVELS`):
  enum, C++-ключевое слово и имя области; тот же тип — вариант наследования базы и доступ члена класса.
- **⚠ `std::array`/`std::vector`/`:Range` — абстрактные native-ШАБЛОНЫ (как `std::basic_string`/`std::optional`):** `std::array` = `<Elem, N> array = %std::array<Elem, N>` (`stdcpp/array.src`), `std::vector` =
  `<Elem, Alloc = :std::allocator<:Elem>> vector = %std::vector<Elem, Alloc>` (`stdcpp/vector.src`). Канонические имена встроенных шаблонов — в namespace `std` (`type::Array`/`type::Vector`/`type::Optional`); C++-имя шаблона (`cppTemplate` `std::array`/
  `std::vector`/`std::optional`) и include задаёт `.src` ([target.facts-owner]). Инстансы — ЕДИНЫЙ `getOrCreateNativeTemplateType` (аргументы:
  элемент [+ value-узел размерности]); доступ — `isArrayType` (оба)/`isVectorType`/`arrayElementType`/
  `arrayDimensions` (проекции над `NativeTemplateTypeData`). Различие Array/Vector — АБСТРАКТНЫЙ шаблон
  (`templateOf`), не спец-поле вида; размерность — `TemplateValueTypeData`-узел в аргументах (identity).
  `abstractBuiltinOf` проецирует на `:std::vector`/`:std::array`. Рост (`push_back`/`resize`) объявлен только на `std::vector`.
  **[naming.generic-vs-concrete]-имена** (`TVector`/`TArray`/`TOptional`, строчные `vector`/`array`/`optional`/`pair`/…)
  объявляются `.src`-алиасами `:T ::- :Marker;` (второе имя, тот же `TypeId`), НЕ в компиляторе.
- **⚠ Явная форма `Vector<:Elem>`** (тип-аннотация в коде) резолвится в структурный `std::vector<Elem>`
  ОБЩИМ путём native-шаблона: `Vector`/`:Vector`/`vector` — `.src`-алиасы `std::vector` (`:Vector ::- :std::vector;`),
  резолв имени даёт тот же `TypeId`; арность — факт `.src`-декларации `<Elem, Alloc = ...> vector`. НЕ спец-веткой
  резолвера и НЕ сравнением по целевому C++-имени. Абстрактный `:Vector` без аргументов
  остаётся валидным (реализацию даёт `stdcpp/vector.src`).
  Фиксированный массив задаётся `:Elem[N]`/`:Array(...)`, а не `Array<:Elem>`.
- **⚠ Арность+границы типовых аргументов — ЕДИНЫЙ вход `validateTemplateArgs` (`types/call/template_bound.hpp`):**
  record- и native-шаблоны проверяются ОДНОЙ процедурой ([fact.single-derivation]); абстрактный аргумент (сам типовой параметр) и
  value-NTTP границе не проверяются — граница разрешается при инстанциации.
- **⚠ CTAD шаблона-типа — ЕДИНЫЙ вход `deduceNativeTemplateCtorInstance` (`types/call/template_instance.hpp`):**
  две формы по объявленной арности — элемент источника по объявленному `value_type` (итераторы/курсоры) ИЛИ
  позиционно из типов фактических аргументов (`pair(k,v)`); предусловие — `isPositionalCtorDeduction`: первые
  `argCount` параметров — типовые, хвостовые имеют объявленные дефолты (заполняются дефолтами ИЛИ берутся
  из типа-цели `targetInstance` через `coerceTemplateCtor`, напр. Cap/Dir у `Iterator<T, Cap, Dir>`).
- **⚠ Цель алиаса — абстрактный маркер нативного ШАБЛОНА ([naming.generic-vs-concrete]):** `:T ::- :Marker;` (builtin `:Vector`/`:Array`/
  `:std::basic_string`/`:Optional` ЛИБО `std::pair`/`std::map`/…) разрешена даже там, где bare-шаблон как тип-ЗНАЧЕНИЕ
  требует аргументов. `resolveAliasTargetType` резолвит такую цель по имени (`lookupTypeName`) и МАТЕРИАЛИЗУЕТ
  факт на узле (`recordTypeName`) — иначе HIR-verify падает. Привязка — `aliasTypeName` возвращает САМ target
  (один `TypeId`). Компилятор конкретных имён (`TVector`/…) не знает — только предикат `isNativeTemplateType`.
- **⚠ Встроенный тип — предобъявление + отдельная реализация:** предрегистрация в реестре (`registry`),
  реализация — ОПРЕДЕЛЕНИЕ `=` (`::=` для встроенного имени запрещён), одна реализация на `TypeId`
  (`stdlib/core/builtin`). Provider-gate — в `pipeline` до HIR.
- **⚠ Встроенные рефлекторы (`name`/`_name_`) — реестр `types/reflect/reflect_builtin_x.hpp`:**
  единственный источник имён/вида аргументов/описаний (enum, LSP-каталог, `-Whelp-reflect`); рефлектор
  фактов не хранит — это проекция владельцев. Публичный umbrella — `types/reflect.hpp`. Единое значение рефлексии — `:MetaInfo` (builtin-native `Group::kNativeClass`, C++-носитель `trust::MetaInfo` из `stdlib/core/builtin/meta.src`); типовой рефлектор `_type_of_` даёт типовую ИДЕНТИЧНОСТЬ (`:MetaInfo`), а не строку. `is_scoped_enum` — `Wrapped` (`enumRepresentationOf`), синоним `structure` — без суффикса `_of`.
- **⚠ Представление `:Enum` — производный факт (`enumRepresentationOf`, `type_predicates.hpp`):** хранимого признака нет; машинное целое (`isCEnumValueTypeGroup`: `kIntegers|kUnsigned`) → `CPlain`, иначе `Wrapped`. Владелец C-тега — `EnumTypeData::cppName` (нормализуется `nominalCppName` с областью объявления); имена синтетических хелперов — `enum_helper::*` (`type_names.hpp`).
- **⚠ Три константности не смешивать:** type-level `kConstFlag`, declaration `attr::Const` (→ `const`
  + запрет записи), became-const (flow-факт DA).
- **⚠ Низкоуровневый const pointee — отдельный identity-бит `kTypeKindPointeeConstFlag` (bit 26 TypeKind):**
  `const T*`/`const T&` входит в `TypeId`/`TypeKey` (как в C++), в отличие от top-level `kConstFlag`
  (qualifier-байт, identity не входит). Ставится на узел ссылки; `getPointeeType(QualType)` проецирует
  в const pointee и НЕ переносит top-level const УМНОГО вида (это константность привязки, §15.3 REFType.md).
  Второго представления pointee-const нет ([fact.owner]).
- **`RuntimeSymbol`** — только не-типовые функции (X-macro): языковая идентичность (имя в trust-коде,
  `RuntimeSymbolId`, `DeclId`) — нейтральный каталог `analysis/builtin_catalog.hpp`; C++-символ и заголовки —
  целевые факты `target/runtime_symbols.hpp` (ключ — `RuntimeSymbolId`, [target.facts-owner]).
- **⚠ Допустимый источник инициализации тензора — ОДИН предикат `types/tensor_source.hpp::tensorSourceKindOf`**
  (`TensorSourceKind` Str/Dict/Range/Tensor/Other и `tensorSourceFactory`; `Range` -> `fromRange`): его используют И семантика
  (`checkAssignmentNarrowing`), И кодоген (`emitValueForTarget`/`ExprEmitter`) — второго пути решения
  «источник → тензор» нет ([fact.owner]/[fact.single-derivation]). `types` выбран потому, что `semantic` и `transpiler` независимы, а оба
  зависят от `types`. `TensorSourceKind::Str` — только `kStrings` (одиночный `:Char` источником тензора НЕ является).
- **⚠ «Тензороподобный тип» — ОДИН аксессор `TypeStore::isTensorLike`/`abstractTensorOf`** (конкретный
  `Tensor<Elem,shape>` ЛИБО абстрактный `:Tensor`/`:SparseTensor`; отображение на абстрактный builtin —
  `abstractTensorOf`). Вторые ручные проверки `isTensorType(c) || c == :Tensor || c == :SparseTensor`
  запрещены ([fact.owner]/[fact.single-derivation]).
- **⚠ Обратные конверсии `Tensor→строка`/`Tensor→Dict` — ОДИН предикат `tensorReverseKindOf`** (тензор-источник +
  группа цели; `types/tensor_source.hpp`), общий для семантики и кодогена; ранг-1 проверяет семантика.
- **⚠ Broadcasting статических форм тензора — ОДИН владелец `types/tensor_broadcast.hpp::broadcastTensorShapes`**
  (NumPy/torch: выравнивание осей справа; размерности равны либо одна из них 1). Используется семантикой
  (`typeTensorBinary`) для формы результата арифметики/сравнений/логики. Пустая форма — динамическая/неизвестный
  ранг: статический вывод невозможен (совместимость не опровергается). Второго правила broadcast нет.
- **⚠ Таксономия `Group` — ОДИН перечень в `runtime/trust/type_state.hpp`:** из него генерируется `enum`
  (X-macro локален для заголовка); категория значения и трейты (`categoryMaskOf`/`traitsOf`,
  `isAbstractGroup`/`isMarkerGroup`/`isClassLikeGroup`/`isRuntimePolymorphicGroup`) — исчерпывающие
  `switch` без `default` в `types/group.hpp`. Локальные перечни групп запрещены (новый `Group` обязан
  ломать сборку, а не молча получать «нет категории»). Трейты — независимые оси, не сливаются в один предикат.
- **⚠ `TypeReadModel::groupOf` — единственный путь «каноническая группа типа»:** снимает алиасы;
  потребители не собирают `typeGroupOf(store().desugaredTypeId(...))` вручную ([fact.single-derivation]).
- **⚠ Единственный владелец потери точности числовой конверсии — `types/type/numeric_conversion.hpp`
  (`isLossyNumericConversion`):** `Float* → Int*/UInt*` и сужение ширины float запрещены без явного
  каста; используется семантикой в init/assign/return, элементах литералов и аргументах вызова
  ([fact.owner]/[fact.single-derivation]). Отдельные перечни «float→int» в потребителях запрещены.
- **⚠ Value→ref wrap — часть единого `refConversionRule`/`isRefValueWrapConversion`:** значение
  `D` оборачивается в `shared<B>`/`ptr<B>`/... если `D <: B` (wrap + ковариантный upcast);
  `overloadConversionRank` даёт такому аргументу ранг `kRepresentation` (ниже точного `Base` и
  ковариантного `shared<Derived>`).
- **⚠ Ковариантность ссылок — ЕДИНЫЙ владелец `isCovariantRefConversion` (`types/type_subtype.hpp`):**
  `shared<D>`→`shared<B>`, `ptr<D>`→`ptr<B>` при `isSubtypeOf(D,B)` (control block сохраняется, динамический
  тип не срезается). Предикат используют И `overloadConversionRank` (позиция аргумента), И `semantic`
  `checkAssignmentNarrowing` (init/assign/return/поле/элемент) — второго определения правила нет ([fact.owner]).
- **⚠ Эффективный замок ссылки — ЕДИНЫЙ предикат `effectiveLockOf` (`types/access_policy.hpp`):** класс
  реализации `implType`, иначе политика `accessPolicyType` (INVALID — замка нет). Ковариантность
  синхронизированных ссылок разрешена по критерию «ЭФФЕКТИВНЫЙ ЗАМОК СОВПАДАЕТ» (не «политики равны»):
  тогда общий control block ⇒ ОДИН замок на объект (`trust::AccessShared`). Разные механизмы/политика
  только у одного конца — запрет (fail-closed: нет тихого слайсинга/двух замков).
- **⚠ «Открытость» члена представления — ОДИН предикат `isOpenRepresentationMember` (`INVALID/Any/Auto`):**
  его берут и `closedUnionOf`, и классификатор уровня `optimize`; второе определение правила запрещено.
- **⚠ Целевые C++-факты (C++-имя/include/libs/шаблон, делегаты методов) — в компоненте `target`:**
  `types` их не хранит; адресация — `TypeStore::cppFactsKeyOf` (см. `target/MEMORY.md`).
- **⚠ Встроенный функциональный тип — `:Function<:Ret, :P1, ..., :T...>`:** зарезервированное имя,
  return-first, хвостовой pack = variadic (`Any...` нормализуется в sentinel Auto как у `...`);
  резолв — `TypeResolution::resolveTypeRefImpl`, построение — только `getOrCreateFunctionType`
  (FunctionTypeData), C++-рендер — `std::function<...>`; совместимость значений — единый
  `types/call/function_type_match.hpp` (void нормализуется INVALID↔`:Void`).
- **⚠ Closure-тип (`ClosureTypeData`) — номинальный тип замыкания GENERIC-лямбды:** `{signature,
  nominal(DeclId)}`, Group `kCallable`/data=2; обычная лямбда остаётся `FunctionTypeData`. Внесён в
  identity (`ClosureTag{nominal}` + сигнатура-child); ОПАКЕН для `forEachTypeChild`/вывода. Конверсия
  closure→`:Function` запрещена (шаблонный call-оператор), closure→`:Any` — нет; в C++ эмитится
  именованным closure-классом, `auto` НЕ используется.
- **⚠ `dependent` — СВОЙСТВО (аннотация `@[dependent@]`), а НЕ вид ссылки ([fact.owner]/[representation.versioned-with-compiler]):** маркер/атрибут `&`
  создаёт обычную ссылку `T&` (`RefType::kRef`, C++ `T&`). Зависимым
  представлением объект/ссылка становится ТОЛЬКО при `@[dependent@]`; без атрибута не отслеживается.
  Владелец свойства — `TypeAnnotationFacts`/capability `kCapBorrow` (`reference_contract_of`,
  `isDependentViewType`), оно ортогонально категории типа. `@[dependent@]`-поле запрещено
  (`SemanticDependent`), параметр/локальная — разрешены; возврат представления из функции — функция
  помечена `@[dependent@]`. Зависимая ссылка = `@[reftype("ref")@]`/`&` + `@[dependent@]`.
- **⚠ C-строка — ПРОИЗВОДНЫЙ указатель `ptr<const Char>` / `ptr<const WChar>`:** `applyRefType(element, kPtr,
  pointeeConst=true)`, отдельного зарегистрированного типа нет ([fact.owner]). Элементы строк — самостоятельные
  базовые типы `Char`/`Char8`/`Char16`/`Char32`/`WChar` (C++ `char`/`char8_t`/`char16_t`/`char32_t`/`wchar_t`),
  не алиасы Int8/Int32. Все символьные типы — ОДНА группа `kChars`, все строковые — ОДНА группа
  `kStrings` (`std::basic_string<Elem, Traits, Alloc>`: инстанс нативного шаблона `NativeTemplateTypeData` абстрактного builtin `:std::basic_string`; `Data` — код семейства
  элемента; у незамещённого `std::basic_string<T>` в сигнатуре шаблона `Data = 0` — не семейство);
  `std::string`…`std::wstring` — seed-имена инстансов кода семейств; `TChar` — предобъявленный символ (C++-проекцию задаёт программа), его строка — инстанс `std::basic_string<TChar>`; `SysChar` — builtin-алиас `WChar`. Категория обеих групп — `Strings` (символ — не число, арифметика только через явное
  преобразование), `Data` — код семейства (нумерация — контракт представления `runtime/trust/type_state.hpp`), а НЕ
  ширина. Ширина символа — целевой факт `TargetContract::charWidthOf`
  (в `types` не хранится; `wchar_t` — по целевому triple). `c_str()/data()` — const
  `@[dependent@]`-методы (view в буфер строки). **⚠ `length` — ВТОРОЕ ИМЯ `size` у ВСЕХ строковых
  семейств** (`.src`-реализация объявляет его с той же нативной привязкой `%size`; отдельного C++-вызова нет). **⚠ `TypeClass` — явный факт жизненного цикла:** строки
  (и Rational/BigInteger/Dict) — `kNonTrivial`, а НЕ `kTrivial`; класс НЕ выводится из `Data`
  (`type_state.hpp::makeBuiltinTypeKind` — единый канонический kind builtin, включая `BuiltinFlag`/class).

## Decisions

- **Алиас — привязка ИМЕНИ, не свойство типа:** alias-метаданные живут в объявлении/analysis-таблицах;
  в рантайме алиасов нет. Пользовательский `::=` — новый номинальный `TypeId`, `::-` — второе имя.
- **Единая точка C++-идентичности сигнатур — `FunctionIdentity`** (AST-независима, `types/func`).
- **Native-контракт:** C++-делегация — только native free C-linkage single-signature; имена не манглируются.

- **⚠ Единая конверсия ссылок:** `isCovariantRefConversion` разрешает weak-ковариантность (`weak<D>`→`weak<B>`)
  наряду с shared/ptr; `refConversionRule` запрещает `shared→weak` без `&?` и смену эффективного замка
  (`kLockMismatch`); `Optional<shared<Base>>` принимает `shared<Derived>` через `optionalInnerCompatible`
  (тот же `refConversionRule`). Снятие pointee-const (`shared<const T>`→`shared<T>`, `Optional<shared<const T>>`
  → `Optional<shared<T>>`) запрещено: предикат `hasPointeeConstDrop` (`types/type/ref_conversion.hpp`)
  проверяется в позициях конверсии (семантика печатает оба квалифицированных типа), а `~>` сохраняет
  pointee-const источника. `x :=: _` (move-discard) — законный перенос unique.

## Relations

- `semantic` (писатель зон), `transpiler` (C++-рендеринг и порт целевых фактов), `runtime`
  (`type_state.hpp` — единственное определение `TypeId`/`QualType`), `symbols` (binder-контекст),
  `target` (C++-факты), `analysis` (режимы/классификация проверок).

- **⚠ Capability `static_view` — НЕ бит TypeKind:** `TypeStore::isStaticViewType` (overlay на канонический TypeId; ключ — `TypeStore::m_staticViewTypes`). Вычисляется семантикой по структуре нативного импорта автоматически; ручной `@[static_view@]` проверяется тем же предикатом. Проверки конверсии литерала и fix-it используют capability, а не имя типа.
