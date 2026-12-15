# MEMORY.md

> scope: include/transpiler (public API)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

`CppTranspiler` — единственный публичный API (`transpiler/transpiler.hpp`, флаги — `transpiler/emit/diag.hpp`):
фасад-драйвер (`driver/`), HIR-вход, данные анализа — только из полей узлов. Транспилятор — ТОЛЬКО
кодогенерация (анализ структуры зашит lowering'ом). Конструируется из порта `CodegenServices` (псевдоним
единого порта прогона `RunServices`, `session/run_services.hpp`), собираемого `Pipeline`; поэтому
`session_lib` — PUBLIC-зависимость.

**Реализация — runtime-плагин `libtrust-cpp.so`:** компонент header-only (INTERFACE), а TU транспилятора
собираются в разделяемую библиотеку-плагин (`cmake/backend_targets.cmake`; PIC, проектные статические
либы НЕ линкуются — их символы резолвит host). Host обращается к генератору через **data-level ABI**
`pipeline/backend/backend_abi.hpp` — ролевую таблицу `CppCodegenOps` с единым входом `generatePackage`
(проекция заголовка + пакетная эмиссия `.hppt`/`.cppt`; `bodyMustBeInModuleHeader` — внутренняя политика
плагина, R15/R37/R60) — и НЕ включает `transpiler/transpiler.hpp`.
Кодоген-флаги режимов (`transpiler::codegenModes`) плагин применяет САМ (host отдаёт baseline-режимы;
host не зависит от наличия C++-плагина). Загрузка — `pipeline/backend_loader.hpp::loadBackendPlugins()`
до первого `Context` (иначе замороженный реестр диагностик → ICE).

Детали эмиссии/типов/модульных юнитов — в `MEMORY.md` internal-подкаталогов `transpiler/*/`.

## Facts and invariants

- **⚠ `:Variant`-значение:** тип эмитится `struct V : trust::Variant<V, Alts...> { using Base=...; using Variant=Base::Storage; [константы-члены]; count(); kMemberNames; }`; bare-альтернатива → `trust::None` (языковой unit `:None`, НЕ `std::monostate`). Конструктор альтернативы — `V::make<I>(args)`; извлечение — `std::get<I>((v).value)`; `~` — `(v).value.index()==I` (NominalRuntimeMode::kVariantMemberIndex); печать — helper по `kMemberNames[value.index()]` (prologue/formatter как у enum).
- **⚠ Вход — HIR** (клон AST + lowering): исходная AST не читается/не мутируется; `SemicolonStmt`, метки/goto,
  временные материализованы; MIR не подаётся. Данные анализа — только из полей узлов; `SymbolTable` не
  передаётся.
- **⚠ Одна единица — один транспилятор:** транзиентные факты эмиссии не переживают второй `generate*`;
  повторный вызов — ICE (E6/R1).
- **Term-изоляция:** транспилятор не обращается к Term — только `MapperRange`/текст узлов-носителей.
- **⚠ Runtime-дескрипторы — по фактам семантики, а не по виду оператора:** `runtimeMetadataNeedOf`
  над `TypeCheckPlan` и `Binary::m_castTarget` (рантайм-каст `~>`/`~>?`); повторного решения по
  `m_op`/`Group` в кодогене нет.
- **Класс эмитит ЕДИНЫЙ `DeclEmitter::emitCppClass(CppClassSpec)`:** record, обёртка нативного типа и
  генерируемый builtin-класс лишь собирают спеку. Члены — в порядке объявления; доступ — по
  `AstNodeBase::visibility`.
- **⚠ Значение в позиции ссылочной цели `shared` оборачивается ЕДИНЫМ предикатом `needsSharedWrap`
  (`CppTranspiler`, A2/R1):** эмиссию фабрики владеет `CppTranspiler::emitValueForTarget`; все точки
  (возврат/`emitJumpValue`, объявление ref-обёртки/`decl_var_emit`, элемент контейнера, optional-init/assign)
  зовут ТОЛЬКО его. Для ТОЧНОГО типа (значение pointee) — `Wrapper::from_value(...)`; для ПРОИЗВОДНОГО типа
  (или неизвестного статического) — единый хелпер `trust::shared_wrap<V>(...)`, который в C++
  (`if constexpr`) конструирует ФАКТИЧЕСКИЙ тип (без слайсинга). Для вложенной ссылки источник, равный
  pointee (сам ref-вид: `shared<shared<T>> := s`, `shared<weak<T>> := w`), — тоже значение → `from_value`;
  решение — тот же `isRefValueWrapConversion`, что в семантике (`needsSharedWrap`), НЕ копия control block.
  Ковариантный upcast ссылок
  (`shared<D>`→`shared<B>`) — прямая инициализация целевым типом (explicit-ctor).
  **In-place:** если инициализатор — конструкция-конструктор record (`:T(args)`/`T(args)` с
  `resolvedSignature`/`CallExpr` callee-тип), тот же вход эмитит `from_emplace`/`from_emplace_as<U>`
  (без временного объекта и копии при пользовательском деструкторе).
- **⚠ Граница нативного вызова (P1-4/TL-0106):** нативный импорт (`isNativeImport`) с объявленным возвратом
  `@[reftype("shared")@] T` оборачивается ЕДИНОЙ фабрикой `trust::Shared<T>::from_shared_ptr(...)`
  (`visit_CallExpr`); тип читается из аннотации callee (у `CallExpr::resultType` ref-вид не выставлен).
  `@[reftype("ptr")@] Void` → `void*` (TL-0105).
- **⚠ Объявление user-оператора — реализация + делегатор:** тело оператора эмитится как ИМЕНОВАННАЯ
  реализация под СВОИМ системным именем (dunder `_add_`); `target::cppOperatorImplName` — identity
  (единственный владелец), через `CppEmitContext::operatorImplName`. Свободная реализация изолируется
  `namespace trust` (dunder вне глобальной области), member — в области класса. C++ `operator…`
  (если оператор существует в C++) — тонкий ДЕЛЕГАТОР, вызывающий реализацию (`emitOperatorDelegator`:
  free → `trust::_add_(...)`, member → `this->_add_(...)`); операторы без C++-аналога
  (`//`,`//=`,`===`,`!==`; `target::cppOperatorHasCppForm=false`) делегатора не имеют — только реализация.
  Контракты/инъекции живут в РЕАЛИЗАЦИИ (единственный источник вычисления, R1). Диспетчер выражения зовёт
  `CppEmitContext::operatorCppName` (operator… при C++-форме, иначе `trust::<dunder>`).
- **⚠ C++-имя нативной привязки кодоген НЕ хранит:** читается у `target::DeclCppFacts` по `DeclId`;
  предикат `@[matcher@]` резолвит семантика, кодоген по тексту не резолвит (R53).
- **⚠ Динамический каст `~>`/`~>?` и точный `~~>`/`~~>?` (`ExprEmitter::emitCastOp`):** читает ТОЛЬКО
  `Binary::m_castTarget`/`m_castStatic`/`m_castDowncast`/`m_op` (семантика — владелец). `m_castStatic` →
  `static_cast<T>` (элизия); downcast — `~>` → C++ `dynamic_cast` (подтип), `~~>` → `typeid`-identity (ровно
  тип); иначе `:Any` — `~>` → `trust::anyTypeMatches<T>(v, tid)` (подтип), `~~>` →
  `trust::anyTypeMatchesExactly<T>(v, tid)` (точный тег), затем `v.getAs<T>()`, провал →
  `trust::Error`; для `?`-форм (`CastSafe`/`CastExactSafe`) результат — `std::optional<T>` (провал →
  пусто). Целевой C++-тип — `m_names.emitTypeNameForNode(n.m_right)`; `tid` — `runtimeTypeIdLiteral(...)`.
  Своего решения «static/dynamic/exact» кодоген НЕ принимает (R1/R2).
- **⚠ C++-класс контейнерного инстанса — ЕДИНЫЙ рендер по целевому факту, НЕ спец-ветка по виду:**
  `TypeNameResolver::renderNativeTemplate` печатает имя из `cppTemplate`-факта владельца (`.src` задаёт
  `std::vector`/`std::array`) + аргументы. Отдельного рендерера vector/array нет (R1/R37); инклуды
  `<vector>`/`<array>` — on-use.
- **Наборы типов как ЗНАЧЕНИЕ** кодоген не эмитит — явная ошибка; копий семантических фактов нет
  (форма/тип/имя — через аксессоры `types`, R1/R14).
- **⚠ Суффикс внутреннего ТИПА — `$<enc>` (protected `_::`) / `$$<enc>` (file-private `__::`), разделитель `$` — согласован ВО ВСЕХ формах имени:**
  объявление (`type_decl_emit::emitRecordDecl`, верхнеуровневые enum/variant — `withInternalTypeSuffix`),
  ссылка-имя типа (`cpp_type_renderer::nominalCppName` — суффикс на КАЖДОМ файл-приватном/protected сегменте
  namespace-пути того же модуля) и out-of-class определения вложенных типов (`type_decl_emit::buildNestedTypes`).
  Рассогласование любой пары даёт `undeclared identifier`. `$` выбран как коллизионно-безопасный разделитель
  (нет в имени/`<enc>`; clang без `-pedantic` не предупреждает, gcc — тоже; флаг в build.conf не нужен).
  Признак protected в реестре — `TypeDescriptor::protectedVisibility` (ключ Public/Protected не различает),
  ставится `NamedTypeRegistrar::markProtected` из анализатора по `AstNodeBase::visibility`.
- **Тестовая лента (кодоген):** кодоген проверяется **лёгкими** `--emit-cpp` + `%FileCheck` тестами
  (`test/lit/transpiler/codegen/*`), которые идут всегда. Компиляция/линковка реального C++ — отдельная
  **тяжёлая** фаза: лёгкая emit-часть обязательна и выполняется всегда, тяжёлая (compile+link+run)
  гейтится `%run-if-full` (`TRUST_LIT_FULL`, helper `test/lit/run-heavy.sh`).

## Decisions

- **Временные переменные создаёт ТОЛЬКО анализатор (lowering)** — реальные узлы AST с уникальным именем и
  выведенным типом; исключения: entry в однофайловом режиме, `x :=: _`, постфиксный `x++`/`x--`.
- **Init-условия:** `m_init` эмитится отдельным C++-блоком с вложенным оператором; кодоген временных не
  создаёт, `$^` в init/условии запрещён семантикой.
- **Кодоген НЕ зависит от анализатора:** общие продукты — `include/analysis`; режимы — данными.

- **⚠ Автоспециализация импортированного `std::hash<T>`:** для trust-record с const-методом `hash(): UInt64` (top-level namespace) кодоген эмитит `namespace std { template <> struct hash<Cpp> { size_t operator()(const Cpp&) const { return value.hash(); } }; }` — дефолтный `Hash = std::hash<K>` в `unordered_map`/`OrderedMap` работает без ручной C++-специализации. Граница native-вызова `shared`: возврат — `from_shared_ptr`, аргумент — `.get_shared()`.

- **⚠ C-макросы и генерируемые имена (scoped guard):** `MacroGuard` включается ТОЛЬКО при
  внешнем `@[include]` (не `@trust/`/`@stdlib/`) и собирает top-level trust-идентификаторы
  (объявления/ссылки с валидным module; локальные/параметры/члены и нативные импорты
  исключены, `EmbedExpr` не обходится). Эмиссия: `#pragma push_macro`+`#undef` в начале,
  `#pragma pop_macro` в конце `.cppt`/`.hppt`; вокруг `{% ... %}` — точечный pop/push только для
  пересекающихся имён (`emitEmbedText`) — исходное макроокружение C++ сохраняется. Диагностика —
  `-Wcpp-macro-isolation` (Warning, `=error`/`=ignore`).
- **⚠ Weak/Optional-ссылки в кодогене:** ковариантный upcast эмитится для `shared` и `weak`
  (`emitValueForTarget`); `Optional<ref>`-инициализация (`optionalInnerRef`) действует для любого
  `Optional<T>` (в т.ч. без `?`/attr) и оборачивает внутреннюю ссылку явно.

## Relations

- `ast`, `types`, `analysis`, `target` (целевые факты), `session` (порт прогона), `pipeline`; детали —
  `emit/MEMORY.md`, `type/MEMORY.md`, `module/MEMORY.md`.
