# Модель ссылок: архитектура и сравнение подходов

Документ описывает модель ссылочных типов в Trust: кодирование вида ссылки в `TypeId`/`TypeKind`,
причины выбора, ограничения и сравнение с C/C++ и другими языками. Разделы §7–§11 описывают модель
управления памятью на уровне операций: назначение и причины выбора, классы операций, виды/параметры/
контракты, единую грамматику поверх стандартных типов C++ и ограничения. Связанные источники:
`types/MEMORY.md` (битовая структура `TypeKind`), `types/type/TYPE.md` (формат таблицы `RefType`),
`types/type_id.hpp`, `types/type_system.hpp` (`RefTypeData`), `semantic/MEMORY.md`,
`attrs/attr_builtin.hpp` (атрибут `reftype`).

---

## 1. Постановка

Ссылка - способ доступа к объекту, находящемуся в другом месте памяти. В Trust модель ссылок
строится вокруг **одного признака ссылки на объявление** (`RefType`, плоский enum в `TypeKind`).
Возможные виды:

| Значение | Имя | Семантика |
|----------|-----|-----------|
| 0 | — | вида ссылки нет (тип-значение) |
| 1 | `kShared` | совместное владение |
| 2 | `kWeak` | слабая (не владеющая) ссылка |
| 3 | `kUnique` | исключительное владение (мнемоника/кодоген: `unique` → `std::unique_ptr<T>` (с deleter'ом — `std::unique_ptr<T,D>`); см. §9.1/§15.4) |
| 4 | `kPtr` | сырой указатель (`*`) — совместимость с C++ |
| 5 | `kMptr` | указатель на член (`::*`), `MemberPointerTypeData` |
| 6 | `kRef` | ссылка (`&`) — совместимость с C++ |
| 7 | `kRref` | rvalue-ссылка (`&&`) — совместимость с C++ |

**Отсутствие вида ссылки (`0`) — не значение перечисления:** у типа-значения вида ссылки нет.
Двойной указатель `T**` — композиция `ptr<ptr<T>>` (вложенный ссылочный тип), охранник доступа —
библиотечный `trust::Locker<T>` (ось guarded-контракта `shared`/`weak`, не вид ссылки).

**Зависимость (`@[dependent@]`) — свойство, а НЕ вид ссылки ([fact.owner]/[representation.versioned-with-compiler]).** «Зависимое представление»
(производное представление/borrow) — это аннотация `@[dependent@]` на ссылке/объекте/методе; без
аннотации ничего не отслеживается. Маркер `&` создаёт обычную ссылку `T&` (`kRef`, C++ `T&`).

**Двухосевая модель.** `RefType` смешивает две независимые оси: **владение временем жизни**
(`shared`/`weak`/`unique`) и **доступ к объекту** (сырой `&`/`*` против охраняемого). Охраняемый
доступ задаётся осями контракта (`RefAccessMode::kGuarded` / `RefGuardKind::kLocker`), а не видом
ссылки; его носитель — библиотечный `trust::Locker<T>` (результат `lock()/lock_const()`). Сырые ссылки
(`ptr`/`ref`/`rref`) и эксклюзивное владение локера **не имеют** — это другая идеология (прямой
доступ без guard). Null-безопасность — отдельная ось (контракт типа), а не guard-объект.

**Центральное правило:** один признак ссылки на объявление. Это **осознанное решение** для
упрощения понимания системы ссылочных типов (а не следствие 4-битного поля). Читатель и
компилятор всегда видят ровно один признак, без «лесенок» `ref<ref<ref<T>>>` в одной строке.
Вложенные модели выражаются **цепочкой отдельных ссылочных типов** (каждый уровень - отдельно
объявленный тип).

---

## 2. Кодирование

`RefType` - 4 бита (биты 16–19) в `TypeKind` (uint32). Значения 1–7 заняты видами (`kShared`..`kRref`),
`0` — отсутствие вида ссылки (тип-значение), 8–15 недопустимы (fail-closed: `typeRefOf` — `FAULT`).
Значения enum `RefType` — контракт представления (`runtime/trust/type_state.hpp`),
мнемонические имена — `types/typekind.hpp`.
Хелперы: `typeRefOf` (`std::optional<RefType>`)/`withRefType` (`types/typekind.hpp`), строковые имена
`refTypeName`/`refTypeFromString` (для атрибута `@[reftype("...")@]` и диагностики).

Применение признака к типу:

- **Fast-path (первая ссылка).** Первая ссылка на тип **без признака** (вид отсутствует) кодируется
  **битом**: `withRefType(type, kind)` - дёшево, без обращения к реестру. Например
  `@[reftype("ptr")@] :Int32` → `TypeKind{Group=Integers, Data=32, RefType=kPtr}`.
- **Вложенность (ссылка на ссылочный тип).** Если базовый тип уже несёт признак (например нужно
  `shared<ptr<Int32>>`), создаётся **составной узел** реестра `RefTypeData{pointeeType}` через
  `TypeSystem::getOrCreateRefType(kind, pointee)`. Вид несёт сам `TypeKind` узла
  (`Group::kReftype`, `RefType=kind`), `pointeeType` - тип, на который ссылается узел.

Узел интернируется структурно через `TypeKey{kind, children}` (аналогично
`MemberPointerTypeData`/`ArrayTypeData`/`FunctionTypeData`), поэтому одинаковый
`(вид, pointee)` даёт один `TypeId`, а `ptr<Int32>` ≠ `shared<Int32>` ≠ `Int32`.

### Источник признака: атрибут `@[reftype("...")@]`

Вид ссылки задаётся атрибутом `@[reftype(<имя>)@]` **перед переменной/типом**. Имя - одно из
мнемонических: `shared/weak/unique/ptr/mptr/ref/rref`. Неизвестное имя
или отсутствие параметра - **диагностика ошибки** (без тихого fallback).

**Форма записи.** Параметры атрибутов хранятся как текст, поэтому имя вида можно указывать
**без кавычек** (`@[reftype(ptr)@]` - рекомендуется, как `#[repr(C)]`/`@safe` в других языках)
или **в строке** (`@[reftype("ptr")@]`) - обе формы эквивалентны. Каноническое закрытие атрибута —
`@]`; форма `@[name@]` диагностируется `-Wsigil` (см. `docs/content/ru/docs/syntax/concept.md`).
Битовая раскладка `TypeKind`, где хранится `RefType` (биты 16–19), - в разделе «Битовая структура
TypeKind» документа `TYPE.md`.

---

## 3. Как это сделано в других языках

### C / C++

- Синтаксические формы - **разные типы**: `T`, `T*`, `T&`, `T&&`, `T::*` - отдельные категории.
- Владение **ортогонально** синтаксису и выражается обёртками: `shared_ptr<T>`, `unique_ptr<T>`,
  `weak_ptr<T>`, `optional<T*>`.
- Вложение/совмещение - через композицию обёрток (`shared_ptr<T*>`): ось владения и ось
  «указателя» комбинируются. На практике в крупных проектах «shared-владение указателем»
  реализуется обёртками с custom deleter (`std::shared_ptr<FILE>(f, &fclose)`), type-erased
  `shared_ptr<void>`, интрузивным счётчиком (Qt `QSharedDataPointer`, OpenCV `cv::Ptr`,
  Chromium `scoped_refptr`), полиморфным `shared_ptr<Base>`.

### Rust

- `&T`/`&mut T` (заимствование) и `*const T`/`*mut T` (сырые указатели) - синтаксические
  категории; владение - `Box<T>`, `Rc<T>`/`Arc<T>`, `Weak<T>`.
- `&T` и `T` - **разные типы**; гарантии (эксклюзивность/алиасинг) даёт dependent-checker.

### Go / C# / D

- Указатели/ссылки - синтаксическая категория типа (`*T`, `ref`); владение-модель отдельно
  либо отсутствует.

### Вывод

Общий паттерн языков - **синтаксическая форма и владение разделены**. Trust сознательно
упрощает до **одного плоского признака** + **цепочек отдельных ссылочных типов** для
вложенности. Это даёт ясность («один маркер на тип») ценой отказа от совмещения осей в одном
объявлении.


---

## 4. Безопасность

Прямые операции с **сырыми** C++-видами (`ptr/ref/rref/mptr`) в Trust **запрещены** по
вопросам безопасности. Сырые виды применяются **только** через атрибут `@[reftype("...")@]`.
Символические **маркеры** (`&!`/`&*`/`&?` — умные виды; `&` — обычная ссылка `T&`) и **операторы** (`&` —
address-of/borrow, `*` — разыменование, `:=:` — move/swap) дают безопасные виды
(`shared/weak/unique` и ссылку `T&`); сырые виды достижимы только явно. Смысл `&`
определяется **позицией**: маркер — перед типом/переменной в объявлении, оператор — в выражении (§15).
Зависимое представление (проверка инвалидации) задаётся только аннотацией `@[dependent@]`.

---

## 5. Ограничения (что нельзя)

1. Нельзя в **одном** объявлении сделать ссылку на ссылку на ссылку - признак ссылки один.
2. Признак ссылки - только один на тип-объявление.
3. «Совмещённое владение» в C++-смысле (`shared_ptr<T*>`) в одном объявлении **не выражается** -
   только цепочкой отдельных ссылочных типов: `:S ::- :@[reftype("shared")@] Int32;` (`shared<Int32>`),
   `:SS ::- :@[reftype("shared")@] S;` (`shared<shared<Int32>>`). Вложенность строит аннотация
   ТИПА над ссылочным базой; маркер/квалификатор объявления сверяет вид (`reference kind mismatch`),
   а не создаёт уровень. `mptr` (`T C::*`) с ref-видами не комбинируется.
4. **Предопределённые уровни-сокращения:** `kPtr` (`T*`, 1 уровень) задаётся только явным
   `@[reftype("ptr")@]`; двойной указатель `T**` — композиция `ptr<ptr<T>>`
   (`:P ::- :@[reftype("ptr")@] T; :PP ::- :@[reftype("ptr")@] P;`). Произвольная/более глубокая вложенность
   (`T***`, `shared<ptr<T>>`) — цепочкой отдельных ссылочных типов.

### Nullability (без отдельного бита)

«Может быть пусто» **не требует отдельного бит-признака**:

- Сырые указатели (`kPtr`, в т.ч. вложенный `ptr<ptr<T>>`) и smart-виды (`kShared/kWeak/kUnique`) nullable «из
  коробки» - это врождённое свойство вида, а не отдельная ось.
- Когда нужен «нет значения» у не-ссылочного типа - это **тип-обёртка** в реестре
  (`optional<Int32>`, `optional<ptr<T>>`), как `std::optional`/`Maybe<T>`, а не квалификатор.

---

## 6. Реализовано

- `RefType` (плоский, 7 видов: `kShared`..`kRref`; `0` — отсутствие вида) — значение enum в контракте представления
  (`runtime/trust/type_state.hpp`); мнемоника — `refTypeName`/`refTypeFromString` (`types/typekind.hpp`, X-macro `TRUST_REF_TYPE_TYPES`).
- `withRefType`/`typeRefOf` (`std::optional<RefType>`; fast-path бит); `replaceKind(TypeId, TypeKind)` (`types/type_id.hpp`) —
  перенос вида с сохранением низких 32 бит raw (registry_index + qualifier-байт).
- **Классификаторы вида (единый источник):** ось владения `RefOwnership` и группировка `RefAxis` —
  одна X-macro-таблица `TRUST_REF_OWNERSHIP_TABLE` (`typekind.hpp`), проекция `RefType → RefOwnership` —
  `TRUST_REF_TYPE_OWNERSHIPS`; `refOwnershipOf`/`refAxisOf`/`isSmartRefKind`/`isViewRefKind`,
  `refKindCompatible` — производные одной таблицы. Все виды
  `RefType` реализованы. Зависимость — свойство (`@[dependent@]`/`kCapBorrow`), не вид.
  Операции типа-значения (вида нет) — строка value единой таблицы `refOperationRule(std::nullopt, op)`.
- **C++-имя и рантайм-заголовки ссылки:** построение обёртки — единый `types/type/ref_type.hpp`
  (`refTypeCppName(kind, pointee, templateCpp[, deleter])`) + единый `renderCppRefWrapper`
  (`transpiler/type/cpp_type_renderer.hpp` — композиция kind/deleter/guarded-осей; ему делегируют
  `CppTypeRenderer` и `TypeNameResolver::wrapRefKind`); C++-имя шаблона и include — целевые факты
  `target` (`builtinRefCppSeed`/`TypeCppFacts::refCppTemplateOf`/`refIncludesOf`, [target.facts-owner]), в языковой модели
  строк C++-имён нет. **Guarded-ссылки используют реальные типы
  реестра** (обёртка `trust::AccessShared` + политика `RefTypeData::accessPolicyType`) и композируются в
  `renderCppRefWrapper` (`AccessShared<T,Policy>` / `Weak<AccessShared<T,Policy>>`); строки C++-имён
  через API не передаются.
- `RefTypeData{pointeeType, deleterType, accessPolicyType, implType}` + `TypeDataKind::kRefType` + `TypeSystem::getOrCreateRefType`
  (`types/type_system.hpp`, `types/registry.cpp`), группа `Group::kReftype`. `deleterType` (unique) и
  `accessPolicyType` (shared/weak) — ЧАСТЬ типа (входят в `TypeKey.children`): `unique<T,D1> != unique<T,D2>`,
  `shared<T,P1> != shared<T,P2>`; при них вид ВСЕГДА структурный узел (fast-path бит не применяется).
- Атрибут `@[reftype("...")@]` (`attr::Reftype`, `attrs/attr_builtin.hpp`, `attr_builtin.cpp`).
- **Атрибут `@[deleter(D)@]`** (`attr::Deleter`): deleter внешнего ресурса, ровно один аргумент - имя
  deleter-типа (встроенный `Group::kDeleterPolicy`: `FreeDeleter`, `FileDeleter`; либо нативный класс).
  Допустим только на владеющих видах `unique`/`shared`; для `unique` `D` входит в ТИП
  (`RefTypeData::deleterType`, `unique<T,D1> != unique<T,D2>`), для `shared` стирается.
  Валидация и применение - `NameResolutionPass::applyRefAttrs`; встроенные deleter'ы -
  `stdlib/resource.hpp` (`Group::kDeleterPolicy`, `isDeleterPolicyType`).
- Трансляция в `NameResolutionPass::analyzeVarDecl`: fast-path бит / узел для вложенности,
  диагностика неизвестного вида (`semantic/core/name_resolution.cpp`).
- Кодогенерация C++-имени: `CppTypeRenderer` эмитит `T*`/`T&`/`T&&` (вложенный `ptr<ptr<T>>` — `T**`),
  `std::shared_ptr<T>` (kShared)/`std::weak_ptr<T>` (kWeak)/`std::unique_ptr<T>`
  (kUnique без deleter) или `std::unique_ptr<T, D>` при deleter; guarded — `AccessShared`/`trust::Weak<...>`,
  `MemberType Class::*` (mptr) и рекурсивно для вложенных
  `RefTypeData`-узлов; `CppTranspiler::collectTypeIncludes` добавляет `@stdlib/trusted-cpp.hpp`
  для shared/weak/unique и рекурсивно обходит детей `RefTypeData` (pointee + deleter,
  напр. `@stdlib/resource.hpp`) (`types/registry.cpp`,
  `transpiler/type/type_name_resolver.cpp`). Создание ресурса с deleter - `trust::unique_adopt<T, D>(handle, D{})` /
  `trust::shared_adopt<T>(handle, D{})` (`decl_emit.cpp`). Человекочитаемое представление типа для диагностики/hover -
  `TypePrinter::typeNameOf`: ссылочные виды показываются с видом (`shared<Int32>`,
  `unique<Int32, FileDeleter>`, `ptr<Int32>`), а не только базовым типом.
- **C-строка** — указатель на элемент строки: `@[reftype(ptr)@] Char^` → `const char*`,
  `@[reftype(ptr)@] WChar^` → `const wchar_t*` (единое представление через `applyRefType(..., kPtr,
  pointeeConst=true)`; отдельного зарегистрированного типа нет). Результат `std::string/std::wstring.c_str()/data()`
  — const-метод с контрактом `@[dependent@]`: указатель — производное представление буфера строки.
- **Методы типов**: реестр нативных методов на встроенных типах в `TypeSystem`
  (`TypeDescriptor::methods` - `std::map<std::string, TypeId>` имя → функциональный тип,
  `addMethod`/`findMethod`); метод и функция - одно и то же (сигнатура = `FunctionTypeData`);
  нативность метода — свойство записи `MethodInfo::isNative`, а не `%` в имени; при генерации вставляется C++-имя члена;
  поиск ОДНОСТОРОННИЙ (обычное имя `c_str` находит и нативный метод; отдельной `%`-формы имени нет). `addMethod` обеспечивает инвариант «одна форма имени» (вторая форма/точный дубль -
  EXPECT). Семантика проверяет наличие метода, число аргументов и тип возврата ДО генерации
  (`NameResolutionPass::handleMethodCall`).
- **Смена вида владения:** явные операции `to_shared(u)` (promote, `unique→shared`) и
  `to_unique(s)` (demote, `shared→unique`) — интринсики `types/intrinsics.hpp`; допустимость из
  таблицы `RefOperation` (`kPromote`/`kDemote`), неявные конверсии между осями запрещены; для
  синхронизированных ссылок конверсия — диагностика.
- **Пользовательская аллокация `shared`:** утилита `allocate_shared(a, value)` (модуль `mem_alloc`,
  явная загрузка; runtime-фабрика `std::allocate_shared<V>(a, value)`; у `AccessShared` — `from_emplace_with_alloc`).
- Тесты: `test/unit/types/reftype_test.cpp`, `test/unit/types/type_method_test.cpp`,
  `test/unit/types/ref_operation_test.cpp` (полнота матрицы 8 x операции), `ref_conversion_test.cpp`,
  `ref_modifiers_test.cpp`, `reference_contract_test.cpp` (единый контракт ссылки),
  `ref_type_names_test.cpp`, `test/unit/runtime/trusted_cpp_helpers_test.cpp`,
  `trusted_cpp_sync_covariance_test.cpp`, `intrusive_ptr_test.cpp`,
  `test/unit/target/ref_cpp_facts_test.cpp`,
  `test/unit/transpiler/type_name_render_test.cpp`; lit-матрица lowering —
  `test/lit/pipeline/e2e/reference/ref_operation_matrix.src`.
- **Единый контракт ссылки (`types/type/reference_contract.hpp`, [fact.owner]/[fact.single-derivation]/[reference.operation-contract]):** `ReferenceContract`
  описывает поведение ссылочного типа осями `ownership / access / guard / capabilities`;
  `borrow` — ортогональная capability (применима к ссылке `dependent` ИЛИ классу `@[dependent@]`), а не
  вид владения; ось `access` — режим доступа (`none`/`guarded`), конкретный механизм guarded-ссылки
  задают модификаторы `RefTypeData` (`policy`/`impl`). Встроенные `RefType` проецируются в контракт,
  capability читаются из таблицы `RefType × RefOperation` (второго перечня свойств нет; `kCapInitTracking`
  — проекция `kInitTracking`). Импортируемые
  шаблоны объявляют контракт в `.src` атрибутом `@[ref_contract(<ownership>[, <access>[, <guard>]])@]` (факт
  `TypeAnnotationFacts::refContractOf`, наследование через `templateOf`/базы, разрешение —
  `types/registry/reference_contract_of.hpp`, единый аксессор `resolveReferenceContract`); на контракте
  работают сильные циклы (`RefCycleHook`: `IntrusivePtr` — `EdgeKind::Intrusive`), DA (`kCapInitTracking`),
  классификация view/borrow (`dependent_type.hpp`/`DependentFlowPass`), представимость/const
  (`representation_checks.cpp`), конверсии (`ref_conversion.hpp`/`type_subtype.hpp`).

### Символический синтаксис ссылок (реализовано)

Помимо атрибута `@[reftype("...")@]` ссылочные типы задаются символическими **маркерами/операторами**
(НЕ «сиглы» - сигл это первый символ ИМЕНИ, ссылка частью имени не является). **Позиция определяет
смысл** (см. `include/syntax/grammar/SYNTAX.md` «Ссылочные типы»):

- **Слева от `:=`/`=` - вид ссылки задаётся РОВНО В ОДНОЙ из двух позиций** (умные ссылки
  shared/unique/weak):
  - **у ТИПА** (каноническая): `x : &*Int32` (маркер) ИЛИ `x : @[reftype("shared")@] Int32`
    (атрибут);
  - **у ПЕРЕМЕННОЙ** (сокращённая), только при ОПУЩЕННОМ типе (авто-вывод pointee из
    инициализатора): `&* x := 5`;
  - `&* x : Int32` (вид у переменной, но у явного типа вида нет) - ошибка;
  - один и тот же вид в ОБЕИХ позициях (`&* x : &* Int32`, `&* y : @[reftype("shared")@] Int32`,
    нотация не важна) - предупреждение `-Wref-kind-dup` (default Warning): квалификатор у переменной
    лишний;
  - РАЗНЫЕ виды в позициях (`&* x : &! Int32`) - ошибка `reference kind mismatch`.
  - Композиция в ОДНОМ объявлении: `x : &* &* Int32` = `shared<shared<Int32>>` (стек маркеров,
    внешний вид левее).
  Терм `ptr lval` (`&!`/`&*`/`&?` → OPERATOR_PTR) разворачивается в
  `TermToAstConverter::visit_CREATE_NAME`: имя берётся из lval, маркер превращается в атрибут
  `@[reftype("...")@]` на объявлении (вид ссылки - часть ТИПА, маркер задаёт его у переменной);
  дальше работают стандартные `applyRefAttrs` (семантика; повторное применение при совпавшем виде
  идемпотентно) и reftype-ветка `DeclEmitter` (кодоген).
  Кодогенерация: shared/unique - единые фабрики по типу-владельцу `trust::ref_from_value<Owner>(init)`
  (in-place — `ref_from_emplace<Owner>`/`ref_from_emplace_as<Owner, Actual>`; `Owner` — C++-имя владельца
  из целевых фактов), weak - `std::weak_ptr<PoT>(c_x)` от `&? x`, adopt с deleter'ом - `unique_adopt`/
  `shared_adopt`; для авто-вывода pointee берётся из выведенного типа (getPointeeType).
- **Справа/в выражении**:
  - `&? expr` — слабая ссылка (`weak`) из `shared` (единственный способ создать weak):
    `&? shared_var` → `weak`-наблюдатель; для не-shared операнда — ошибка.
  - `& expr` — обычная ссылка `T&` (`ref`, C++ `T&`): `& value` / `& ref` / `& shared` / `& weak` /
    `& unique` → `ref<...>` (в т.ч. `& shared_var` даёт `ref<shared<T>>` — заём хендла, НЕ weak;
    `& unique` — `std::unique_ptr<T>&`). `*` на ссылке не применяется (как в C++).
    Зависимое представление — только при аннотации `@[dependent@]` (потоковая инвалидация).
    Типизация - `ExprTyper` (case `RefMakeExpr`), тип результата сохраняется в
    `RefMakeExpr::m_resultType` (транспилятору локальные символы недоступны); кодоген - эмиссия
    `std::weak_ptr<...>(c_x)` для `&?` (`ExprEmitter::visit_RefMakeExpr`), операнд как есть для `&`.
  - `* expr` - снять ОДИН уровень ссылки операнда. Для `shared` - доступ к ДАННЫМ `*(trust::lock(ref))`
    (под защитой; lock() бросает на истёкшей ссылке); для `weak` - UPGRADE во владеющую `shared`
    (`trust::weak_upgrade(w)` — для `std::weak_ptr` это `w.lock()`, тот же объект, пусто на истёкшей;
    данные получаются вторым `*`: `**weak`); для unique/ptr - `trust::checked_deref(u.get())` /
    `trust::checked_deref(p)` (БЕЗ UB на nullptr: `trust::checked_deref` бросает `std::runtime_error` на нулевом указателе). `*` от value - ошибка. **Цепочка ref-видов:** для
    `ref<shared<T>>`/`ref<weak<T>>`/`ref<unique<T>>`/`ref<ptr<T>>` `*` снимает внешний `ref` и
    разыменовывает ВНУТРЕННИЙ вид по его правилу (shared → lock/`trust::lock`, weak → upgrade,
    unique/ptr → `checked_deref`), без копирования хендла; результат — pointee внутреннего вида
    (const-цель умного вида сохраняется); `*` от `ref<T>` (pointee — не ссылочный вид) по-прежнему ошибка.
    Вид операнда (m_opRefKind) и lowering (TakeLowering) ставит семантика в `RefTakeExpr`, кодоген -
    `ExprEmitter::visit_RefTakeExpr`. Исключение: присваивание `weak` напрямую в `shared` (без `*w`) -
    ошибка (скрытый upgrade): нужен явный `*w`.
  - `a :=: b` - swap (интринсик `std::swap`), возвращает `&a`; типы должны быть совместимы
    (не обязательно ссылки). `var :=: _` → `std::move(var)` (перемещение в discard). Грамматика
    `assign_seq: assign_items SWAP assign_items`, узел `Binary(AssignOp)` с текстом `:=:`
    (term_to_ast `visit_SWAP`), семантика - `typeBinaryResult` (`utils::isSwapOp`), кодоген -
    `ExprEmitter::emitBinaryOpRaw`.
- **Контракт value-vs-reference** (`ExprTyper::checkAssignmentNarrowing` + `typeBinaryResult`):
  копирование ссылки в значение - ошибка + fixit `*<name>`; weak из unique - ошибка (ось
  владения); арифметика/сравнение над ссылками - ошибка (нет ссылочной арифметики) + fixit
  `*<name>`; swap - ошибка при несовместимых типах.



---

## 7. Модель управления памятью: назначение и причины выбора

**Назначение.** Модель обеспечивает автоматическое управление временем жизни объектов **без сборщика
мусора**: владение выражается *типом* ссылки, освобождение — детерминированным RAII, а безопасность
(отсутствие висячих ссылок, гонок данных и утечек от циклов) — статически и контрактно. Модель
описывается на уровне **операций над ссылками** и не зависит от конкретной C++-реализации.

**Причины выбора ключевых решений:**

- **RAII вместо GC** — детерминированное освобождение, предсказуемая производительность без пауз.
- **Один признак ссылки на объявление** (плоский `RefType`) — читатель и компилятор видят ровно один
  маркер; вложенность выражается цепочкой отдельных типов (см. §1).
- **Разделение осей: владение × доступ.** Владение временем жизни (`unique`/`shared`/`weak`; значение —
  отсутствие вида ссылки)
  не смешивается с доступом к объекту (прямой vs охраняемый `lock`/`borrow`). Это устраняет
  неоднозначные комбинированные операции и «лесенки».
- **Минимальный набор видов.** Всё, что является *параметром, квалификатором или контрактом*, не
  вводится отдельным видом (см. §9): const-владение, atomic, deleter, массивы, non-null,
  observer.
- **Guards policy-agnostic.** Охранник доступа (`Locker`) не знает способа
  синхронизации; политика принадлежит владеющему типу.
- **Единая грамматика операций поверх стандартных типов C++.** Один синтаксис операций для
  `shared`/`weak`/`unique`; владение выражается `std::shared_ptr`/`std::weak_ptr`/`std::unique_ptr`,
  guarded — `trust::AccessShared`/`trust::Weak<AccessShared>`, специализированные варианты
  (`atomic<T>`, `IntrusivePtr<T>`) — библиотечные типы, а не компиляторные оси (см. §10).
- **Эксклюзивное владение — `std::unique_ptr`** (указательная семантика, без control block),
  разделяемое — один control block; никакой универсальной «тяжёлой» обёртки по умолчанию.

## 8. Модель операций над ссылками

Операции описываются на уровне модели; их реализация — стандартные и библиотечные типы C++. Конкретный синтаксис и сопоставление операций с C++-кодогенерацией — в §6 и `CODE`-источниках.

### A. Создание и приобретение
- A1 владелец из значения: эксклюзивный (`b := v`) / разделяемый (`s := v`);
- A2 владелец из владельца: promote (эксклюзив→разделяемый), demote (разделяемый→эксклюзивный при
  единственном владельце);
- A3 наблюдатель из владельца (`w := &? s`);
- A4 adopt внешнего ресурса (сырой handle + deleter) — не-память ресурсы;
- A5 aliasing-владелец на подобъект/член (продление жизни родителя) + lifetime-anchor;
- A6 владелец массива (`T[]`, длина);
- A7 «пустое/отсутствующее» создание (или запрет → non-null).

### B. Копирование, перемещение, передача
- B1 копирование (только разделяемое; refcount++);
- B2 перемещение (эксклюзивное/разделяемое; источник пуст);
- B3 swap (`a :=: b`) — обмен владением;
- B4 передача/возврат через границу функции (by value/ref).

### C. Доступ к данным
- C1 прямое разыменование `*ref` (mut) / `*^ref` (const);
- C2 доступ к полю через ссылку (`obj.*ref`);
- C3 охраняемый захват `lock()/lock_const()` (разделяемый) со сроком жизни guard'а;
- C4 неблокирующий захват `try_lock()`;
- C5 невладеющий view (observer) — чтение без захвата;
- C6 повторный/вложенный доступ (re-entrancy).

### D. Доступ и заём (borrow)
- D1 `unique` МОНОПОЛЕН: владение не копируется; зависимый заём хендла (`& u` → `ref<unique<T>>`,
  C++ `std::unique_ptr<T>&`) отслеживается при `@[dependent@]`; доступ `*u` — `trust::checked_deref(u.get())`,
  допустимы только move/swap;
- D2 ESCAPABLE наблюдатель есть ТОЛЬКО у `shared`: `weak` (`std::weak_ptr`/guarded `Weak`);
  НЕ владеет и НЕ продлевает жизнь, может покинуть скоуп/вернуться из функции; доступ — через
  `*w`/`weak_upgrade` с проверкой истечения;
- D3 у `shared` источник НЕ опустошается (observer не снимает владение);
- D4 инвалидация observer-ссылок при гибели последнего владельца.

### E. Наблюдение (weak/observer)
- [types.owner-of-form] создание наблюдателя; [ast.syntax-only] проверка валидности (`has_value`);
- [semantic.materialization-point] upgrade в владельца (`weak_upgrade`/`lock`); [session.facade-not-owner] наблюдатель над `shared` (`weak`).

### F. Мультизахват
- F1 `with(a,b){...}` — упорядоченный/атомарный захват нескольких, освобождение в обратном порядке;
- F2 комбинирование нескольких borrow/observer; F3 устранение deadlock (детерминированный порядок).

### G. Конверсии владения
- G1 promote; G2 demote; G3 shared↔weak; G4 native↔smart (только явно; смешение осей запрещено);
- G5 конверсии между библиотечными представлениями владения — только явными операциями.

### H. Изменение, сброс, клонирование
- H1 мутация через владельца/borrow/guard (`*ref = v`); H2 `set`/замена;
- H3 `reset`/release (`:= _`), явное освобождение; H4 clone/deep-copy/COW; H5 отдача владения наружу.

### I. Идентичность, сравнение, aliasing
- I1 равенство/идентичность (`==`); I2 `owner_before`/порядок; I3 hash (контейнеры/ключи);
- I4 aliasing на подобъект; I5 интроспекция (`use_count`/`unique`/`expired`).

### J. Межпотоковые операции
- J1 синхронизированный захват (policy: mutex/rw/timeout/deadlock);
- J2 atomic publish/load/store ссылки + memory ordering; J3 порядок блокировок / мультилок.

### K. Самоадресация
- K1 `shared_from_this`/`weak_from_this`; K2 получение ссылки на себя/подобъект с продлением жизни.

### L. Ошибки, контракты, диагностика
- L1 null-deref → ошибка; L2 expired weak → ошибка/optional;
- L3 неподдерживаемая операция или сочетание модификаторов → **compile-time** диагностика (без fallback);
- L4 non-null контракт; L5 диагностика несовместимости осей/владения.

### M. Инфраструктура
- M1 контейнеры/массивы ссылок; M2 интероп со std/нативным; M3 представление операций в AST/term;
- M4 lowering по виду ссылки и модификаторам; M5 copy/move/noexcept-гарантии.

## 9. Виды ссылок, параметры и контракты

Классификация зафиксирована так, чтобы «один маркер на объявление» сохранялся, а всё не-владение
выражалось ортогональными средствами (параметр/квалификатор/контракт/библиотечная операция).

### 9.1. Виды ссылок (ось владения временем жизни, плоский `RefType`)
- `unique` — эксклюзивное (монопольное) владение (C++-тип `std::unique_ptr<T>` / `std::unique_ptr<T,D>`);
- `shared` — совместное владение (refcount);
- `weak` — слабая (не владеющая) ссылка;
- нативные (совместимость с C++, задаются атрибутом): `ptr`, `ref`, `rref`, `mptr`;
- значение — отсутствие вида ссылки; `T**` — композиция `ptr<ptr<T>>`; охранник доступа —
  библиотечный `trust::Locker<T>` (ось guard контракта `shared`/`weak`).

### 9.2. Ортогональные параметры/квалификаторы (НЕ виды)
- **const-владение** — квалификатор pointee: `std::shared_ptr<const T>` / `std::unique_ptr<const T>` (атрибут
  `@[const@]`/`^` на pointee);
- **policy/impl** — аргументы `@[reftype(...)@]` (синхронизация guarded `shared`/`weak`);
- **deleter** — отдельный атрибут `@[deleter(<Type|fn>)@]`; для `unique` **часть типа**
  (`std::unique_ptr<T,D>`), для `shared` — аргумент создания (`trust::shared_adopt`, тип остаётся
  `std::shared_ptr<T>`). Языковой атрибут валидируется в `applyRefAttrs`, `D` входит в `TypeId` для
  `unique`, кодоген — `trust::unique_adopt`/`trust::shared_adopt`; на guarded `shared` deleter
  запрещён (диагностика);
- **режим доступа** — `Const` как параметр guard'а.

### 9.3. Контракты и библиотечные операции (НЕ виды)
- **non-null** — контракт операций (deref/lock/borrow на пустом → ошибка) + `optional` для «нет
  значения»; `not_null` — библиотечный враппер;
- **observer** — отдельного вида не вводится: наблюдение выражается `weak` (checked, только
  shared-family) и зависимой ссылкой `T&` (`@[dependent@]`, checked, локальная, неэскейпящая);
- **массивы** — specialization pointee (`T[]`), для языка используется `std::array`;
- **aliasing / `shared_from_this`** — обязательные операции shared-family (для прочих видов —
  compile-time ошибка); runtime: `std::enable_shared_from_this<V>` (K1); aliasing — операция самого
  `std::shared_ptr` (aliasing-конструктор), отдельной языковой поверхности нет;
  язык-уровневый доступ — `@[enable_shared_from_this@]` на классе + интринсики `shared_from_this()`/`weak_from_this()`;
- **atomic** — библиотечный модуль `atomic<T>` (`\atomic();`): `std::atomic<T>`,
  `atomic<shared<T>>` → `std::atomic<std::shared_ptr<T>>` (C++20); `atomic<unique/weak/AccessShared>` — диагностика;
- **COW/clone** — библиотечная надстройка (требует копируемости pointee).

### 9.4. Итоговые решения

| Вопрос | Решение | Обоснование |
|---|---|---|
| non-null | контракт + `optional`; не вид | move-from всегда даёт пустое состояние владельца |
| observer | `weak` (checked, shared-only) + `T&` + `@[dependent@]` (checked, локальная) | checked над exclusive невозможен без control block |
| deleter/ресурсы | атрибут `@[deleter@]` + `adopt`; не вид | одинаковая семантика владения, разное действие destruction |
| массивы | specialization pointee; не вид | для языка есть `std::array` |
| const-владение | квалификатор pointee; не вид | const ортогонален владению (как в C++) |
| aliasing / `shared_from_this` | операции shared-family | требуют control block и «первого владельца» |
| atomic | библиотечный `atomic<T>`; не вид | `std::atomic<T>`/`std::atomic<std::shared_ptr<T>>` |
| COW/clone | библиотека; не операция ядра | зависит от копируемости pointee |

## 10. Унификация: единая грамматика + стандартные типы C++

Синтаксис операций унифицирован, владение выражается стандартными типами C++:

- `shared<T>` → `std::shared_ptr<T>`; `weak<T>` → `std::weak_ptr<T>`; `unique<T[,D]>` →
  `std::unique_ptr<T[,D]>`;
- guarded `shared<T, Policy[, Impl]>`/`weak<T, Policy[, Impl]>` → `trust::AccessShared<T,Policy,Impl>` /
  `trust::Weak<AccessShared<T,Policy,Impl>>`;
- `atomic<T>` (`\atomic();`) → `std::atomic<T>`, `atomic<shared<T>>` → `std::atomic<std::shared_ptr<T>>`
  (C++20); `atomic<unique/weak/AccessShared>` — диагностика `SemanticAtomicPointeeUnsupported`;
- `IntrusivePtr<T>` (`\intrusive();`) — header-only `trust::IntrusivePtr<T>`/`trust::IntrusiveBase`
  (strong-only, атомарный счётчик, ADL-хуки).

Единый слой доступа (`trusted-cpp.hpp`/`trusted-cpp-sync.hpp`): `Locker` (`lock_const`
возвращает `const`-доступ), свободные `trust::lock`/`lock_const`, `trust::checked_deref`,
`trust::weak_upgrade`, `trust::to_shared`/`trust::to_unique`, `trust::has_value`, единые фабрики по
типу-владельцу `trust::ref_from_value`/`ref_from_emplace`/`ref_from_emplace_as` (`OwnerFactory`),
касты `trust::shared_downcast`/`shared_upcast`/`weak_downcast`, `trust::shared_adopt`/`unique_adopt`.
Guarded `AccessShared` предоставляет `ValueType`/`WeakType`/`SharedType`/
`get_shared()`/`make_auto()`, которые использует generic `trust::Weak<T>`; `Weak<T>::lock()` —
std-подобный upgrade без исключения, исключение — в точке захвата (`trust::lock(Weak<T>)`).

Примеры сопоставления:
```
@[reftype("unique")@]                  -> std::unique_ptr<T>
@[reftype("unique")@] @[deleter(D)@]   -> std::unique_ptr<T, D>
@[reftype("shared")@]                  -> std::shared_ptr<T>
@[reftype("shared", AccessMutex)@]     -> trust::AccessShared<T, Policy>
@[reftype("weak")@]                    -> std::weak_ptr<T>
```

### 10.1 Принятые решения по расширению модели (без изменения видов)

- **Стратегия хранения фиксирована:** стандартные типы C++. Новые варианты владения — библиотечные
  типы (`atomic<T>`, `IntrusivePtr<T>`), а не компиляторные оси; вид ссылки (`RefType`) не расширяется.
- **Atomic — библиотечный тип, не policy и не новый вид.** `atomic<T>` (`atomic.src`) → `std::atomic<T>`;
  `atomic<shared<T>>` → `std::atomic<std::shared_ptr<T>>` (C++20). Политика доступа задаёт только capability
  (`threadSafe`/`singleThread`).
- **Смена вида владения `unique ↔ shared` — только ЯВНЫМИ операциями** (`to_shared`/`to_unique`),
  опустошающими источник: promote (`unique → shared`) и demote (`shared → unique`, требует
  `use_count()==1`, переносит значение и меняет идентичность объекта, `§11.4`). Неявные конверсии
  между осями запрещены (`kOwnershipMismatch`). Правило допустимости — ячейки таблицы
  `RefOperation` (`kPromote`/`kDemote`), не ветвления в потребителях.
- **Аллокатор для ссылочных типов — НЕ атрибут и НЕ типовой параметр** (у `std::shared_ptr<T>` нет
  параметра аллокатора; дефолт — `std::allocator<T>`). Пользовательская аллокация: внешний ресурс +
  `@[deleter(D)@]`/`adopt` и библиотечная утилита `allocate_shared` (свободная функция,
  C++-паритет `std::allocate_shared`; single-allocation с пользовательским аллокатором). Идентичность
  типа и ABI при этом не меняются.

## 11. Ограничения

Ниже — принципиальные ограничения модели (не временные недоделки, а следствия решений).

1. **Вид владения нельзя убрать из типа.** `unique` и `shared` различаются копируемостью и временем
   жизни, поэтому единый «универсальный» указатель невозможен; унифицируется синтаксис операций и
   контракт, но не сам тип.
2. **Пустое состояние владельца принципиально возможно** (default-конструкция и move-from). Поэтому
   non-null выражается контрактом операций (+ `optional`/`not_null`), а не запретом состояния.
3. **Checked-наблюдатель над эксклюзивным владением невозможен** без control block; для `unique`
   доступны только scoped borrow (checked по построению) и нативные ссылки (unchecked).
4. **`shared_ptr` → `unique_ptr` невозможно** (у control block нет отвязки): demote `shared`→`unique`
   выполним только переносом **значения** pointee → меняется идентичность объекта и требуется movable `V`.
5. **COW/clone зависит от копируемости pointee**; `use_count()` не является потокобезопасным для COW без
   внешней синхронизации (стандартная оговорка `std::shared_ptr`).
6. **Aliasing на элементы контейнера небезопасен при реаллокации** (control block жив, а указатель на
   элемент может устареть).
7. **Публикация ссылки между потоками — не «бесплатная» операция общего вида:** атомарный доступ к
   `shared<T>` — библиотечный `atomic<shared<T>>` (`std::atomic<std::shared_ptr<T>>`, C++20); обычный
   `shared<T>` синхронизацией не является.
8. **Разные библиотечные типы владения не взаимозаменяемы:** aliasing/intrusive/atomic/
   `shared_from_this` — операции конкретного типа → неподдерживаемое сочетание диагностируется
   compile-time (AGENTS: без тихого fallback).
9. **`std::shared_ptr` не даёт intrusive-владения и произвольного aliasing объекта, созданного не им**
   (объект должен быть создан через `shared_ptr`/фабрику); для intrusive-соединения — `IntrusivePtr<T>`.
10. **Нативные (сырые) ссылки** задаются явным атрибутом; смешение нативных и
    умных ссылок, а также осей владения (`shared`↔`unique`) запрещено.
11. **Сильные циклические ссылки запрещены статически** (анализатор `RefCycleHook`); runtime предоставляет лишь
    `Weak` как ручной способ разрыва циклов. Диагностики: `-Wrecursive-shared` (цикл с owning-ребром `shared`
    → refcount-утечка; default error), `-Wrecursive-unique` (взаимное эксклюзивное владение `unique`-указателями
    неконструируемо), `-Wrecursive-value` (цикл по value-вложению/`std::array`/`:Tuple`/база → бесконечный размер; `unique` — указательная ссылка, цикла размера не создаёт).
    Self-ссылка `unique`-указателем (`Node` владеет другим `Node`) — легальный owned-список, НЕ цикл.
    **`-Wrecursive-shared` — per-participant:** выдаётся на КАЖДОЕ owning-`shared`-поле участника цикла
    (self=1, перекрёстный/длинный цикл=N; порядок по диапазонам). Локальное подавление — позиционное
    (`@_OPTION_PUSH_; @_OPTION_("recursive-shared","ignore"); … @_OPTION_POP_;`): для перекрёстного цикла
    требуется подавить каждого участника (циклы по значению/`unique`-циклы остаются жёсткими ошибками).

## 12. Итог

Модель Trust - **один признак ссылки на объявление** (плоский `RefType`) + **цепочки отдельных
ссылочных типов** для вложенности. Это осознанное упрощение ради ясности и безопасности
(сырые виды задаются явным `@[reftype@]`). Модель согласована с C/C++ в части
«синтаксические формы - разные типы» и «shared/weak/unique ↔ значение и умные указатели»,
но отказывается от совмещения осей в одном объявлении.

На уровне управления памятью модель описана как **набор операций (§8)** над **минимальным набором
видов (§9)**, с **единым синтаксисом и стандартными типами C++ (§10)** и явными **ограничениями (§11)**.
Мнемоника эксклюзивного вида — `unique` (C++-тип `std::unique_ptr`).

## 13. Политики доступа (AccessPolicy): согласованная модель {#access-policy}

> **Статус: РЕАЛИЗОВАНО (только shared/weak).** Ось `Group::kAccessPolicy` объединяет СИНХРОНИЗАЦИЮ
> доступа для `shared`/`weak`: `AccessMutex`/`AccessRwMutex`/`AccessSingleThread` и слот `impl`
> (3-й аргумент `reftype`, композиция `trust::AccessShared<T, Policy, Impl>`; валидация по C++-концепту).
> `unique` МОНОПОЛЕН и политик доступа НЕ имеет: владение не копируется; копия/заём хендла — `ref<unique<T>>`
> (`& u`), только move/swap переносят владение.

### 13.1 Идея

Ось **«политика доступа»** задаёт СИНХРОНИЗАЦИЮ доступа к разделяемым данным (`shared`/`weak`).
Владение (`RefType`: shared/weak/unique) — **отдельная ось**; `unique` монополен и политик не несёт.

### 13.2 Синтаксис

```
@[reftype( <kind> [, <policy> [, <impl>]] )@]   +   @[deleter(<D>)@]
```

| Поз. | Роль | Обязательно | Дефолт |
|---|---|---|---|
| 1 | `kind` | **да** | — |
| 2 | `policy` | нет (только shared/weak) | «нет sync» |
| 3 | `impl` | нет (требует явной `policy`) | default-impl политики |
| — | `deleter` (отдельный атрибут) | нет (owning-виды) | нет deleter |

`_` не используется: `deleter` вынесен в отдельный атрибут, поэтому «опционального в середине» в `reftype` нет.

**Таймаут детектора в атрибуте НЕ задаётся.** Это настройка рантайма, а не идентичность типа:
встроенный дефолт `SyncTimeoutDeadlock` (5 s) → `-fsync-deadlock=` (сборка) → `--trust:fsync-deadlock=`/
`--trust:fno-sync-deadlock` (старт программы); при необходимости пер-инстансного значения — **отдельный
impl** (иное поведение = иной тип) либо **аргумент конструктора** `AccessShared(value, timeout)`. Это
освобождает 3-й позиционный слот под `impl`.

### 13.3 Набор политик

| Policy | when | guard | thread_scope | exclusive | thread_safe | Стоимость |
|---|---|---|---|---|---|---|
| `AccessMutex` | runtime | `capture` | multi | да | true | lock/unlock |
| `AccessRwMutex` | runtime | `capture` | multi | нет | true | rw-lock |
| `AccessSingleThread` | runtime | `capture` | single | нет | false | сравнение thread-id |

Guard доступа — единый `Locker` (policy-agnostic; способ синхронизации — во владельце). `weak` —
наблюдатель (`std::weak_ptr` / guarded `trust::Weak<AccessShared>`); доступ — через `*w`/`lock` с
runtime-проверкой истечения.

### 13.4 Разделение ответственности

- **policy** — семантика, capability (`threadSafe`/`singleThread`), идентичность типа (`TypeKey`), правила анализатора;
- **impl** — C++-класс реализации; проверяется **по концепту** формы политики; **независим** от
  policy (один класс может обслуживать несколько политик);
- анализатор ключуется **по policy** из объявления, а не по классу-реализации.

### 13.5 Статика vs рантайм

- `unique` — монопольное владение: `*u` — проверяемый `trust::checked_deref(u.get())`; заём хендла
  (`& u` → `ref<unique<T>>`) без атрибута `@[dependent@]` не отслеживается;
- политики `shared`/`weak` — runtime-механизм синхронизации (`capture`): `Locker` + `Sync*`/`LockRelease`.

### 13.6 Расширяемость

- runtime-политики (capability `threadSafe`/`singleThread`) — регистрация типа + capability-метаданные →
  **без перекомпиляции** транспилятора;
- новые механизмы синхронизации (txn/rcu) — отдельная библиотечная/компиляторная задача.

---

## 14. Модель жизненного цикла: reference- и lifetime-оси {#lifecycle}

Согласование reference-модели (§9, §13) с моделью времени жизни. Вид эксклюзивного владения называется
`unique`; он МОНОПОЛЕН и заёма/alias не имеет.

### 14.1 Ортогональные аспекты (один атрибут на аспект)

| Аспект | Атрибут | Слой | Входит в runtime-идентичность типа |
|---|---|---|---|
| Владение | `@[reftype(<kind>)@]` | тип/кодоген | да |
| Доступ/синхронизация | 2-й/3-й аргумент `reftype` | тип/кодоген | да |
| Область жизни (region) | `@[lifetime(<area>[,<name>])@]` | анализ (стирается) | нет |
| Разрушение | `@[deleter(D)@]` | runtime-действие | да (`unique`); стирается (`shared`) |
| Мутабельность | `@[const@]`/`^` | символ/pointee | квалификатор pointee |
| Стабильность адреса | `@[pin@]` | анализ (стирается в кодогене) | нет |

Правила совместимости собраны в единой матрице (`checkQualifierApplicable`, `semantic/ref/ref_kind.hpp`):
`deleter` применим только к владеющим видам (`unique`/`shared`); `lifetime` - только к **нативному
невладеющему view** (`ptr`/`ref`/`rref`); зависимость (`@[dependent@]`) — свойство, а не
вид: его регион и инвалидацию ведёт `DependentFlowPass`; `pin` применим к объявлениям, а его enforcement (запрет
записи/move/swap pinned-объекта) — в типере (`semantic/typer/binary_typer.cpp`); `pin` analysis-only и в
identity/манgлинг не входит. `pin`/`lifetime` регистрируются как built-in (`attr::Pin`/`attr::Lifetime`);
авто-выведенный атрибут помечается `addAttr(..., /*manual=*/false)` (`kAttrManualFlag`), по образцу
`stack_check_infer`. А признак built-in/user выводится из `MapperRange` при регистрации (`AttrPool`).
Квалификаторы (`deleter`/`lifetime`/`pin`) применяются только к объявлениям переменных/параметров; на
**возвращаемом типе функции** они не поддерживаются (кроме `reftype`) и дают явную диагностику.

### 14.2 Контракт `@[lifetime(<area>[, <name>])@]`

- `area` (**обязателен**): `self` | `param` | `var` | `named` | `program` | `thread` | `scope` | `_`;
- `name` (опционален): обязателен ⟺ `area ∈ {param, var, named}`, иначе запрещён;
- `_` = «выведи здесь» (элизия для позиции); **отсутствие атрибута** = вывод по умолчанию;
- классы хранения (`static`/`auto`) в синтаксис **не выносятся** (это C-лексика, перегруженная; маппинг
  storage→region см. ниже).

Примеры: `@[lifetime(self)@]`, `@[lifetime(param, x)@]`, `@[lifetime(var, y)@]`, `@[lifetime(named, a)@]`,
`@[lifetime(program)@]`, `@[lifetime(_)@]`.

### 14.3 Storage duration × region

Регион view - это **bound**, а не место хранения; всегда `region(view) ≤ lifetime(anchor)`.

| Хранение / владелец | Выводимый регион |
|---|---|
| Глобал/статик/литерал; код (функции/типы) | `program` (программная длительность) |
| `@[thread_local@]` | `thread` |
| Локальная/временная (стек) | текущий блок/вызов (`scope`, дефолт) |
| Heap за `unique`/`shared`-handle | регион **владельца-handle** (не heap) |

`program` валиден только при программно-долговечном anchor (стат. хранение либо постоянно удерживаемый
владелец). Сверка area с регионом места — flow-анализ инвалидации производных
представлений): спецификация - `include/semantic/ref/DEPENDENT_CHECKER.md`.

### 14.4 Что реализовано / вне этого шага

- **Реализовано:** `unique` как вид владения; регистрация `@[pin@]`/`@[lifetime@]`; единая матрица
  `checkQualifierApplicable` + валидация контракта `lifetime`; `@[pin@]` (стабильность адреса) —
  analysis-only контракт: запрет записи/move/swap pinned-объекта в типере; диагностика для квалификаторов
  на возвращаемом типе функции.
- **Реализовано (доп., runtime):** `weak`-наблюдатель (`std::weak_ptr` / guarded `trust::Weak<AccessShared>`)
  с runtime-проверкой истечения (`expired()`/`lock()`/`weak_upgrade`). `unique` observer-заёма НЕ имеет
  (монопольное владение); `@[dependent@]`-заём хендла отслеживается flow-анализом.
- **Реализовано (доп., flow-анализ инвалидации):** `DependentFlowPass` (пост-проход по MIR после
  семантики и DA; всегда подключён; настраиваются уровни `-Wdependent-<name>` и
  `-Wdependent=`): регионы из места хранения, правила [fact.owner] (lifetime)/[fact.delegated] (source moved)/
  [layer.syntax-semantics-boundary] (source mutated), escape (`dependent-escape`), живость per-path с освобождением на всех
  путях выхода и last-use для weak. Модель — **не заём Rust**: контролируется инвалидация
  производного представления (view/наблюдателя) при мутации/перемещении источника;
  [fact.canonicalizer] `dependent-static-unproven` не реализован. Спецификация - `include/semantic/ref/DEPENDENT_CHECKER.md`.
  Escape включает возврат `dependent`-значения, производного от локального источника, в т.ч. разыменование
  локального владельца (`*n`, `(*n).field`); возврат нативной ссылки (`ref`/`ptr`) из определения функции
  запрещён NR1; неявное `self` → владеющий `shared` — семантическая ошибка.
- **Отдельная ветка:** взаимодействие с ООП (методы/поля-view), корутинами (borrow через точку
  приостановки, self-referential фреймы), межпроцедурный анализ; элизия runtime-токена (смена
  политики доступа) — вне текущей реализации. Escape (возврат/сохранение в non-view место)
  реализован (`dependent-escape`).


## 15. Нотация ссылок: локальная зона и граница API

Нотация вида ссылки разделена на две зоны с разными правилами:

| Зона | Разрешено | Запрещено |
|------|-----------|-----------|
| **Локально** (внутри модуля) | короткие маркеры `&!`/`&*`/`&?`, операторы `&`/`&^`/`*`/`*^`, авто-вывод через `:=` | — |
| **API** (экспортируемые имена: переменные, функции, поля) | только явный `@[reftype("...", policy, impl)@]` (+ `@[deleter@]`/`@[lifetime@]`/`@[const@]`) | короткие УМНЫЕ маркеры `&!`/`&*`/`&?` (нативные `ptr`/`ref` — только явный `@[reftype(...)@]`) |

### 15.1 Короткие маркеры (локальная зона)

| Маркер | Вид | Мнемоника |
|--------|-----|-----------|
| `&` | `ref` (`T&`) | обычная ссылка (C++-аналог `T&`); зависимое представление — только с `@[dependent@]` |
| `&!` | `unique` | `!` = эксклюзивное владение |
| `&*` | `shared` | `*` = «много» владельцев |
| `&?` | `weak` | `?` = «может истечь» (наблюдатель) |
| авто | выводится | при опущенном типе (`:=`) |

Суффикс `^` у маркера (`&!^`/`&*^`/`&?^`) = **const-привязка**: результатирующий ссылочный тип
получает `const` (кодоген `const std::shared_ptr<T>`); `^` не входит в identity вида (квалификатор).

Вид задаётся РОВНО В ОДНОЙ позиции: маркер у ТИПА (`x : &*Int32 := 5`) либо маркер у ПЕРЕМЕННОЙ при
ОПУЩЕННОМ типе (`&* x := 5`). Комбинация «маркер у переменной + явный тип» с другим видом отвергается
ошибкой; при совпавшем виде у переменной — предупреждение `-Wref-kind-dup` (лишний квалификатор).
Маркеры композиционируются в одном типе: `x : &* &* Int32` = `shared<shared<Int32>>` (внешний вид левее).
Для upcast'а маркер ставится у типа: `x : &*Base := Der();`. Weak создаётся ЯВНО оператором `&?` от
`shared` (`w : @[reftype("weak")@] T := &? x;`); неявное понижение `shared` → `weak` — семантическая
ошибка.

### 15.2 Операторы (выражения)

| Оператор | Смысл |
|----------|-------|
| `&` | обычная ссылка `T&` (`ref`, C++ `T&`) из lvalue (значение, `ref`, `shared`/`weak`/`unique`) |
| `&?` | создать `weak`-наблюдатель ТОЛЬКО из `shared`; иной операнд — ошибка |
| `&^` | const-ссылка (только чтение цели) |
| `*` / `*^` | доступ / const-доступ к значению |
| `:=:` | move/swap |

`& u` у `unique` ДОПУСТИМ (заём хендла, C++ `std::unique_ptr<T>&`); зависимое представление
(`@[dependent@]`) инвалидируется move/reset/swap источника. `&` — единый address-of/borrow lvalue (`T&`),
в т.ч. `& shared_var` даёт `ref<shared<T>>` (заём хендла, НЕ weak); weak создаётся ТОЛЬКО
оператором `&?` (`&? shared_var`), `&?` от не-shared — ошибка (`weak reference requires a shared
operand`). Неявные `shared` → `weak` и `weak` → `shared` запрещены; `&? shared` в
`std::optional<shared<...>>`/weak подчиняется единой ковариантности ссылок (`weak<Derived>` → `weak<Base>`,
`std::optional<shared<Base>>` принимает `shared<Derived>`; смена политики/замка запрещена).
Ковариантность применяется и к **элементам литералов коллекций** с контекстным типом
(`std::vector<shared<Base>> := [derived,]`, `std::array<shared<Base>, N> := [derived,]`) — единый владелец
правила `isCovariantRefConversion` (`arrayElementValueCompatible` делегирует ему).
Зависимости производных представлений (view-объекты, `&?`) отслеживает атрибут `@[dependent@]`.

> **Терминология.** «dependent» в TrustLang — не заём Rust, а производное представление (view/
> наблюдатель/итератор); анализатор контролирует его **инвалидацию при мутации/перемещении
> источника** (`include/semantic/ref/DEPENDENT_CHECKER.md`). Эксклюзивных займов и aliasing-XOR-mutability
> в языке нет.

### 15.2.1 Форма владельца `unique`

`unique` — монопольное владение; зависимое представление задаётся `@[dependent@]`.

| Сущность | C++ | Как получается |
|---|---|---|
| владелец `unique` | `std::unique_ptr<T>` | `&! u := ...` / `u : @[reftype("unique")@]` |
| владелец `unique` + `@[deleter(D)@]` | `std::unique_ptr<T, D>` | атрибут `@[deleter@]` |

```trust
u : @[reftype("unique")@] Int32 := 5;    # владелец: std::unique_ptr<int32_t>
*u = 7;                                  # доступ к значению (не alias)
@swap(u, x);                             # обмен владением
b := & u;                                # заём хендла: std::unique_ptr<int32_t>& b = u;
```

### 15.3 Два независимых канона константности

| | цель const (через ссылку) | цель mutable |
|---|---|---|
| **привязка const** (`^` на имени) | read-only вид; перепривязка запрещена | mutable вид; перепривязка запрещена |
| **привязка mutable** | read-only вид; **перепривязка разрешена** | mutable вид; перепривязка разрешена |

- `^` на имени = константность ПЕРЕМЕННОЙ (нельзя перепривязать/переместить); запись по хранимой
  не-const ссылке разрешена.
- const-ссылка (`&^`/`*^`) = константность ЦЕЛИ (запись через неё запрещена, кодогенерация -
  read-only захват); саму переменную перепривязать можно.
- Анализатор должен проверять оба канона НЕЗАВИСИМО, включая сочетание с move-only `unique`.

**Реализация канонов (два бита — не смешивать):**

- **константность привязки** (`^` на имени, `@[const@]` на объявлении; `&*^`/`&!^`/`&?^`) — qualifier-факт
  `kConstFlag` (bit 30 qualifier-байта), в identity НЕ входит; кодоген `const std::shared_ptr<T>` (нельзя перепривязать);
- **константность цели** (`&^`/`*^`, `@[reftype(ptr)@] T^`) — **низкоуровневый const pointee**,
  `kTypeKindPointeeConstFlag` (bit 26 `TypeKind`), **ЧАСТЬ identity** (как `const T*` в C++); кодоген `const T*`,
  `const T&`; запись через такую ссылку — ошибка анализатора.
- `& expr` (неконстантная ссылка) на иммутабельном значении — ошибка (нужен `&^`); `&^ expr` разрешён от
  неконстантной переменной, но цель read-only.
- **Присваивание константного view неконстантной ссылке — ошибка** («cannot make a non-const reference …
  from a const reference»): константное нельзя превратить в неконстантное (ни при инициализации
  `r : &Int32 := &^ v`, ни при присваивании `r = &^ v`). Единый предикат — `isConstView` (`types/type_id.hpp`);
  он kind-aware: для умных видов (`shared/weak/unique`) константность цели — только бит 26, а
  верхнеуровневый `const` — привязка; для нативных видов (`ref`/`ptr`/...) верхнеуровневый `const` — цель.
- **Проекция при разыменовании:** `getPointeeType(QualType)` НЕ переносит константность ПРИВЯЗКИ умного
  вида в цель. Поэтому `&*^ x; *x = 7` — разрешено (нельзя только перепривязать `x`), а `&^`/`*^` и
  `@[reftype(shared)@] T^` дают read-only цель (запись — ошибка). Два канона остаются независимыми.
- `visit_RefTakeExpr` выбирает `lock_const()` при константной цели (а не только при явном `*^`).

### 15.4 Реализация

- Различение «короткий маркер vs явный `@[reftype@]`»: маркер ПЕРЕД именем конвертируется в атрибут
  `@[reftype@]` с `manual=false` (`term_to_ast`), а явный атрибут имеет `manual=true`; вид-маркер В
  АННОТАЦИИ ТИПА распознаётся `refKindOfTypeNode` (тип-узел RefMakeExpr/RefTakeExpr).
- Правило границы API проверяется в `DeclAnalyzer`: не-локальная переменная (`!isInLocalScope`),
  тип параметра функции и возвращаемый тип функции при коротком УМНОМ маркере выдают
  `Severity::Error`. Локальный скоуп правило не затрагивает.
- **Lowering `unique`** (`CppTypeRenderer`, единый источник `types/type/ref_type.hpp`):
  без deleter'а → `std::unique_ptr<T>` (heap, move-only; уникальность обеспечивает АНАЛИЗАТОР);
  с `@[deleter(D)@]` → `std::unique_ptr<T, D>` (указательная обёртка, RAII-деструктор). Дереференс `*u` →
  `trust::checked_deref(u.get())`. Форму доступа РЕШАЕТ анализатор (`RefTakeExpr::m_lowering`:
  Direct/UniqueDirect/SharedLocked, `src/semantic/typer/ref_typer.cpp`); кодоген — буквальный
  `switch` по нему, без обращения к таблице символов.

### 15.5 Нативные ссылки

Нативные (сырые C++) виды `ptr`/`ref` совместимости с C/C++ задаются явным `@[reftype("ptr"|"ref")@]`.
Вид `rref` реализован как нативный: сигнатурный (C++ `T&&`, проброс/перегрузки нативных функций).
Двойной указатель `T**` — композиция `ptr<ptr<T>>`: снятие уровня оператором `*` на каждом уровне идёт
через `trust::checked_deref` (перегрузка `T**`, без UB на null).


