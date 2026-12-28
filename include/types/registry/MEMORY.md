# MEMORY.md

> scope: include/types/registry
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

`TypeSystem` — композиционный корень (lifecycle, кеш кодов, общее ядро) над зонами-владельцами (дескрипторы,
имена, методы, builtin-ядро, интернирование, печать, кеш кодов, identity функций, факты аннотаций). Записи —
только через зону-владельца; чтение — `TypeReadModel` (view над зонами).

- **⚠ Встроенные (builtin) операции — идентичность из нейтрального каталога (`analysis/builtin_catalog.hpp`) и запись `BuiltinOp` в едином реестре `Callable` ([call.single-entity-and-axes]):**
  каталог — compile-time seed-метаданные (`IntrinsicId`, `RuntimeSymbolId` включая формат-функции
  `formatPrintf`/`formatDynamic`, `builtinTensorMethodDeclId`, `builtinStdFormatDeclId` + детерминированные
  `DeclId`, аналог `Builtin::ID` в Clang); `BuiltinCallablesSeed` (`BuiltinCoreBuilder::build`) регистрирует
  `BuiltinOp` (`kIntrinsic`/`kRuntimeSymbol`) и синтетическое `CallableOverload` `std::format`
  (`signatureDependent = true`, прототип `Auto(...)`). Shape-зависимые tensor-методы — обычные
  методы абстрактных `:Tensor`/`:SparseTensor` в ядре `MethodTable` (`signatureDependent`, ключ
  `name^`; конкретную сигнатуру вычисляет семантика `tensor_method_signature` в общем method-пути).
  Вид операции и обратное отображение
  `DeclId → операция` читаются из записи `Callable` (`builtinOpOf`); параллельных reverse-map-таблиц
  и второго хранилища вида нет ([fact.owner]). Call-operator значения и конструктор альтернативы `:Variant` —
  обычные синтетические `CallableOverload`-объявления (`ensureOverload` в точке создания, идемпотентно),
  не `BuiltinOp`. Формат-вызов — обычный вызов выбранной функции (`std::format` — синтетическое
  объявление с целевыми C++-фактами `std::format`/`#include <format>`, либо runtime-функции
  `formatPrintf`/`formatDynamic`), режим форматирования не является отдельным видом callable. Понижение
  аргументов вызова — факт записи `Callable` (`argumentLowering`, `CallableRegistry::argumentLoweringOf`):
  `std::format`/`formatDynamic`/`_print_`/`_eprint_` — `kPrintFormatArgs`, `formatPrintf` — `kPassthrough`; для lowering ≠
  `kDeclared` семантика не материализует `argumentCasts` (`fillCall`), а кодоген не применяет приведений.
  `_print_`/`_eprint_` имеют материализованную эффективную сигнатуру `(Auto, ...Auto) -> Void`
  (`variadicPrintSignature`); `argumentLoweringOf` fail-closed: для валидного незарегистрированного `DeclId` —
  `EXPECT`, `kDeclared` только для формы без callable (невалидный `DeclId`).
  `kPrintFormatArgs` print-рендерит все аргументы, КРОМЕ аргумента 0 (`std::format`/`formatDynamic`:
  формат-строка — первый аргумент контракта; позиция в `Callable` не хранится, для `@[format]`-функций
  её владелец — `format_check::parse_format_decl_args`).
- **⚠ `TypeStore::getPointeeType(valueType)` возвращает САМ тип, а не INVALID.** Поэтому `getPointeeType
  (t) != INVALID` — НЕ предикат «это указатель/view». Предикат «значение, не ссылка» —
  `isReferenceType(t)` (`typeRefOf(t).has_value()`); безопасное извлечение pointee с
  переносом const — `pointeeOf(QualType)→optional` (nullopt для не-ссылки). Ошибка здесь уже
  приводила к ложной трактовке C-строки `Char^` как символа-значения.
- **⚠ `TypeNameIndex::aliasKey` — конфликт квалифицированного ключа = ДИАГНОСТИКА, не ICE ([ice.only-unreachable]):**
  non-exported ключ, уже привязанный к ДРУГОМУ типу, — пользовательски-выразимый конфликт имён →
  `previous declaration` + `type name '…' conflicts …` (`range` — место нового объявления). Плоский
  (exported) ключ при конфликте снимается (неоднозначность имени, не дубль). Пользовательски-выразимое
  условие не поднимает `EXPECT`.

## Facts and invariants
- **⚠ Обход иерархии типа — единый `type_hierarchy.hpp::visitTypeHierarchy`** (сам тип + `templateOf` + базы);
  на нём держатся capability-маркеры `@[container@]`/`@[dependent@]` (`dependent_type.hpp`) и контракт ссылки
  `@[ref_contract]` (`reference_contract_of.hpp::resolveReferenceContract`, факт —
  `TypeAnnotationFacts::refContractOf`). Второго обхода иерархии у потребителей нет.
- **⚠ «Шаблонность» — ОРТОГОНАЛЬНЫЙ бит `kTypeKindTemplateFlag` (TypeKind бит 27), НЕ категория:** нативный
  шаблон несёт реальную `Group` категории значения (`kContainers`; строковый шаблон — `kStrings`) + флаг;
  `TypeStore::isNativeTemplateType` определяется по ФОРМЕ ДАННЫХ (`NativeTemplateTypeData`), не по группе.
  Биты 28–31 — резерв.
- **⚠ Строки — ИНСТАНСЫ нативного шаблона `std::basic_string<Elem, Traits, Alloc>` абстрактного builtin `:std::basic_string`:**
  `:std::basic_string` — builtin-маркер формы `NativeTemplateTypeData` (пустые args, `Group::kStrings`); инстансы
  интернирует `getOrCreateNativeTemplateType` (ЕДИНЫЙ вход), `Group::kStrings` + `Data` = код семейства. Аргументы:
  элемент (семейство), `std::char_traits<Elem>`, `std::allocator<Elem>` (дефолты объявляет `.src`). Владелец
  канонизирует элемент — алиас элемента не создаёт второе семейство. `std::string`/`std::wstring`/`std::u16string`/
  `std::u32string`/`std::u8string` — seed-имена (`processPool`). Методы объявлены ОДИН раз на `:std::basic_string`
  (именованные параметры `CharT`/`Traits`/`Alloc`), сигнатуры инстансов подставляет `instantiateNativeTemplateMethod`;
  overlay — `stdcpp/string.src`. Строки — ОДИН ИЗ МНОГИХ нативных шаблонов: анализ/кодоген идут ЕДИНЫМ механизмом;
  C++-имя — `std::basic_string<Elem, Traits, Alloc>` (ABI-эквивалент `std::string`).
  **⚠ TChar-строка — безымянный канонический инстанс** (в C++ нет отдельного имени класса для выбираемого
  семейства): идентичность — структурный ключ инстанса шаблона с элементом `TChar`, доступ — единственный аксессор
  `TypeStore::tcharStringType()` (мемоизированный `BuiltinTypeCore::tcharStringType`, immutable seed, инвалидации не требует).
- **⚠ Роль/вид типа — внутренний факт `TypeId` ([type.role-in-typeid]):** классификация по группе/виду кодируется в
  `TypeId` (`Group`/`Data`) и НЕ объявляется в `.src`. Прямое сравнение с `TypeId` группы допустимо для
  жёстко привязанных сценариев (1D/ND, символьное семейство) — только через именованные предикаты этой зоны
  (`isVectorType`/`isRangeType`/`abstractBuiltinOfType` и т.п.), не в потребителях.
- **⚠ Системные интерфейсы-core `:IComparable`/`:IEquatable` (Group::kClasses):** регистрируются ядром
  (`builtin_core_builder_registration`, последними — без сдвига registry_index). Приём типа проверкой
  интерфейсной границы (`<~`) — по наличию оператора: intrinsic (владелец `comparison_match.hpp`) ИЛИ
  тип-ключевой индекс `MethodTable::providesTypeOperator` (member/free операторы; заполняется при
  объявлении оператора, scope-независимо). `isSystemInterfaceType` — предикат ([type.role-in-typeid]).
- **⚠ «Встроенный производный тип» — ОДИН предикат `isBuiltinDerivedType` (`types/registry/type_predicates.hpp`):**
  сам builtin ЛИБО инстанс встроенного шаблона (`abstractBuiltinOf != INVALID`). Его операторы/рантайм-
  дескриптор — ЯЗЫКОВЫЕ (примитив / Group+Data), а НЕ пользовательские объявления: применяется в
  `isUserOperatorType`, «нет рантайм-дескриптора `~ :Any`» (`type_check_planner`), «class-цель Any-каста»
  (`container_typer`). Ad-hoc `isStringType`-guard'ы в общем коде запрещены ([fact.owner]/[builtin.contract-not-implementation]) — только этот предикат.
- **⚠ Seed-регистрация встроенного типа — один канонический `TypeKind`:** `makeBuiltinTypeKind` (Group+Data+
  TypeClass+BuiltinFlag); `TypeClass` передаётся явно (`std::optional`), НЕ выводится из `Data`
  (строки/Dict/Rational/BigInteger/access-обёртки — `NonTrivial`). Порядок seed-регистрации задаёт registry_index.
- **⚠ Тип размера/индекса builtin-метода = тип его C++-члена:** `Range/Array.count/size/at`, `Array.resize`,
  `Dict.size`, строки — `UInt64` (C++ `size_t`); `Tensor.rank/size/shape` — `Int64` (C++ `int64_t`). Сигнатура
  trust-интерфейса и `%member`-привязки обязаны совпадать с C++-типом, иначе `size_t` молча сужается.
  **Все строковые типы, включая `std::basic_string::find*`, возвращают `UInt64`; «не найдено» —
  `npos`** (`std::string::npos`/`std::string_view::npos`, как в C++; byte-view — хелпер `spanFind`, `Int64` -1). Контракт ([representation.versioned-with-compiler]) проверен e2e
  `string_find_npos_run`.
- **⚠ Перечисление членов — ЕДИНЫЙ путь `MethodTable::memberKeysOf`:** включает overlay встроенных и
  fallback на абстрактный builtin (`строка`/`Range`/`Array`/`Tensor`/native template) — ровно то, что находит
  `findMethodInfo`, и имена алиасов. `methodKeysOf` — тот же обход без алиасов (структурные требования);
  LSP-автодополнение берёт `memberKeysOf`, второй обход членов запрещён ([fact.single-derivation]).
- **⚠ Статические члены инстанса шаблона ищутся у АБСТРАКТНОГО владельца:** `findStaticMethodInfo`
  проверяет собственный дескриптор/overlay, `nativeTemplateOwner` и `memberOwnerBuiltinOf` (его
  builtin-overlay, куда `.src`-реализация `=` кладёт static-константу `@::name: T := ...`). `owner` в
  `MethodRef` — сам инстанс-получатель; так `@::st`/`@::npos` доступны через алиас (`std::string::npos`).
  Квалифицированная ссылка `Type::member` резолвится в `lookupOrError` (тип-получатель +
  `findStaticMethodInfo`); `IdentName::resolvedStaticOwner` материализует владельца для кодогена
  (`<C++-тип получателя>::member`), второй резолв в кодогене не выполняется.
- **⚠ Член-ТИПЫ интерфейса — keyed-таблица** (имя-члена → ОБЪЯВЛЕННЫЙ trust-тип): writer —
  `MethodTable::addMemberType` (ЕДИНЫЙ вход), readers — `TypeStore::declaredMemberTypeOf`/`memberTypeNamesOf`.
  У пользовательского/`::-`-ШАБЛОНА — на дескрипторе абстрактного владельца (инстанциация подстановкой,
  `StructuralInterner::instantiateNativeTemplateMemberType` по ИНДЕКСУ named-параметра). **⚠ У ВСТРОЕННОГО
  типа дескриптор ядра ИММУТАБЕЛЕН — член-типы идут в per-instance overlay `TypeStore::m_builtinMemberTypes`
  (симметрично overlay методов); их объявляет `.src`-реализация (`=`-тело), напр. `:value_type` контейнеров.**
  Член-типы встроенного КОНТЕЙНЕР-ИНСТАНСА читаются с АБСТРАКТНОГО builtin вида (`abstractBuiltinOfType`,
  как у методов), а `instantiateNativeTemplateMemberType` для не-native-template контейнеров
  (`Array`/`Vector`/`строка`/`Range`) подставляет элемент вида (`substituteElementParam`). Второй таблицы член-типов нет ([fact.owner]).

- **⚠ `:Vector`/`:Array`/`:Range` — абстрактные native-ШАБЛОНЫ (единый template-путь, [naming.generic-vs-concrete]):**
  регистрируются `templateMarker=true` (как `:std::basic_string`); инстансы — `getOrCreateNativeTemplateType`
  (`getOrCreateVectorType`/`getOrCreateArrayType`/`getOrCreateRangeType` — тонкие обёртки). C++-имя (`cppTemplate` `std::vector`/
  `std::array`/`trust::Range`) и include задаёт `.src` (`<Elem> Vector = %std::vector<Elem>`, `<Elem,N> Array = %std::array<Elem,N>`,
  `<Elem:Arithmetics> Range = %trust::Range<Elem>`).
  `isVectorType`/`isArrayType`/`isRangeType`/`arrayElementType`/`rangeElementType`/`arrayDimensions` — проекции над `NativeTemplateTypeData`
  (owner == `:Vector`/`:Array`/`:Range`; размерность — `TemplateValueTypeData`-узел). Identity — `NativeTemplateTag`.
- **⚠ ОБЪЯВЛЕННЫЕ ПАРАМЕТРЫ native-ШАБЛОНА — факт `.src` ([fact.owner]):** `TypeStore::nativeTemplateParamsOf(marker)`
  (overlay `m_nativeTemplateParams`; единственный писатель — `NamedTypeRegistrar::setNativeTemplateParams`
  из `.src`-декларации/`=`-реализации) — ЕДИНСТВЕННЫЙ источник арности native-шаблона. Резолвер валидирует
  аргументы по нему (напр. `<Elem> Vector` → 1) без хардкода имён/арности; пусто — арность не объявлена.

- **⚠ ДЕФОЛТЫ типовых параметров — факт `.src` (`nativeTemplateDefaultsOf`, overlay, выровнен с params):**
  `<Elem, Alloc = allocator<Elem>>` (`string.src`) — дефолт как ТИП-ПАТТЕРН, зависит от предыдущих параметров.
  Хвостовые ОПУЩЕННЫЕ аргументы заполняет ЕДИНАЯ точка `StructuralInterner::getOrCreateNativeTemplateType`
  (`types`), а не компилятор. Декларация — `template_param: NAME EQ template_arg` (`Term::m_isDefault` →
  `TemplateParam::isTemplateDefault`).
- **⚠ Представление ИНСТАНСА native-шаблона — производная от ОБЪЯВЛЕННОГО kind МАРКЕРА, ЕДИНАЯ точка
  `StructuralInterner::getOrCreateNativeTemplateType`:** группа инстанса = группа маркера (внутренний факт
  реализации, НЕ из `.src`); `Data`/канонизация элемента — по объявленному контракту кодирования группы
  (`isCharStringFamilyGroup`: `Data` = код семейства, элемент канонизируется, kind — builtin+`NonTrivial`;
  иначе `Data` = 1, алиас элемента номинален, [identity.two-domains]). По-групповых/по-имённых веток знания о представлении НЕТ.
- **⚠ Арность native-шаблона — с учётом ОБЪЯВЛЕННЫХ дефолтов:** хвостовые параметры с дефолтом
  (`<Elem, Alloc = allocator<Elem>>`) допустимо опустить; проверка резолвера — диапазон
  `[requiredArgs, declaredParams.size()]` (`requiredArgs` — до первого дефолта), заполнение — та же единая
  точка (`nativeTemplateDefaultsOf`). Спец-веток по имени шаблона (`:std::basic_string`) в резолвере НЕТ.

- **Мутирующие примитивы зон — `private` + `friend`:** `TypeStore` ← {NamedTypeRegistrar, MethodTable,
  StructuralInterner}; `TypeNameIndex` ← {NamedTypeRegistrar, StructuralInterner}.
- **Зоны не хранят `TypeSystem&`;** `types/subst` принимает `TypeWriteContext{read, interner}`.
- **⚠ `TypeDescriptor*` валиден до `reset()`** (дескрипторы в `std::deque`, адреса стабильны); `reset()` —
  к builtin-состоянию. **`reset()` инкрементирует `generation()`** — единственную точку инвалидации
  производных снимков (`SemanticModel` сверяет поколение, [fact.lazy-projection]).
- **⚠ Дескриптор вне зоны `types` читается ТОЛЬКО именованными аксессорами `TypeStore` ([types.owner-of-form]/[fact.ownership-model-completeness]):**
  `nameOf`, `methodsOf`, `methodAliasesOf`, `baseTypeOf`, `hasDescriptor`, `userTypeCount` и аксессоры
  формы. `descriptorOf`/`userDescriptors` **приватны**: адрес наружу не выдаётся — прямая адресация полей
  вне компонента невозможна по типу.
- **⚠ Ядро `BuiltinTypeCore` — идентичность/имена (`typeNames`/`containsType`):** API встроенных типов
  объявляют `.src`-реализации (`=`-тело), методы живут в per-instance overlay `MethodTable`; ядро несёт
  только минимальный интерфейс, НЕВЫРАЗИМЫЙ в `.src` (`Tensor.shape: Vector<Int64>` — у `Vector<Elem>` нет
  поверхностного синтаксиса типа). Ядро immutable — проекции не кэшируются.
- **⚠ Имена builtin-ядра интернируются в ПРОЦЕССНЫЙ пул:** `BuiltinTypeCore::name_to_id` переживает
  компиляцию; `BuiltinCoreBuilder::registerBuiltinType` биндит с `KeyPool::kProcess`,
  `registerNativeTemplate` для builtin (`Optional`) — с `processPool=true`. Иначе `string_view` имени
  висит на пул первого `Context` (во втором прогоне builtin-имя «исчезает»).
- **`TypeCodeCache`** — кеш кодов типов (ключ `(структурный TypeId, TypeIdentityScope)`), только для
  binder-free, очищается в `reset()`; владелец — корень, `mutable` (memo).
- **⚠ C++-рендеринг и целевые C++-факты — НЕ здесь:** номинальное C++-имя строит `CppTypeRenderer`
  (`transpiler/type`, [target.facts-owner]); `CppTypeFacts`/`MethodDelegates`/runtime symbols — владелец `target`
  (`Context::target()`). `types` хранит только языковые факты.
- **⚠ Ключ фактов (`TypeStore::cppFactsKeyOf`) — единственный чистый предикат адресации:** канонический
  для ВСТРОЕННЫХ (алиасы `String→std::string` прозрачны), номинальный для пользовательских; ref-биты снимаются.
- **`BuiltinRegistry::abstractBuiltinOf` — языковой предикат «структурный контейнер → абстрактный builtin»;**
  единственная РЕАЛИЗАЦИЯ — free-функция `abstractBuiltinOfType(const TypeStore&, TypeId)` (`builtin_registry.hpp`);
  её делегируют и `BuiltinRegistry::abstractBuiltinOf`, и overlay член-типов (`TypeStore`-проекция). fallback
  целевых фактов применяет читатель. Второй копии правила нет ([fact.owner]/[fact.single-derivation]).
- **⚠ `TypeKey::tag` — ТИПИЗИРОВАННЫЙ дискриминатор идентичности, ВЫЧИСЛЯЕМЫЙ из `TypeData`:** его
  строит ЕДИНСТВЕННЫЙ исчерпывающий `StructuralTagVisitor` (`std::visit` + `static_assert`): одного
  списка детей недостаточно (layout слотов сигнатуры, языковой ключ native-шаблона, размерности, форма
  тензора, маркер шаблона). Целевые C++-имена в identity НЕ входят. Новый вариант `TypeData` не
  компилируется без описания не-типовых полей.
- **⚠ VALUE-аргумент шаблона — отдельный узел `TemplateValueTypeData` (identity = `TemplateValueTag::literal`):**
  у `NativeTemplateTypeData.args` ЕДИНЫЙ упорядоченный container; типовой аргумент — TypeId типа, value-аргумент
  (`array<Int32,4>`) — TypeId узла-значения (`Group::kTemplateValue`, type-детей нет). Разные значения →
  разные TypeId; литерал КАНОНИЗИРУЕТСЯ (`int_literal.hpp::canonicalIntegerLiteral`: `0x4`/`0b100`/`4` → один
  ключ `"4"`), иначе равные значения с разным текстом дали бы разные TypeId. Рендерится ТОЛЬКО инлайн как
  аргумент шаблона (`renderNativeTemplate`/`printTrustName` → литерал); номинального C++-имени у узла нет.
- **⚠ Интернирование НЕ прерывается на builtin-ядре:** `BuiltinTypeCore` хранит TypeKey-таблицу seed-типов,
  каждый инстанс продолжает её — иначе та же структура получила бы ВТОРОЙ TypeId.
- **⚠ Инстанциация метода/оператора native-шаблона — по ИНДЕКСУ типового параметра
  (`instantiateNativeTemplateMethod`):** все `::-`-шаблоны регистрируют РАЗЛИЧИМЫЕ named-параметры
  (`owner`/`index`, см. `class_decl_analyzer`), сигнатура несёт их TypeId → подстановка по `index`
  (K→args[0], V→args[1]). Встроенные контейнеры (`Vector`/`Array`/`строка`/`Range`/`Tensor`) используют
  АБСТРАКТНЫЙ `TemplateParam` (признак — пустой `owner`) и биндятся к единственному аргументу.
  Владение модулем инстанс не несёт — module isolation читает модуль АБСТРАКТНОГО шаблона
  (`nativeTemplateOwner`).
  **⚠ Сигнатура, НЕ содержащая типовых параметров (метод без `K`/`V`, напр. `size()`), возвращается
  БЕЗ подстановки:** иначе при ≥2 типовых аргументах она ошибочно отвергалась бы sentinel-веткой
  (`args.size()!=1`). Это не «частный случай» — общее правило: нет параметров → нет подстановки.
- **`preprocIncludes` — ЕДИНЫЙ список; первый элемент — основной заголовок** (ведущий `@` — quoted include).
  **⚠ Структурные контейнеры (`Array<T>`, `Range<T>`, `Tensor<T,shape>`) своей реализации НЕ несут:**
  include/libs/привязки принадлежат абстрактному builtin.
- **⚠ Общее иммутабельное ядро встроенных** строит `BuiltinCoreBuilder`; корень разделяет результат
  (`builtinCore()`), инстанс хранит только пользовательские типы. `addMethod` — только на пользовательских.
  **⚠ API builtin объявляет `.src`-реализация** и он идёт в per-instance overlay `MethodTable`
  (`addBuiltinMethod`; `reset()` чистит). В ядре — только члены, НЕВЫРАЗИМЫЕ в `.src`
  (`Tensor/SparseTensor.shape: Vector<Int64>`).
- **⚠ trap (встроенность/предобъявление):** `BuiltinFlag` — признак ПРЕДОБЪЯВЛЕНИЯ, ставится
  seed-регистрацией; `NamedTypeRegistrar::registerType` его СБРАСЫВАЕТ. Классификация — `isBuiltinType`
  (`index <= builtinCount`), НЕ бит и НЕ `index==0`.
- **⚠ Ортогональные квалификаторы:** `getOrCreateStructuralType` требует unqualified child;
  `getOrCreateFunctionType` нормализует TypeId-поля; константность параметров НЕ входит в структурный тип
  сигнатуры. `kTrustFlag` — семантический дифференциатор; `kHasAttrsFlag` — fast-path сравнения.
- **`getDesugaredTypeId` — O(1):** `canonicalType` — кеш ПРОИЗВОДНОГО от `baseType`, не второй источник
  identity; для не-алиаса — сам id.
- **`isCompleteType` = `data.has_value()`; `isForwardDecl` = `!data.has_value()`;** `Data=0` → абстрактный,
  `Data≠0` → конкретный.
- **Инициализация — `TypeSystem(ctx)` один раз;** владение разделяемое: `Pipeline` и `SemanticModel` держат
  один объект; read-view — `read()`.
- **⚠ Структурные виды интернируются по `TypeKey`:** `Range<Elem>`, `Enum`, `Variant`, `Array<Elem>`,
  `Tensor<Elem,shape>`, native/record-шаблоны. ⚠ Явная ПОЛНАЯ специализация record-шаблона —
  `getOrCreateRecordSpecialization` (идентичность = инстанциации `(шаблон, args)`; `kExplicitSpecialization`);
  инстанциатор `getOrCreateRecordTemplateInstance` возвращает уже объявленную специализацию, НЕ перекрывая
  её форму ([fact.owner]: одна форма на идентичность). ⚠ Создание record-инстанциации — ТОЛЬКО
  `StructuralInterner::getOrCreateRecordTemplateInstance` ([instantiation.first-class]): защита от циклов по ключу `(template,args)`
  и лимит `kMaxRecordInstanceDepth`; диагностика цикла — один раз на ключ (`m_failedInstantiationCycles`).
  Материализация членов приватна (единственный вызывающий — `MethodTable`). ⚠ Методы неявной
  инстанциации — набор шаблона; явная полная специализация владеет собственным составом методов
  (`materializeRecordInstanceMembers` её не копирует), поэтому инвариант «метод объявлен на шаблоне»
  к ней не применяется.
- **⚠ `TypeDescriptor::baseClasses` — `std::vector<BaseClass>{type, access}`:** access — часть
  КАНОНИЧЕСКОЙ записи базы; инстанциация сохраняет access. `BaseClass` — `types/inheritance.hpp`;
  читатели, которым нужен лишь тип, берут `b.type`. `baseClasses` — ОТДЕЛЬНОЕ поле, НЕ `baseType`.
- **⚠ Форма record: единственный писатель `defineRecord` и аксессоры формы (`fieldsOf`/`basesOf`/
  `templateParamsOf`/`instanceOf`) — единственный читатель ([fact.owner]):** прямые обходы полей запрещены и
  невозможны — поля `RecordTypeData` приватны; внутри `types` — `RecordTypeAccess`.
- **⚠ Предикат «структурный кортеж» — `isTupleType` (`types/registry/type_predicates.hpp`)**: единый путь
  рядом с `isEnumType`/`isVariantType` (канонизирует через `desugaredTypeId`); потребители не переписывают
  проверку `TypeDataKind::kTuple` ([fact.owner]/[fact.single-derivation]).
- **⚠ VALUE-параметр record-шаблона (`<N:Int32> :Box ::= …`):** в `templateParams` запись занимает позицию
  (арность/идентичность инстанциации), поэтому `Box<5>` ≠ `Box<6>` (value-аргумент — `TemplateValueTypeData`-
  узел в `templateArguments`); value-значение входит в identity через идентичность узла-значения.

- **⚠ Pointee `Void` интернируется СТРУКТУРНЫМ узлом `RefTypeData` (не fast-path-битом):** `applyRefType`
  для `Void` обходит fast-path (при `typeGroupOf(base)==Group::kVoid`) — иначе вид ссылки терял структурный
  pointee, и C++-рендер `@[reftype("ptr")@] Void` → `void*` (ветка `RefTypeData` в `cpp_type_renderer`) не
  срабатывал (TL-0105). `Void` не алиас, поэтому fast-path не нужен.

- **⚠ `TypeDescriptor::defaultConstructibility` (`Unknown/Constructible/NotConstructible`) — единственный факт
  default-конструируемости:** пишется `NamedTypeRegistrar::setDefaultConstructibility` (semantic/decl),
  читается `TypeStore::defaultConstructibilityOf`; нативные/шаблонные — Unknown (вердикт C++).
- **⚠ `TypeDescriptor::typeDeclaration` (`DeclId`) — якорь узла-объявления типа ([call.scope-aware-bounds]):** пишется
  `NamedTypeRegistrar::setTypeDeclaration` из привязки имени типа (`bindTypeName`/`completeForwardTypeName`)
  и при регистрации record ДО анализа тел методов (`record_decl_analyzer`, иначе конструктор по
  injected-class-name внутри собственного метода не находит объявление по `TypeId`), читается
  `TypeStore::typeDeclarationId` → `Context::declNodes()`; невалиден у builtin/синтетических типов
  (тогда явная type-keyed область).
- **⚠ Завершение forward-метода:** `MethodTable::findOwnMethodOverloadIndex/ownMethodOverload/completeMethodOverload`;
  перегрузка заменяется определением (params/decl/access/isVirtual), число сигнатур не меняется;
  `forwardDeclared` записи сбрасывается в `false` (иначе DeclRegistry видит «definition как forward» и выдаёт Duplicate).
- **⚠ `CallableRegistry` — ЕДИНОЕ хранилище записей вызываемых сущностей ([call.single-entity-and-axes]):** ключ — `CallableId` = `DeclId`;
  запись тегирования: `CallableOverload` (объявленная перегрузка, включая синтетические методы/конструкторы)
  либо `BuiltinOp` (встроенная операция, `addBuiltin`; коллизия дискриминатора под тем же `DeclId` — FAIL,
  не слияние). Конструктор record не является методом `MethodTable`, но его запись `Callable` регистрируется
  при объявлении типа (`record_decl_analyzer`, фаза 1): метаданные параметров (names/defaults) читаются
  bound-резолвером по `DeclId` до анализа тела конструктора ([fact.owner]/[call.single-entity-and-axes]). `CallCandidate` метаданные НЕ хранит.
  `ensureOverload` — идемпотентная регистрация синтетических `CallableOverload` (совпадение
  сигнатуры/`signatureDependent` — no-op, коллизия с builtin — FAIL). `add` fail-closed на уже
  зарегистрированный `DeclId` (изменения — `update`/`replace`); `contains` — любая запись,
  `containsOverload`/`get`/`find` — только объявленная перегрузка, `builtinOpOf` — только builtin-запись;
  `MethodTable::clearBuiltinMethods` снимает и overlay-записи `.src` из реестра.
  `MethodInfo::overloads` и `Symbol::overloads` хранят ТОЛЬКО индексы. Запись создаётся ОДНИМ конструктором
  (`semantic::callableRecordOfFuncDecl`: params/isConst/isVirtual/isFinal/access/binders/nativeCpp/forwardDeclared);
  повторная регистрация того же `DeclId` не перезаписывает запись (иначе теряются virtual/final). `MethodRef::entries`
  — per-request value-проекция (`projectOverloadsFor`, эффективная сигнатура record-инстанса подставляется
  `StructuralInterner::substituteRecordInstanceSignature`), а не второе хранилище.
- **⚠ `TypeReadModel::annotations()` — чтение фактов объявлений типа (`TypeAnnotationFacts`) кодогеном:**
  `hasHashContract(TypeId)` (контракт `hash^(): UInt64`, автоспециализация `std::hash<T>`) ставит семантика;
  кодоген не ищет метод по имени в `MethodTable`.

- **⚠ Единый предикат зависимого типа — `types/registry/dependent_type.hpp` ([fact.owner]/[fact.single-derivation]):** `isDependentViewType` / `isDependentTypeContract` / `isContainerType` / `hasDependentElementType` читают `@[dependent@]` и `@[container@]`/`@[releases@]` по `TypeId`/`DeclId` (НЕ строками; `=`-методы builtin получают `DeclId` в `CallableOverload`), наследуют по `basesOf`/`templateOf`; контейнер — шаблон с `@[container@]`, элементы — типовые аргументы инстанса (`NativeTemplateTypeData::args`/record `templateArguments`, без value/template-param), рекурсивно (`Tuple`/`Dict` — структурно). `containerHoldsDependentElements` — единая точка «контейнер держит зависимые элементы» для потребителей (статически зависимый элементный тип ИЛИ `Dictionary` — динамический носитель без элементного типа); `isViewValueType` — «значение есть представление» (`isViewRefKind` ЛИБО `isDependentViewType`).

## Relations

- `types` публичные заголовки/`type_system.hpp`, `types/subst`, `transpiler/type` (рендеринг),
  `session`/`Context` (невладеющий доступ), `pipeline` + `semantic/SemanticModel` (разделяемое владение),
  `target` (целевые C++-факты).

- **⚠ Placeholder-инстанциация record-шаблона:** регистрируется ДО подстановки полей, чтобы ссылочные поля (`weak`/`ptr`/`ref`/`shared`) ссылались на тот же TypeId; повторный вход по стеку возвращает placeholder, а цикл ПО ЗНАЧЕНИЮ диагностируется явно (`recursive instantiation`). `TypeDescriptor::name` — короткое имя (namespace — в `namespacePath` из ключа), иначе `cppIdent` получает `::` и падает ICE.
