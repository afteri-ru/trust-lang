# MEMORY.md

> scope: include/types
> role: persistent-memory
> last_reviewed: 2026-12-05
> review_period: 30

## Architecture

Закрытая система типов: `TypeKind` — идентификация без реестра; `TypeSystem` — метаданные
пользовательских/параметризованных типов; `TypeId` — identity-view, `QualType` — qualifier-view того
же raw (определение и представление — `types/type/MEMORY.md`). Наружу — `TypeReadModel` (read-only) и
зоны записи; разрешение вызова — из `types/call`.

| internal-подкаталог | ответственность |
|---|---|
| `types/call/` | `resolveCall`, сигнатуры методов, binder'ы, унификация шаблонов, операторы, отношение проверки типов |
| `types/func/` | `FunctionIdentity`: каноническая идентичность сигнатур/перегрузок |
| `types/names/` | `StorageKey`, видимость на сайте импорта |
| `types/registry/` | реестр/зоны, интернирование, структурные виды, builtin-ядро |
| `types/subst/` | подстановка типовых параметров, унификация |
| `types/type/` | модель `TypeData`, `RefType`, представление `TypeId`, `MethodKey` |

## Facts and invariants

- **⚠ Значение `:Variant` — полноценный тип:** `VariantTypeData` (единственный владелец членов) хранит `VariantMemberData{name,type,alternative,value}`. Альтернатива значения — член БЕЗ `=value` (`type` = payload, bare → INVALID); член СО значением — константа-член, её ВЫЧИСЛЕННОЕ значение хранится в `value` (реестр — единственный владелец значения; AST-узел `ArgNode::m_value` — исходная проекция, читается кодеком `memberValueCpp`). Список альтернатив `std::variant` = типы ВСЕХ членов (тип константы-члена / payload / bare). Второго хранилища членов/значений нет (R1).
- **⚠ Член сумы-типа (`:Enum`/`:Variant`/`:Tuple`/record-поля) — ЕДИНЫЙ состав у владельца:** члены хранятся в дескрипторе типа (`EnumTypeData::members`/`VariantTypeData::members`/`TupleTypeData::elements`/форма record). Значение константы-члена (`EnumMemberData::value`/`VariantMemberData::value`) — ТОЛЬКО реестр; AST-значение — проекция. Статическая рефлексия (`enumeratornames`/`alternativenames`/`fields`) и LSP-каталог читают состав через аксессор владельца (`findMember`/`fieldsOf`/единый `sumMemberNamesOf`), а не из собственного перечня (R1/R49).
- **⚠ Отношение ПОДТИПА — единственный владелец `types/type_subtype.hpp` (`isSubtypeOf`):** его
  делегируют проверка наборов типов и граница типового параметра; вторая реализация подтипа запрещена (R1).
- **⚠ Capability политик доступа принадлежит `types`:** `types/access_policy.hpp` — единственный путь
  чтения (`isThreadSafeAccessPolicy`/`isSingleThreadAccessPolicy`); `semantic` имена политик не хардкодит.
- **⚠ Три уровня видимости — ЕДИНЫЙ источник `types/visibility.hpp`** (`TRUST_VISIBILITY_LEVELS`):
  enum, C++-ключевое слово и имя области; тот же тип — вариант наследования базы и доступ члена класса.
- **⚠ `:Array` vs `:Vector` — ВИД последовательностного контейнера в ТИПЕ (`SequenceContainerKind`):**
  `ArrayTypeData.kind` и `ArrayShapeTag.kind` входят в identity (`Array<T,[N]>` ≠ `Vector<T>`). `Array` —
  фиксированный C++ `std::array<Elem,N>` (N обязателен), `Vector` — динамический `std::vector<Elem>`.
  `isArrayType` = «последовательный контейнер» (оба), вид различает `isVectorType`; `abstractBuiltinOf`
  проецирует на `:Vector`/`:Array`. Кодоген печатает класс по ВИДУ, НЕ по `isConst()`. Литерал без типа
  (неконст) → Vector; `:Elem[N]`/`:Array(...)`/`:Array^` → Array; `std::vector<T>` → Vector. Рост
  (`push_back`/`resize`) объявлен только на `:Vector`, `:Array` — доступ/размер. `getOrCreateArrayType`
  требует размерность (пустой вектор — лишь для диагностируемого «незавершённого» случая); динамический
  контейнер создаётся ТОЛЬКО `getOrCreateVectorType`.
- **⚠ Явная форма `Vector<:Elem>`** (тип-аннотация в коде) резолвится в структурный `Vector<Elem>`
  через `getOrCreateVectorType` — особый случай в `semantic/type_resolver` (как `Str<:Elem>`), а не
  «not a template». Абстрактный `:Vector` без аргументов остаётся валидным (реализацию даёт builtin/vector.src).
  Фиксированный массив задаётся `:Elem[N]`/`:Array(...)`, а не `Array<:Elem>`.
- **⚠ Встроенный тип — предобъявление + отдельная реализация:** предрегистрация в реестре (`registry`),
  реализация — ОПРЕДЕЛЕНИЕ `=` (`::=` для встроенного имени запрещён), одна реализация на `TypeId`
  (`stdlib/core/builtin`). Provider-gate — в `pipeline` до HIR.
- **⚠ Встроенные рефлекторы (`name`/`_name_`) — реестр `types/reflect/reflect_builtin_x.hpp`:**
  единственный источник имён/вида аргументов/описаний (enum, LSP-каталог, `-Whelp-reflect`); рефлектор
  фактов не хранит — это проекция владельцев. Публичный umbrella — `types/reflect.hpp`.
- **⚠ Три константности не смешивать:** type-level `kConstFlag`, declaration `attr::ReadOnly` (→ `const`
  + запрет записи), became-const (flow-факт DA).
- **⚠ Низкоуровневый const pointee — отдельный identity-бит `kTypeKindPointeeConstFlag` (bit 26 TypeKind):**
  `const T*`/`const T&` входит в `TypeId`/`TypeKey` (как в C++), в отличие от top-level `kConstFlag`
  (qualifier-байт, identity не входит). Ставится на узел ссылки; `getPointeeType(QualType)` проецирует
  в const pointee и НЕ переносит top-level const УМНОГО вида (это константность привязки, §15.3 REFType.md).
  Второго представления pointee-const нет (R1).
- **`RuntimeSymbol`** — только не-типовые функции (X-macro); два имени — trust-код и C++-символ
  (`runtime_symbols.hpp`).
- **⚠ Допустимый источник инициализации тензора — ОДИН предикат `types/tensor_source.hpp::tensorSourceKindOf`**
  (`TensorSourceKind` Str/Dict/Range/Tensor/Other и `tensorSourceFactory`; `Range` -> `fromRange`): его используют И семантика
  (`checkAssignmentNarrowing`), И кодоген (`emitValueForTarget`/`ExprEmitter`) — второго пути решения
  «источник → тензор» нет (R1/R2). `types` выбран потому, что `semantic` и `transpiler` независимы, а оба
  зависят от `types`. `Str` — только `kStrings` (одиночный `:Char` источником тензора НЕ является).
- **⚠ «Тензороподобный тип» — ОДИН аксессор `TypeStore::isTensorLike`/`abstractTensorOf`** (конкретный
  `Tensor<Elem,shape>` ЛИБО абстрактный `:Tensor`/`:SparseTensor`; отображение на абстрактный builtin —
  `abstractTensorOf`). Вторые ручные проверки `isTensorType(c) || c == :Tensor || c == :SparseTensor`
  запрещены (R1/R2).
- **⚠ Обратные конверсии `Tensor→Str`/`Tensor→Dict` — ОДИН предикат `tensorReverseKindOf`** (тензор-источник +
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
  потребители не собирают `typeGroupOf(store().desugaredTypeId(...))` вручную (R2).
- **⚠ Ковариантность умных/сырых ссылок в ранге перегрузки:** `overloadConversionRank` для
  `shared<D>`→`shared<B>` и `ptr<D>`→`ptr<B>` при `isSubtypeOf(D,B)` даёт exact (единая проверка подтипа).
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
- **⚠ Зависимая ссылка (`RefType::kDependent`, маркер `&`) — нативный вид (Native-ось):** кодоген `T&`
  (общий с `kRef`); зависимость — analysis-only (не в identity типа); локальная/неэскейпящая
  (поле запрещено, параметр разрешён); короткий маркер `&` — только локальная зона (граница API —
  `@[reftype("dependent")]`).
- **⚠ C-строка — ПРОИЗВОДНЫЙ указатель `ptr<const Char>` / `ptr<const WChar>`:** `applyRefType(element, kPtr,
  pointeeConst=true)`, отдельного зарегистрированного типа нет (R1). Элементы строк — самостоятельные
  базовые типы `Char`/`Char8`/`Char16`/`Char32`/`WChar` (C++ `char`/`char8_t`/`char16_t`/`char32_t`/`wchar_t`),
  не алиасы Int8/Int32. Все символьные типы — ОДНА группа `kChars`, все строковые — ОДНА группа
  `kStrings` (`Str<Elem>`: структурный инстанс абстрактного builtin `:Str`; `Data` — код семейства
  элемента; у незамещённого `Str<T>` в сигнатуре шаблона `Data = 0` — не семейство);
  `StrChar`…`StrTChar` — seed-имена инстансов, `TChar`/`StrTChar` — предобъявление (C++-проекцию
  задаёт программа); `SysChar`/`StrSysChar` — builtin-алиасы `WChar`/`StrWChar`. Категория обеих групп — `Strings` (символ — не число, арифметика только через явное
  преобразование), `Data` — код семейства (1=Char, 2=Char8, 3=Char16, 4=Char32, 5=WChar, 6=TChar), а НЕ
  ширина. Ширина символа — целевой факт `TargetContract::charWidthOf`
  (в `types` не хранится; `wchar_t` — по целевому triple). `c_str()/data()` — const
  `@[dependent]`-методы (view в буфер строки). **⚠ `length` — ВТОРОЕ ИМЯ `size` у ВСЕХ строковых
  семейств** (`.src`-реализация объявляет его с той же нативной привязкой `%size`; отдельного C++-вызова нет). **⚠ `TypeClass` — явный факт жизненного цикла:** строки
  (и Rational/BigInteger/Dict) — `kNonTrivial`, а НЕ `kTrivial`; класс НЕ выводится из `Data`
  (`type_state.hpp::makeBuiltinTypeKind` — единый канонический kind builtin, включая `BuiltinFlag`/class).

## Decisions

- **Алиас — привязка ИМЕНИ, не свойство типа:** alias-метаданные живут в объявлении/analysis-таблицах;
  в рантайме алиасов нет. Пользовательский `::=` — новый номинальный `TypeId`, `::-` — второе имя.
- **Единая точка C++-идентичности сигнатур — `FunctionIdentity`** (AST-независима, `types/func`).
- **Native-контракт:** C++-делегация — только native free C-linkage single-signature; имена не манглируются.

## Relations

- `semantic` (писатель зон), `transpiler` (C++-рендеринг и порт целевых фактов), `runtime`
  (`type_state.hpp` — единственное определение `TypeId`/`QualType`), `symbols` (binder-контекст),
  `target` (C++-факты), `analysis` (режимы/классификация проверок).
