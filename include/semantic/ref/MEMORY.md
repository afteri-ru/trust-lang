# MEMORY.md

> scope: include/semantic/ref
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

Ссылочные виды и потоковые проверки идут по CFG/MIR после ядра семантики (независимо от `semantic/core`).
Модель инвалидации — `DEPENDENT_CHECKER.md`.

## Facts and invariants
- **⚠ Гарантии анализа ссылок идут по единому контракту (`types/registry/reference_contract_of.hpp`):**
  `RefCycleHook` читает `resolveReferenceContract` и потому распространяет анализ циклов на
  импортируемые шаблоны с `@[ref_contract(...)]` в `.src` (напр. `IntrusivePtr` — strong-ребро
  `EdgeKind::Intrusive`, диагностика `-Wrecursive-shared` с текстом «(intrusive)»). Второго
  перечня видов/свойств у анализа нет ([fact.owner]/[fact.single-derivation]). Тот же контракт — источник capability для
  `DependentFlowPass` (view/borrow/owning), DA (`kCapInitTracking`), представимости/const и конверсий.
- **⚠ Владеющая копия из `*w` (weak-upgrade → shared) / `*shared` / `*unique` — НЕ представление:**
  `isViewExpr`/`isViewPlace` классифицируют по результату (capability контракта: owning/observer/guard),
  а не по `placeRoot`; `n.reset()`
  при живой копии разрешён. `.reset()` `shared`/`weak` помечен `@[releases@]` (`mem.src`) и снимает
  представление; биндинг `with(...)` ограничен своим блоком (`ScopeExit`), view рождается после
  своего инициализатора (MIR `Write` с `site=VarDecl`, а не `Declare`).
- **⚠ DA `= _` (init-tracking) — из таблицы `RefType × операция` ([reference.operation-contract]):** `typeRetainsValueOnReset` читает
  `refOpAllowed(kind, kInitTracking)` (`types/type/ref_operation.hpp`), второй перечень handle-видов не
  хранится.
- **⚠ DA и проекционные записи:** `MirInstruction::projection != nullptr` (запись в `o.f`, `a[i]`, `(*p).f`)
  НЕ меняет `assigned` корневого места (`(*b).parent = _` не делает `b` неинициализированной). Сброс `= _`
  на `Optional`/`shared`/`weak`/`unique` оставляет место инициализированным (пустое валидное значение);
  на value-типах — возвращает в неинициализированное состояние (read-before-init).
- **⚠ Ошибки безопасности рантайма — `std::runtime_error`:** `trusted_cpp_error` (`trusted-cpp.hpp`) бросает
  `std::runtime_error`: ловится `catch(:std::runtime_error)`, `catch(:std::exception)`, `catch(_)`. Пустой
  `shared`/истёкшая weak при разыменовании/неудачный `to_unique` — эта же ошибка.

- **⚠ Поле записи — `Storage::Field`, не static/global; сырые `ptr`/`ref`-поля trust-класса запрещены** (`SemanticNativeReferenceField`, [diag.fail-closed]/безопасность: замена — `shared`/`weak`/индекс/арена; нативные `::-`-поля разрешены). Non-const `@[reftype("ref")]`-параметр требует lvalue (`SemanticNonConstRefTemporary`, fix-it `T^`).
- **⚠ Ref-захват лямбды — представление (`DependentFlowPass`):** `Capture::m_refCapture` — единственный
  владелец вида захвата; `[&x]` даёт живое view источника на время жизни значения-лямбды, поэтому
  мутация/перемещение источника при живой лямбде — [fact.delegated]/[layer.syntax-semantics-boundary], а передача значением/возврат/проекция/
  сохранение в цель, живущую дольше источника (модульная/внешняя переменная, outer-local, параметр
  из вложенного блока), — `dependent-escape`. Копия ref-лямбды (`g := f`, `G = f`) наследует
  принадлежность `lambdaViews` и все view-источники. Тело лямбды — отдельный CFG
  (межпроцедурные мутации/копии не моделируются).
- **⚠ Потоковые контракты — ДВЕ зоны ответственности:** `semantic/ref/thread_check` — launch-контракт
  в ТОЧКЕ ЗАПУСКА (`checkThreadLaunchSignature`: Void/параметры; параметр `@[thread@]` — аргумент обязан
  быть `& fn`/лямбдой) и применимость атрибутов; потоковая безопасность ТЕЛА (глобальные обращения,
  ссылки, `$0`, транзитивные callee) — пост-проход `semantic/verify/function_attrs` (единый владелец
  эффектов). `@[thread@]` = потокобезопасность функции/метода/лямбды, НЕ тип возврата; на методе разрешён.
- **⚠ Аргументы привязываются через `call_binding` (named/default), НЕ по индексу:** `bindCallArguments` по
  `CallableParamInfo`; type-pack параметр (фабрики `ThreadJob::create`/`createGuarded`) включает variadic-режим
  binder'а. Индексная связка нарушала [fact.no-ordinal-coupling] (именованные аргументы переупорядочиваются).
- **⚠ Атрибут параметра может стоять на УЗЛЕ ТИПА** (`fn: @[thread@] F`): проверка смотрит обе позиции
  (`paramHasAttr`). `@[thread@]` — функция/метод/лямбда/launch-параметр; `@[thread_safe@]` — маркер
  ТИПА/объявления/поля/параметра (на параметре самодостаточен). Обработчик ошибки тела — тоже параметр
  `@[thread@]` («0 аргументов» — C++ `static_assert`). Launch-контракт (`@[thread@]`) допустим у
  СТАТИЧЕСКИХ членов; у параметра экземплярного члена — ошибка.
- **⚠ Эффекты тела (владелец правил — `semantic/verify/function_attrs`):** потокобезопасность выводится
  по обращениям (глобалы/поля/ссылки/`$0` требуют `@[thread_safe@]`/`@[const@]`/policy/TLS) и
  транзитивным callee: callee ОБЯЗАН иметь `@[thread@]` (ручной или авто). Авто-`@[thread@]` ставится
  `manual=false` всем доказанно-безопасным функциям/методам/лямбдам, НО не шаблонам (обобщённое тело
  не контракт инстанцирования), не `@[virtual@]`/`@[override@]`, не корутинам, не `main` и не
  конструкторам/деструкторам — вызов такого
  callee без ручного `@[thread@]` не доказан. Виртуальный вызов и generic/структурный приёмник не
  доказуемы (динамическая реализация) ⇒ `-Wthread-unsafe-call`. Нарушение ручного `@[thread@]` —
  `-Wthread-external-access`/`-Wthread-unsafe-call` (оба Error по умолчанию); противоречивый ручной
  атрибут НЕ удаляется (код пользователя неприкосновенен), только диагностируется. Launch-требования
  (Void, value/shared/weak, policy/`@[thread_safe@]`) проверяются только в точке запуска; цель запуска
  обязана быть доказанно потокобезопасной, иначе `-Wthread-unsafe-launch` (Error по умолчанию).
  Потоковое распространение идёт по единому списку call-рёбер (`FunctionRecord::edges`, ctor помечен
  `purityOpaque`), а не по отдельному списку; callee с ручным `@[thread@]` доверен (второй диагностики нет).
- **⚠ Definite-assignment / became-const:** CFG по MIR + forward must-dataflow (`ref/definite_assignment`),
  места — `flow::PlaceId`, ссылки несут `IdentName::resolvedDecl`. ⚠ self-reference в инициализаторе при
  shadowing резолвится на НОВОЕ объявление, и DA считает VarDecl инициализированным ДО чтения инициализатора —
  это поддерживает легальный shadowing-паттерн. `m :=: _` — move-discard, не сброс. Место типа `Optional<T>`
  (по типу явной `:Optional<T>` ЛИБО по маркеру `?`) считается инициализированным — пустой optional легален.
- **⚠ Анализ инвалидации представлений — ВСЕГДА подключён** (`DependentFlowPass`; настраиваются только уровни
  `-Wdependent-*`): CFG/dataflow пост-проход ПОСЛЕ DA, по MIR; место — узел объявления; may-живость per-path,
  освобождение на всех путях выхода, last-use для weak, escape, мутация источника не-const методом,
  согласованность `@[lifetime@]`. ⚠ **модель — НЕ заём Rust, а ИНВАЛИДАЦИЯ производного представления при
  мутации/перемещении источника:** нет эксклюзивных займов, aliasing-XOR-mutability и loan-liveness; `unique`
  наблюдателя не имеет, мутация `shared` при живом weak разрешена.
- **⚠ `@[dependent@]` — запрет мутации источника при живых зависимых:** атрибут на классе/методе/переменной
  делает переменную зависимой; БЕЗ атрибута ничего не отслеживается. Атрибут КОПИРУЕТСЯ при
  создании/присваивании. Диагностика — В ТОЧКЕ МУТАЦИИ. ⚠ имена — «bare» (без `$`). Это ТОТ ЖЕ механизм, что
  `-Wdependent-*`. Метки методов `=`-реализации builtin регистрирует `type_decl_analyzer` (не FuncDeclAnalyzer).
  Вызов метода получателя считается мутацией только для НЕ-const метода; константность берётся из
  `MethodTable` получателя (`MethodKey::isConst`), а не из `^` в тексте вызова. ⚠ **Пара const/non-const
  (аналогичный const-метод с тем же именем и сигнатурой параметров, напр. `data^()`/`data()`) — НЕ мутация
  источника:** не-const форма даёт изменяемый доступ, её результат (`@[dependent@]`) остаётся view; мутация —
  только не-const вызов БЕЗ const-двойника (`push_back`, `append`).
- **⚠ Единый предикат зависимого типа — `types/registry/dependent_type.hpp` ([fact.owner]/[fact.single-derivation]):**
  `isDependentTypeContract` (атрибут по `TypeId`, наследование по `basesOf`, абстрактный шаблон
  `templateOf`), `isContainerType`/`hasDependentElementType`/`isDependentViewType` (контракт/наследование,
  контейнер с зависимым элементом, `dependent`-заём). Контейнер — шаблон с `@[container@]`; элементы —
  типовые аргументы инстанса (не `value_type`), рекурсивно; `Tuple`/`Dict` — структурно. Метки хранятся
  в `TypeAnnotationFacts` по `TypeId`/`DeclId` — не по строкам; второй
  текстовый предикат в потребителях запрещён ([antipatterns.forbidden]). `@[releases@]`-метод (`.clear()`) снимает
  зависимость получателя; `pop_back`/`erase` не размечаются. Возвращаемая ссылка/view зависимого класса —
  представление, зависимое от получателя (единый `methodCallIsDependent`).
- **Нативная ось ссылок — только явный `@[reftype("ptr"|"ref"|"rref")@]`:** маркеров вида в нативной позиции нет;
  `*` — разыменование, `&` — address-of (обычная ссылка `T&`). `T**` — композиция `ptr<ptr<T>>`.
- **⚠ NR2 (нативная ссылка в static/global/TLS) — запрет утечки времени жизни, ОДНО исключение:**
  инициализатор-строковый литерал (pointee живёт статически, `const char* p = "..."` безопасен);
  прочие инициализаторы (число, локальный адрес) — `native reference cannot be stored ...`
  (`NativeRefHook::registerNativeVar`). Классификация литерала — единый `is_string_literal_kind`.
- **⚠ Два канона константности не смешивать (REFType.md §15.3):** `&*^`/`&!^`/`&?^` — константность
  ПРИВЯЗКИ (top-level const, перепривязка запрещена; запись `*ref` разрешена), `&^`/`*^` и
  `@[reftype(shared)@] T^` — константность ЦЕЛИ (бит 26 identity, запись запрещена). `getPointeeType(QualType)`
  не переносит привязку в pointee; `isConstView` kind-aware.
- **⚠ `@[lifetime@]` — только нативные view `ptr/ref/rref`;** `dependent` — свойство, не вид;
  зависимость (`@[dependent@]`) отслеживает `DependentFlowPass`.
- **⚠ `&?`-оператор — единственный способ создать weak; `&` — обычная ссылка `T&` (`ref`):**
  `&? shared` → weak; не-shared операнд (`&? value`/`&? unique`/…, таблица `kObserveWeak`) — ошибка
  `SemanticWeakRequiresShared`. `& expr` → `ref<T>` (C++ `T&`) из любого lvalue (в т.ч. `& unique` —
  заём хендла, `std::unique_ptr<T>&`), включая `& shared` → `ref<shared<T>>` (заём хендла, НЕ weak);
  `*` на ссылке не применяется (как в C++). `&*`/`&!` в выражении — ошибка (маркеры объявления).
  Зависимое представление — ТОЛЬКО при аннотации `@[dependent@]` (без неё потоковой инвалидации нет).
- **⚠ `&^` — константная ссылка/наблюдатель:** разрешён от неконстантной переменной, но цель read-only
  (const); запись через неё — `Error`. `& expr` (неконстантная) на иммутабельном значении — `Error`
  («use '&^'»). Запись через read-only ЦЕЛЬ (`RefTakeExpr` с const-целью: `const T*`, `const T&`,
  `shared<const T>`) — `Error`; top-level const умного вида (`&*^`, константность ПРИВЯЗКИ) записи не запрещает.
  Кодоген `*ref`: для `shared` — `lock()`/`lock_const()` (по const-цели); для `weak` — UPGRADE во
  владеющую `shared` (`trust::weak_upgrade(w)`; данные — вторым `*`).
- **⚠ Нельзя сделать неконстантное из константного:** присваивание/инициализация ref-цели const-view'ом
  при неконстантной цели — `Error` (`checkConstViewAssignment`, предикат `isConstView`).
- **⚠ маркеры ссылки — НЕ «сиглы», позиция определяет смысл:** `&!`=unique, `&*`=shared, `&?`=weak. Вид
  задаётся РОВНО В ОДНОЙ позиции: у ТИПА или у ПЕРЕМЕННОЙ только при ОПУЩЕННОМ типе. Один вид в ОБЕИХ позициях →
  `-Wref-kind-dup`; разные → mismatch; вид у переменной при ЯВНОМ типе → ошибка. Вид у типа учитывать ОБОИМИ
  способами (сигл + attr) — иначе рассинхрон.
- **⚠ unique — move-only:** копирование — ошибка; перенос — только `a :=: b` / `a :=: _`; swap исключён.
- **⚠ Рекурсивные ссылки в полях:** имя record-типа видно в собственном теле (`declareRecord` ДО анализа
  полей); forward доопределяется позже. `RefCycleHook` строит граф полей/баз и делает ТРИ анализа по
  ПОДМНОЖЕСТВАМ рёбер: shared в SCC полного графа → `-Wrecursive-shared`; только inline-рёбра →
  `-Wrecursive-value`; SCC≥2 только unique → `-Wrecursive-unique`. `weak/ptr/ref` невладеющие; `:Array`
  heap-inline; `:Range` — view. **⚠ `-Wrecursive-shared` — per-participant:** диагностика на КАЖДОЕ
  owning-`shared`-поле участника SCC (источник ребра `Edge::fieldDecl` протаскивается через вложенные
  обёртки/массивы/tuple; диапазон поля через `declNodes().find(declId)`, fallback — `getTypeSourceRange`);
  self=1, перекрёстный/длинный=N; порядок по диапазонам ([determinism.reproducibility]). Локальное подавление позиционное
  (`@_OPTION_PUSH_/POP_` + `@_OPTION_("recursive-shared","ignore")`): для перекрёстного цикла надо подавить
  КАЖДОЕ участника (иное — ошибка на остальных). `unique`/`value`-циклы остаются жёсткими ошибками.
- **⚠ Стек:** `@_OPTION_("stack-check","off")` сбрасывает enabled и значение (режим обязан быть kOff при
  отключённом флаге). `inferStackCheck` (recursion/auto) — ПОСТ-проход на общем AST-графе вызовов
  (`semantic/verify/call_graph.hpp`, `AstCallGraph`): рекурсия = SCC>1 или self-loop (SCC мемоизирован
  в графе — `components()` считает Tarjan один раз); auto → `addAttr` на
  рекурсивный FuncDecl. Диагностики — в порядке диапазонов объявлений (begin→end), не в порядке узлов
  графа ([determinism.reproducibility]). Граф строит `function_attrs` (та же фаза) — stack-check лишь его потребитель.
- **`swap :=:` — интринсик:** типы СОВМЕСТИМЫ (не обязательно ссылки); `var :=: _` → std::move; нужна явная
  ветка до общей типизации.
- **⚠ `@[pin@]` — analysis-only контракт (НЕ вид, НЕ манgлинг):** адрес объекта — часть идентичности;
  enforcement — в типере (`semantic/typer/binary_typer.cpp`, единая точка записи/swap бинарных узлов):
  запись/`:=:`/`:=: _` в pinned-объявление — Error. В identity типа и C++-имя не входит (стирается);
  на возвращаемом типе функции отвергается (`func_signature_check`). Применимость — `checkQualifierApplicable`.

- **⚠ Вид ссылки при объявлении — единый аксессор (`varKind`/`typeKind`):** `@[reftype]` в аннотации типа
  и символьный сигл — равноправные источники вида; weak создаётся только `&? shared`, неявное `shared→weak`
  запрещено (`kWeakFromShared`). **Проверка возврата:** тот же `checkAssignmentNarrowing`
  (через `ExprTyper::checkAssignmentType`); `self` → owning `shared` — `SemanticSelfToShared`.
  **Escape:** `*n` (разыменование локального владельца) — представление источника; возврат `dependent`
  от локального источника — `dependent-escape`; возврат нативной ссылки на локальный источник — NR1
  (безопасные `ptr`-возвраты — строковый литерал/параметр/каст — разрешены).
- **⚠ Default severity dependent-группы:** `-Wdependent` и `-Wdependent-escape` — **Error** (UB-pattern
  не компилируется; `-q` подавляет только warning); `-Wdependent-owner-moved`/`-mutated`/`-region-mismatch`
  (weak-наблюдатель, истечение безопасно по refcount) — **Warning**. View-типы `std::span`/`std::string_view`, виды итераторов (`Iter*`) и методы/функции `chars`/`byteSpanOf`/`stringFromBytes`
  помечены `@[dependent@]`; трекинг — по единому предикату зависимого типа, не по форме выражения.

## Relations

- `semantic/core` (обход), `semantic/typer` (типы операндов), `ir` (MIR/CFG), `types` (`RefTypeData`),
  `transpiler` (`ref_emit` читает материализованные факты).
