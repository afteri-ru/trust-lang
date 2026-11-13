# MEMORY.md

> scope: include/types/registry
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

`TypeSystem` — композиционный корень (lifecycle, кеш кодов, общее ядро). Зоны: `TypeStore` (дескрипторы,
identity/видовые проекции), `TypeNameIndex`, `NamedTypeRegistrar` (reserve→push→bind), `MethodTable`,
`BuiltinRegistry`, `StructuralInterner`, `TypePrinter`, `TypeCodeCache`, `FunctionIdentity`,
`BuiltinCoreBuilder`, `TypeAnnotationFacts` (маркеры объявлений, чистится `reset()`). Записи — только через
зону-владельца; чтение — `TypeReadModel` (view над зонами).

## Facts and invariants

- **Мутирующие примитивы зон — `private` + `friend`:** `TypeStore` ← {NamedTypeRegistrar, MethodTable,
  StructuralInterner}; `TypeNameIndex` ← {NamedTypeRegistrar, StructuralInterner}.
- **Зоны не хранят `TypeSystem&`;** `types/subst` принимает `TypeWriteContext{read, interner}`.
- **⚠ `TypeDescriptor*` валиден до `reset()`** (дескрипторы в `std::deque`, адреса стабильны); `reset()` —
  к builtin-состоянию. **`reset()` инкрементирует `generation()`** — единственную точку инвалидации
  производных снимков (`SemanticModel` сверяет поколение, R7).
- **⚠ Дескриптор вне зоны `types` читается ТОЛЬКО именованными аксессорами `TypeStore` (E1/R49):**
  `nameOf`, `methodsOf`, `methodAliasesOf`, `baseTypeOf`, `hasDescriptor`, `userTypeCount` и аксессоры
  формы. `descriptorOf`/`userDescriptors` **приватны**: адрес наружу не выдаётся — прямая адресация полей
  вне компонента невозможна по типу.
- **⚠ Проекции ядра для потребителей без реестра — методы `BuiltinTypeCore`:** `typeNames`/`containsType`/
  `membersOf` считает ВЛАДЕЛЕЦ; потребитель без `TypeSystem` (LSP-каталог) поля `TypeDescriptor` не
  читает (R49). Ядро immutable — проекции не кэшируются.
- **⚠ Имена builtin-ядра интернируются в ПРОЦЕССНЫЙ пул:** `BuiltinTypeCore::name_to_id` переживает
  компиляцию; `BuiltinCoreBuilder::registerBuiltinType` биндит с `KeyPool::kProcess`,
  `registerNativeTemplate` для builtin (`Optional`) — с `processPool=true`. Иначе `string_view` имени
  висит на пул первого `Context` (во втором прогоне builtin-имя «исчезает»).
- **`TypeCodeCache`** — кеш кодов типов (ключ `(структурный TypeId, TypeIdentityScope)`), только для
  binder-free, очищается в `reset()`; владелец — корень, `mutable` (memo).
- **⚠ C++-рендеринг и целевые C++-факты — НЕ здесь:** номинальное C++-имя строит `CppTypeRenderer`
  (`transpiler/type`, R37); `CppTypeFacts`/`MethodDelegates`/runtime symbols — владелец `target`
  (`Context::target()`). `types` хранит только языковые факты.
- **⚠ Ключ фактов (`TypeStore::cppFactsKeyOf`) — единственный чистый предикат адресации:** канонический
  для ВСТРОЕННЫХ (алиасы `String→StrChar` прозрачны), номинальный для пользовательских; ref-биты снимаются.
- **`BuiltinRegistry::abstractBuiltinOf` — языковой предикат «структурный контейнер → абстрактный builtin»;**
  fallback целевых фактов применяет читатель. Второй копии правила нет.
- **⚠ `TypeKey::tag` — ТИПИЗИРОВАННЫЙ дискриминатор идентичности, ВЫЧИСЛЯЕМЫЙ из `TypeData`:** одного
  списка детей недостаточно (layout слотов сигнатуры, языковой ключ native-шаблона, размерности, форма
  тензора, маркер шаблона). Целевые C++-имена в identity НЕ входят. Новый вариант `TypeData` не
  компилируется без описания не-типовых полей.
- **⚠ Интернирование НЕ прерывается на builtin-ядре:** `BuiltinTypeCore` хранит TypeKey-таблицу seed-типов,
  каждый инстанс продолжает её — иначе та же структура получила бы ВТОРОЙ TypeId.
- **`preprocIncludes` — ЕДИНЫЙ список; первый элемент — основной заголовок** (ведущий `@` — quoted include).
  **⚠ Структурные контейнеры (`Array<T>`, `Range<T>`, `Tensor<T,shape>`) своей реализации НЕ несут:**
  include/libs/привязки принадлежат абстрактному builtin.
- **⚠ Общее иммутабельное ядро встроенных** строит `BuiltinCoreBuilder`; корень разделяет результат
  (`builtinCore()`), инстанс хранит только пользовательские типы. `addMethod` — только на пользовательских.
  **⚠ Методы builtin ШИРЕ ядрового интерфейса идут в per-instance overlay `MethodTable`**
  (`addBuiltinExtraMethod`; `reset()` чистит).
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
  `Tensor<Elem,shape>`, native/record-шаблоны. ⚠ Специализация record-шаблона — явный
  `TemplateSpecializationKind` (НЕ выводится из `TypeId`). ⚠ Создание record-инстанциации — ТОЛЬКО
  `StructuralInterner::getOrCreateRecordTemplateInstance` (R26): защита от циклов по ключу `(template,args)`
  и лимит `kMaxRecordInstanceDepth`; диагностика цикла — один раз на ключ (`m_failedInstantiationCycles`).
  Материализация членов приватна (единственный вызывающий — `MethodTable`).
- **⚠ `TypeDescriptor::baseClasses` — `std::vector<BaseClass>{type, access}`:** access — часть
  КАНОНИЧЕСКОЙ записи базы; инстанциация сохраняет access. `BaseClass` — `types/inheritance.hpp`;
  читатели, которым нужен лишь тип, берут `b.type`. `baseClasses` — ОТДЕЛЬНОЕ поле, НЕ `baseType`.
- **⚠ Форма record: единственный писатель `defineRecord` и аксессоры формы (`fieldsOf`/`basesOf`/
  `templateParamsOf`/`instanceOf`) — единственный читатель (R1):** прямые обходы полей запрещены и
  невозможны — поля `RecordTypeData` приватны; внутри `types` — `RecordTypeAccess`.

## Relations

- `types` публичные заголовки/`type_system.hpp`, `types/subst`, `transpiler/type` (рендеринг),
  `session`/`Context` (невладеющий доступ), `pipeline` + `semantic/SemanticModel` (разделяемое владение),
  `target` (целевые C++-факты).
