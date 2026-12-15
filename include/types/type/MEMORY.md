# MEMORY.md

> scope: include/types/type
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Идентичность/данные типа: модель `TypeData` (payload/kind/key/descriptor), `Group`, `RefType`, `MethodKey`,
`StorageKey`/site-visibility и обход type-полей. Документы модели — `TYPE.md`, `CONST.md`, `REFType.md`.

## Facts and invariants

- **⚠ Таблица `RefType × операция` — `ref_operation.hpp` (R64):** полная X-macro
  (`TRUST_REF_OPERATION_TABLE`, ячейка `{allowed, diagnostic, lowering}`), `refOperationRule` даёт FAULT при
  отсутствии ячейки; `refConversionRule` (`ref_conversion.hpp`) — единственный вход разрешения ref-конверсии
  в позиции (assign/init/return/поле/элемент и viability аргумента в `overloadConversionRank`).
  **Контракт ячеек:** запрещённая ячейка несёт диагностический ключ (`kNone` — только у разрешённых);
  `kNotApplicable` — операция не относится к виду (предикат `kInitTracking` / extension point `kExpiredCatch`);
  `errorIdOf(kNotApplicable)` — `FAULT` (вызывать нельзя без проверки `allowed`). Lowering адреса —
  `kMakeWeak`/`kMakeDependent`, материализуется анализатором в `RefMakeExpr::m_lowering`. Второй перечень
  допустимых видов/операций у потребителей запрещён.

- **⚠ `TypeClass` — явный lifecycle-факт встроенного типа, НЕ производное от `Data`:** канонический
  `TypeKind` собирается `runtime/trust/type_state.hpp::makeBuiltinTypeKind`; строки/Rational/BigInteger/Dict/
  access-обёртки — `NonTrivial`, `Char*`/числа/Bool/Complex32/64 — `Trivial`.
- **⚠ `MethodKey` — имя-форма метода, НЕ полная идентичность:** `name` + `isConst`/`isStatic`; trust-spelling
  (`count^`, `ns::Class::st`) разбирается ОДИН раз на границе (`methodKeyFromSpelling`), в хранении/поиске
  флаги из строки не извлекаются. Полная идентичность = owner TypeId × MethodKey × `FunctionIdentity`.
  Нативность — свойство ЗАПИСИ `MethodInfo::isNative`, а не ключ. `methodKeyFromSpelling` ОТВЕРГАЕТ `%`
  (EXPECT): имя метода trust-only. Ведущий dot-сигил экземплярного члена (`.size`/`.data^`) в
  `methodKeyFromSpelling` срезается (`stripMemberDotSigil`) — ключ/поиск метода не содержат точки.
- **⚠ C++-представление вида ссылки — ОДИН источник (`ref_type.hpp`):** `CppTypeRenderer` и
  `TypeNameResolver::wrapRefKind` строят обёртку/суффикс только там.
- **⚠ Обход type-полей `TypeData` исчерпывающий:** `type_traversal.hpp` — `std::visit`; новый вариант не
  компилируется без type-полей; не-типовые поля в обход не входят. Это — ЕДИНСТВЕННЫЙ исчерпывающий обход
  существующего `TypeData`; потребители не пишут собственных «ручных» traversals. Сборка типа заново
  (подстановка, `substituteTypeParamsImpl`) следует тому же принципу `std::visit`+`static_assert`.
- **⚠ RefType — X-macro единый источник** (enum + имена/сиглы/строки): `&!`=unique, `&*`=shared, `&?`=weak,
  `&`=dependent; ось `ptr`/`ref`/`rref`/`ptrptr` — только явный `@[reftype@]`. Над АЛИАСОМ ref-вид — составной узел `getOrCreateRefType`;
  C++-имя pointee «как написано».
- **⚠ Вложенная цепочка ref-видов:** `:SS ::- :@[reftype("shared")@] S` над уже-ссылочным `S` строит
  вложенный узел только в аннотации ТИПА (`applyDeclaredRefKind` `nestOnRef=true`); квалификатор
  объявления/маркер переменной (`&* x : S`) сверяет вид (`reference kind mismatch`/`-Wref-kind-dup`).
- **⚠ Value-wrap вложенного pointee — ЕДИНЫЙ предикат `isRefValueWrapConversion` (`ref_conversion.hpp`):**
  `from == pointee(to)` (даже когда `from` сам ссылочный) — `kWrapFromValue` вида `to`, а не ref→ref:
  `shared<shared<T>> := s`, `shared<weak<T>> := w`, `unique<shared<T>> := s`; тот же предикат читает
  кодоген (`needsSharedWrap`). `weak<weak<T>> := w` — `kWeakFromValue` (weak только через `&?`);
  источник `unique` не копируется (`shared<unique<T>> := u` — `kOwnershipMismatch`, `unique<unique<T>> := u` — `kCopyUnique`).
- **⚠ Pointee-const — свойство УЗЛА ссылки, отдельный бит identity:** `kTypeKindPointeeConstFlag` (bit 26)
  означает «pointee этой ссылки низкоуровнево const» (`const T*`). Он входит в `TypeKind`/`TypeKey`
  (identity), НЕ путать с `kConstFlag` (qualifier, top-level). `getPointeeType(TypeId)` снимает бит с
  pointee-identity; `getPointeeType(QualType)` проецирует его в `const` и не переносит top-level const
  умного вида (константность привязки; §15.3 REFType.md).
- **⚠ deleter — часть типа только для `unique`:** `@[deleter(D)@]`; у `unique` D входит в ТИП, у `shared` D
  СТИРАЕТСЯ и применяется кодогеном при `adopt`.
- **⚠ Двухосевая модель:** ось ВЛАДЕНИЯ (value/shared/weak/unique) × ось ДОСТУПА (сырой `&`/`*` vs охраняемый
  `kLocker`). `kLocker` — только у reference-wrapper (`lock()`); многоуровневая ссылочность валидна,
  пересечение уровней в одном операторе запрещено.
- **⚠ Типы полей/элементов — `QualType`:** форма record СОХРАНЯЕТ `const` объявленного поля; для
  `TupleTypeData::elements` состояние нормализуется к identity — в `TypeKey` входит только `getTypeId()`.
  Чтение формы — `RecordTypeAccess` внутри `types` и аксессоры `TypeStore` снаружи.
- **⚠ Проекции TypeKind — ОДИН путь (`typeGroupOf`/`typeDataOf`/`typeRefOf`/`typeClassOf`/
  `typeSizeUnitOf`, `refAxisOf`):** overload-ы принимают `TypeKind`, `TypeId`, `QualType`; двухшаговое
  `typeGroupOf(getTypeKind(x))` запрещено. Канонизация — отдельно (`desugaredTypeId`). Потребитель с
  read-model берёт группу `groupOf`, а не `typeGroupOf(store().desugaredTypeId(...))` (R2).
- **⚠ Ref-фасад — единые именованные операции (R2):** `isReferenceType(TypeId)` (вид ссылки из TypeKind,
  покрывает fast-path и составной узел), `pointeeOf(QualType)→optional` (nullopt для не-ссылки/kMptr;
  const проецируется), `baseIdentityOf(TypeId)` (identity без ref-битов/pointee-const — общий для
  `getPointeeType` и `cppFactsKeyOf`). `getPointeeType` — низкоуровневая проекция (возвращает сам тип
  для не-ссылки), не предикат. `isBoolType` — единый предикат Bool. Вторых написаний нет.
- **⚠ Представление `TypeId` (byte-aligned):** `registry_index` — биты 0–23, qualifier-байт — 24–31.
  `setFlag/clearFlag/testFlag(TypeId)` — ТОЛЬКО тесты; production мутирует состояние ЧЕРЕЗ `QualType`.
- **⚠ `TypeId`/`QualType` физически определены в `runtime/trust/type_state.hpp`** — единственное определение
  для компилятора и рантайма (`types/type_id.hpp` — только `makeTypeId` с EXPECT и `isTrustedType`).
- **⚠ `Group` (общий контракт представления с рантаймом):** `kAuto` = 0 — sentinel «тип не выведен»; `kAny` —
  ОТДЕЛЬНАЯ группа; `kTypeSets` — набор допустимых типов; `kRequirements` — требование к членам.
  Перечень групп — ОДИН перечень в `runtime/trust/type_state.hpp` (X-macro локален для заголовка); сдвиг
  кодов запрещён (только дописывание В КОНЕЦ). Классификация групп — единственный владелец `group.hpp`
  (`categoryMaskOf`/`traitsOf`, `isNumericGroup` и др.); потребители наборы групп не перечисляют.
- **⚠ Требование к членам (`RequirementTypeData`): ВИД члена входит в identity.** Поле (`kField`) и метод
  (`kMethod`) — разные сущности утиного сравнения; CV/static-флаги метода тоже входят в identity. Типы
  членов лежат в ТЕГЕ identity, а НЕ в `TypeKey::children`; `forEachTypeChild` для требования пуст.
  C++-имени у требования нет (в C++ уходит только `requires(...)`).

- **⚠ Набор типов (`TypeSetTypeData`): `conjuncts` ветки — ФАКТ identity** (`TypeSetShapeTag.branchConjunctCounts`):
  группа-конъюнкция `op (X, Y, …)` даёт ОДНУ ветку с `conjuncts`; порядок членов группы КАНОНИЗИРУЕТСЯ
  (AND коммутативна) — `(:A,:B)` == `(:B,:A)`, а `<~(:A,:B)>` ≠ `<~(:A)>`. Члены-конъюнкты входят в
  `TypeKey::children` (после root, до exclusions) и обходятся `type_traversal`.

## Relations

- `types/registry` (интернирование и дескрипторы), `types/func` (идентичность сигнатур),
  `transpiler/type` (рендер C++-имени), `runtime` (определение контракта представления `TypeId`).
