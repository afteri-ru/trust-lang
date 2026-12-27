# MEMORY.md

> scope: include/transpiler/type
> role: persistent-memory
> last_reviewed: 2026-12-21
> review_period: 30

## Architecture

`TypeNameResolver` — рендеринг C++-имени и проекция контракта; `TypeIncludeCollector` —
include/link/POD-проверки (два соседних владельца без промежуточного фасада). `resolveCppTypeId` диспетчеризует по единственному дискриминатору — альтернативе
`TypeData` (`std::visit`, необработанный вариант не компилируется). `CppTypeRenderer` — номинальный
C++-рендерер (`transpiler/type`, [target.facts-owner]): `render(TypeId/QualType)` строит
C++-представление из публичных аксессоров `TypeReadModel` (форма — `types`) и порта целевых фактов
`TypeCppFactsView` (карта фактов из `target` + языковые предикаты адресации `types`).

## Facts and invariants

- **⚠ AST state-поля — `QualType`:** для эмиссии C++-типа (const/type-level) — только QualType-перегрузки
  (`emitTypeName(QualType)`, `CppTypeRenderer::render(QualType)`); `.raw()`/TypeId-перегрузки state НЕ переносят —
  потеря state теряет const (`:Array^` → `std::array` вместо `const std::array`). Проверка:
  `transpiler/codegen/array/const.src`.
- **⚠ Низкоуровневый const pointee (bit 26 `TypeKind`, `@[reftype(kind)@] T^`) — в ЕДИНОЙ обёртке
  `renderCppRefWrapper` (`cpp_type_renderer.hpp`):** квалификатор ЦЕЛИ
  (`const T&`/`const T*`/`std::shared_ptr<const T>`) кладётся на базу pointee ДО
  обёртки вида; `CppTypeRenderer::printCppName` и `TypeNameResolver::wrapRefKind` передают базу БЕЗ
  pointee-const (владелец правила — один). Собственные рендереры резолвера (`renderNativeTemplate`/
  `renderTuple`/`renderTypeSet`/`renderTensor`)
  строят имя через `wrapRefKind(refKind, base, canonical)` (ref-биты у этих структурных типов живут в
  `TypeKind`, отдельного `RefTypeData` нет), а `wrapRefKind` делегирует композицию единому
  `renderCppRefWrapper` (deleter/policy/impl не теряются на этом пути). const ЗНАЧЕНИЯ (`state.isConst()`) — лидирующий `const ` для
  ЛЮБОЙ категории (`applyValueConst`) — как у номинальных (simple/запись/enum/variant/native-class/string), так
  и у структурных конструкций (Vector/Array/Tuple/TypeSet/Tensor/Range/native-template). C++ стирает top-level
  const by-value параметра из типа функции ([dcl.fct]/5), поэтому эмиссия единообразна и безвредна. Проверка:
  `transpiler/codegen/type/const_target_refkinds.src`.
- **⚠ Тип из аннотации — `std::optional`:** `emitTypeNameForNode` возвращает `nullopt`, только когда
  типа-аннотации нет; невыразимый тип — нарушение контракта семантики (ICE, [codegen.not-validator]), не диагностика кодогена.
- **⚠ Квалификаторы аннотации/переменной материализованы семантикой:** `IdentType::resolvedState` и
  `VarDecl::inferredType`; кодоген НЕ применяет reftype повторно.
- **C++-имя типа — два слоя (оба в кодогене):** `CppTypeRenderer::render` — НОМИНАЛЬНОЕ имя
  (`types`-данные + факты); `resolveCppTypeId` — понижение КОНСТРУКЦИЙ (`std::tuple`/`vector`/`array`,
  `std::variant`, `trust::Tensor`/`Range`, native-template) + include on-use; отказ рендера — ICE ([codegen.not-validator]). Для типа с
  номинальным фактом резолвер ДЕЛЕГИРУЕТ имя рендереру (simple/function/ref/record/enum/variant/template-param/
  string/native-class). Диспетчеризация — исчерпывающий `std::visit`: новый вариант не компилируется без
  renderer'а. `CppTypeRenderer::render` — всегда qualified; резолвер НЕ манглит вручную. Контракт слоёв —
  табличный тест `type_name_render_test.cpp`.
- **⚠ namespace-путь кодируется ОДИН раз — на входе `OutputState::namespaceStack`:** элемент стека —
  уже готовый C++-путь через единый целевой кодек `target/cpp_name_codec.hpp` (scope-aware
  extension-namespace-сегмент получает `$`; маркеры `::`/пустые сегменты отбрасывает сам кодек).
  `OutputState::qualifiedCppName` только конкатенирует стек с коротким именем;
  отдельного «нормализатора» пути нет ([fact.canonicalizer]: один кодек, одно применение).
  Роли сегментов типа (class-scope vs namespace) — `TypeStore::scopeRoles`; extension-предикат —
  `TypeReadModel::hasCppTypeInScope(prefix, name)` (scope-aware, не плоский поиск по имени;
  включает builtin/native-типы, поэтому extension-namespace получает `$` на сегменте класса).
- **Граница контракта `trust::Any` — `toRuntimeType`:** элемент несёт `QualType` целиком, identity встроенных
  и прозрачных алиасов — kind-only (`registry_index=0`, слот реестра в рантайме не воспроизводим); у
  номинальных пользовательских типов `registry_index` сохраняется. Невалидный тип элемента — `EXPECT`.
- **⚠ Абстрактные builtin-маркеры без конкретики** (параметр/поле/возврат без инициализатора): пользовательские
  позиции диагностирует семантика (`representation_checks`); кодоген-слой рендерит маркеры нативных шаблонов
  (`:Vector`/`:Array`/`:Range`/`:Str`/`:Optional` → `renderNativeTemplate`), `:Tensor`/`:SparseTensor` — отдельная
  ветка (LibTorch), прочие — ICE при нарушении контракта ([codegen.not-validator]). С инициализатором тип конкретизируется семантикой.
- **Нативные шаблоны-типы:** `TemplateFlag` (TypeKind бит 27) + группа значения → `cppTemplate<argsCpp>` + инклуд on-use; тип-конструктор НЕ
  эмитится как C++-функцию. `nativeTemplateCppName` требует альтернативу `NativeTemplateTypeData`
  (`EXPECT`): иной `TypeData` — нарушение дискриминатора, пустое имя молча попало бы в артефакт.
- **⚠ Строки — обычный шаблон `Str<Elem, Alloc>`:** C++-имя строки синтезируется ОБЩИМ шаблонным
  механизмом (`CppTypeRenderer`: C++-имя шаблона `trust::TString` из целевого факта + типовые аргументы
  `Str<Elem, Alloc>` → `trust::TString<char, std::allocator<char>>`); отдельного строкового кодека
  (`string_cpp_name`) НЕТ. Сгенерированный класс — `template <class Elem, class Alloc = std::allocator<Elem>> class String`.
- **⚠ `Optional<T>`:** native-template с seed `std::optional`/`<optional>`; рендерится как
  `std::optional<...>`. Для `Optional<std::shared_ptr<...>>`/`Optional<std::unique_ptr<...>>` значение оборачивается явным C++-типом
  внутренней ссылки (optional не конвертирует `T` в ссылочную обёртку неявно).
- **Forward-объявление нативных классов:** C++-struct НЕ эмитится; C++-имя члена — проекция владельца (`obj.name` → `(obj).name`), поле —
  `(obj).field`, конструктор `MyStr(...)` → `std::string(...)`.
- **⚠ Член `::-`-импорта С ТЕЛОМ (member-level export) — OUT-OF-CLASS определение в `.cppt`:** единый
  helper `DeclEmitter::emitNativeClassMemberImplementations` (owner = C++-имя из целевого факта
  class/template; `forwardDeclOnly` — не эмитит); вызывается из алиас-ветки `emitNativeClassWrapper`
  и из `emitPublishedRecordMembers`. Forward-члены нативного интерфейса не эмитятся.
- **C++-имя ссылки — единый источник:** `refTypeCppName(kind, pointee, templateCpp[, deleter])` +
  композиция обёртки `renderCppRefWrapper` (`cpp_type_renderer.hpp`); C++-имя
  шаблона и include вида — целевые факты `target` (`TypeCppFacts::refCppTemplateOf`/`refIncludesOf`), sync
  композируется по РЕАЛЬНЫМ типам реестра, строки имён не передаются.
- **Include значения-функции — целевой факт `target`:** `preprocIncludesOf` берёт его
  через `TargetContract::functionValueIncludes()` ([target.facts-owner]).
- **⚠ include/link namespace-области — не факт типа:** для эмитируемых объявлений их несёт активный
  стек `EmissionAccumulators` (ставит `ScopeIntegrationGuard` в `visit_ScopeBlock`), который
  `collectInclude`/`collectLinkLib` складывает с атрибутами объявления. Для on-use типа (импорт)
  семантика уже материализовала зависимости области в `CppTypeFacts` — кодоген второй раз не выводит.

## Decisions

- **`CppTypeRenderer` и `TypeNameResolver` не сливаются:** это ДВА
  разных владельца. `CppTypeRenderer::render` — ЧИСТАЯ функция `(TypeData + целевые факты) → C++-имя`
  без побочных эффектов и без `CppEmitContext`; её вызывают и там, где нужен только имя (`member_emit`,
  `emit_common`, POD-проверки, unit-тесты). `resolveCppTypeId` — понижение КОНСТРУКЦИЙ языка
  (`Vector`→`std::vector`, `Array`→`std::array`, `Tuple`→`trust::Tuple`, `TypeSet`→`std::variant`,
  `Tensor`→`trust::Tensor`, `Range`→`trust::Range`, native-template) + include-on-use + ICE при нарушении
  контракта + контекст `activeTemplateParams` — требует `CppEmitContext`. Слияние навесило бы сайд-эффекты и
  кодоген-политику на чистую функцию. **Граница держится правилом:** резолвер ОБЯЗАН делегировать имя
  `CppTypeRenderer`, когда для типа есть номинальный факт (simple/function/ref/record/enum/variant/
  template-param/string/native-class); собственное имя он строит ТОЛЬКО для конструкций БЕЗ номинального
  факта (контейнеры/tuple/typeset/tensor/range/native-template). Новый `TypeDataKind` обязан
  классифицироваться обоими слоями (табличный тест `type_name_render_test.cpp`). Оба слоя — в кодогене.

## Relations

- `types` (TypeId/TypeData/ref-виды/реестр), `transpiler/emit` (вызывает `TypeNameResolver`/`TypeIncludeCollector`),
  `runtime` (`trust/type_state.hpp` — identity контракта представления).
