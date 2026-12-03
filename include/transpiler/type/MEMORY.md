# MEMORY.md

> scope: include/transpiler/type
> role: persistent-memory
> last_reviewed: 2026-11-23
> review_period: 30

## Architecture

`TypeNameResolver` — рендеринг C++-имени и проекция контракта; `TypeIncludeCollector` —
include/link/POD-проверки (два соседних владельца без промежуточного фасада). `resolveCppTypeId` диспетчеризует по единственному дискриминатору — альтернативе
`TypeData` (`std::visit`, необработанный вариант не компилируется). `CppTypeRenderer` — номинальный
C++-рендерер (`transpiler/type`, R37): `render(TypeId/QualType)` строит
C++-представление из публичных аксессоров `TypeReadModel` (форма — `types`) и порта целевых фактов
`TypeCppFactsView` (карта фактов из `target` + языковые предикаты адресации `types`).

## Facts and invariants

- **⚠ AST state-поля — `QualType`:** для эмиссии C++-типа (const/type-level) — только QualType-перегрузки
  (`emitTypeName(QualType)`, `CppTypeRenderer::render(QualType)`); `.raw()`/TypeId-перегрузки state НЕ переносят —
  потеря state искажает тип (`:Array^` → `std::array`, а не `std::vector`). Проверка: `transpiler/codegen/array/const.src`.
- **⚠ Тип из аннотации — `std::optional`:** `emitTypeNameForNode` возвращает `nullopt`, когда имени нет
  (нет типа-аннотации) либо аннотация невыразима; во втором случае диагностика выдана, и случаи различаются
  по ней (R9: пустая строка — не признак «нет имени»).
- **⚠ Квалификаторы аннотации/переменной материализованы семантикой:** `IdentType::resolvedState` и
  `VarDecl::inferredType`; кодоген НЕ применяет reftype повторно.
- **C++-имя типа — два слоя (оба в кодогене):** `CppTypeRenderer::render` — НОМИНАЛЬНОЕ имя
  (`types`-данные + факты), `resolveCppTypeId` — кодоген-политику (`std::tuple`/`vector`/`array`, `trust::Tensor`,
  enum/variant, include on-use, диагностика). `resolveViaPrinter` делегирует `CppTypeRenderer`. Диспетчеризация —
  исчерпывающий `std::visit`: новый вариант не компилируется без renderer'а. `CppTypeRenderer::render` — всегда
  qualified; резолвер НЕ манглит вручную. Контракт слоёв — табличный тест `type_name_render_test.cpp`.
- **⚠ namespace-путь кодируется ОДИН раз — на входе `OutputState::namespaceStack`:** элемент стека —
  уже готовый C++-путь (`utils::cppNamespacePath` от trust-текста области, маркеры `::`/пустые сегменты
  отбрасывает сам кодек). `OutputState::qualifiedCppName` только конкатенирует стек с коротким именем;
  отдельного «нормализатора» пути нет (R5: один кодек, одно применение).
- **Граница контракта `trust::Any` — `toRuntimeType`:** элемент несёт `QualType` целиком, identity встроенных
  и прозрачных алиасов — kind-only (`registry_index=0`, слот реестра в рантайме не воспроизводим); у
  номинальных пользовательских типов `registry_index` сохраняется. Невалидный тип элемента — `EXPECT`.
- **Абстрактные `:Tuple`/`:Range`/`:Array` без конкретики** (параметр/поле/возврат без инициализатора) — явная
  диагностика кодогена; с инициализатором — конкретный структурный тип сужением семантики.
- **Нативные шаблоны-типы:** `kNativeTemplate` → `cppTemplate<argsCpp>` + инклуд on-use; тип-конструктор НЕ
  эмитится как C++-функция. `nativeTemplateCppName` требует альтернативу `NativeTemplateTypeData`
  (`EXPECT`): иной `TypeData` — нарушение дискриминатора, пустое имя молча попало бы в артефакт.
- **⚠ `Optional<T>`:** native-template с seed `std::optional`/`<optional>`; рендерится как
  `std::optional<...>`. Для `Optional<Shared/Unique<...>>` значение оборачивается явным C++-типом
  внутренней ссылки (optional не конвертирует `T` в ссылочную обёртку неявно).
- **Forward-объявление нативных классов:** C++-struct НЕ эмитится; C++-имя члена — проекция владельца (`obj.name` → `(obj).name`), поле —
  `(obj).field`, конструктор `MyStr(...)` → `std::string(...)`.
- **C++-имя ссылки/backend — единый источник:** `refTypeCppName(kind, pointee[, deleter])` +
  `refTypeRuntimeIncludes(kind, sync)`; sync композируется по РЕАЛЬНЫМ типам реестра, строки имён не передаются.
- **Include значения-функции — целевой факт `target`:** `preprocIncludesOf` берёт его
  через `TargetContract::functionValueIncludes()` (R37).

## Decisions

- **`CppTypeRenderer` и `TypeNameResolver` не сливаются:** `CppTypeRenderer::render` — номинальные имена,
  `resolveCppTypeId` — кодоген-политика. Новый `TypeDataKind` обязан классифицироваться обоими слоями
  (табличный тест). Оба слоя живут в кодогене (C++-рендеринг вынесен из `types`).

## Relations

- `types` (TypeId/TypeData/ref-виды/реестр), `transpiler/emit` (вызывает `TypeNameResolver`/`TypeIncludeCollector`),
  `runtime` (`trust/type_state.hpp` — identity контракта представления).
