# MEMORY.md

> scope: include/transpiler (public API)
> role: persistent-memory
> last_reviewed: 2026-12-29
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
плагина, [builtin.contract-not-implementation]/[target.facts-owner]/[backend.boundary-by-tool]) — и НЕ включает `transpiler/transpiler.hpp`.
Кодоген-флаги режимов (`transpiler::codegenModes`) плагин применяет САМ (host отдаёт baseline-режимы;
host не зависит от наличия C++-плагина). Загрузка — `pipeline/backend_loader.hpp::loadBackendPlugins()`
до первого `Context` (иначе замороженный реестр диагностик → ICE).

Детали эмиссии/типов/модульных юнитов — в `MEMORY.md` internal-подкаталогов `transpiler/*/`.

## Facts and invariants

- **⚠ Перегружаемый `.` (`_dot_`) в `visit_MemberAccess`:** кодоген читает `MemberAccess::selection` (единый факт выбора семантики) и печатает готовый `((obj)._dot_("name"))[ (args) ]` (C++ `operator.` не существует); сам member `_dot_` эмитится именованной функцией (`operatorImplName`), делегатор `operator.` не генерируется.
- **⚠ Рантайм-выбор ([call.runtime-dispatch]) в `visit_MemberAccess`:** при `CallExpr::runtimeDispatch.active()` (`plan.kind` — `kVariant`/`kTypeSet`) кодоген печатает генерируемое ветвление в lambda (`emitRuntimeDispatch`): `:Variant` — `switch (__td.value.index())` + `std::get<I>`, набор-значение — `switch (__td.index())` + `std::get<I>`; реализации — метод или свободная функция/расширение из плана (семантика), получатель вычисляется один раз (`emitSingleEval`). Диспетчер не хранится. Идентичность метода-альтернативы — `RuntimeDispatchAlternative::decl` (`DeclId`) + `methodOwner`; для методов без `DeclId` (builtin/синтетика) имя берётся из `call.m_callee` (строкового `callee` в альтернативе нет).
- **⚠ Свободная функция/расширение через `.` ([call.single-resolver]/[call.single-entity-and-axes]) в `visit_MemberAccess`:** при `CallExpr::selection.axes` = `{kDot, kFunction}` и пустом `methodOwner` (`isFreeExtensionCall`) кодоген печатает `callee(receiver, args...)` по готовому факту семантики: идентичность — `selection.callee` (`CallableId`=`DeclId`); C++-имя и область default-аксессора (native — target-факт, trust — `DeclFacts::functionCppNameOf`/`functionScopeOf`) проецирует общий `projectFreeFunctionCallee` (тот же путь у free-альтернативы плана [call.runtime-dispatch]); аргументы — общий `emitCallArgsWithCasts` (получатель — callResolution.boundArguments()[0], argumentCasts полной арности). Класс получателя не меняется. **⚠ Member-вызов, явная instance-форма и метод-альтернатива [call.runtime-dispatch] используют единую целевую проекцию `ExprEmitter::projectMethodTarget(objType, DeclId, methodOwner)`:** C++-имя/форма (member или свободный делегат `MethodDelegates`, target-кодек имени) — одна точка; имя-ключ берётся из выбранного `CallableId` (spelling объявления через `DeclNodeIndex` либо `DeclCppFacts` для синтетических/builtin), владелец — `CallSelection::methodOwner` / `RuntimeDispatchAlternative::methodOwner` (делегат унаследованного метода на базе), без повторного поиска в `MethodTable`; область default-аксессора свободной функции читается из `DeclFacts::functionScopeOf` (без разбора `::` в `callDefaultScope`/`member_emit`). **Единая проекция callee — `ExprEmitter::projectCallee(selection)`:** свободная функция/расширение (`projectFreeFunctionCallee`), квалифицированный статический член (`<Type>::<member>` через `projectMethodTarget` по `selection.methodOwner`) и неявный вызов метода своего типа из тела (`isImplicitMemberCall(selection)`) — один вход (явная instance-форма и method-альтернативы [call.runtime-dispatch] — `projectMethodTarget`); текст callee и `freeFunctionCppName` в кодогене не участвуют. Тип-уровневые вызовы enum/variant/native/record-static также идут через `projectCallee`; владелец квалифицированного статического вызова — `selection.methodOwner` (семантика, не fallback по тексту). Прямой dunder-вызов свободного оператора (`_add_(a,b)`) распознаётся по типизированному признаку объявления `FuncDecl::m_isOperator` (по `DeclId`), а не разбором spelling. Контракт хешируемости (`std::hash<T>`) читается как факт `TypeReadModel::annotations().hasHashContract`, не поиском метода.

- **⚠ `:Variant`-значение:** тип эмитится `struct V : trust::Variant<V, Alts...> { using Base=...; using Variant=Base::Storage; [константы-члены]; count(); kMemberNames; }`; bare-альтернатива → `trust::None` (языковой unit `:None`, НЕ `std::monostate`). Конструктор альтернативы — `V::make<I>(args)`; извлечение — `std::get<I>((v).value)`; `~` — `(v).value.index()==I` (NominalRuntimeMode::kVariantMemberIndex); печать — helper по `kMemberNames[value.index()]` (prologue/formatter как у enum).
- **⚠ Вход — HIR** (клон AST + lowering): исходная AST не читается/не мутируется; `SemicolonStmt`, метки/goto,
  временные материализованы; MIR не подаётся. Данные анализа — только из полей узлов; `SymbolTable` не
  передаётся.
- **⚠ Одна единица — один транспилятор:** транзиентные факты эмиссии не переживают второй `generate*`;
  повторный вызов — ICE ([transpiler.read-only-accessors]/[fact.owner]).
- **Term-изоляция:** транспилятор не обращается к Term — только `MapperRange`/текст узлов-носителей.
- **⚠ Runtime-дескрипторы — по фактам семантики, а не по виду оператора:** `runtimeMetadataNeedOf`
  над `TypeCheckPlan` и `Binary::m_castTarget` (рантайм-каст `~>`/`~>?`); повторного решения по
  `m_op`/`Group` в кодогене нет.
- **Класс эмитит ЕДИНЫЙ `DeclEmitter::emitCppClass(CppClassSpec)`:** record, обёртка нативного типа и
  генерируемый builtin-класс лишь собирают спеку. Члены — в порядке объявления; доступ — по
  `AstNodeBase::visibility`.
- **⚠ Значение в позиции ссылочной цели оси shared оборачивается ЕДИНЫМ предикатом `needsRefValueWrap`
  (`CppTranspiler`, A2/[fact.owner]):** эмиссию фабрики владеет `CppTranspiler::emitValueForTarget`; все точки
  (возврат/`emitJumpValue`, объявление ref-обёртки/`decl_var_emit`, элемент контейнера, optional-init/assign)
  зовут ТОЛЬКО его. Фабрика — единый словарь по ПОЛНОМУ типу-владельцу `trust::ref_from_value<Owner>`
  (`std::shared_ptr<T>`/`std::unique_ptr<T[,D]>`/`trust::AccessShared<T,P[,I]>`); фактический (производный)
  тип сохраняет `OwnerFactory` (`if constexpr`, без слайсинга) — кодоген вид ссылки не различает.
  Для вложенной ссылки источник, равный pointee (сам ref-вид: `shared<shared<T>> := s`, `shared<weak<T>> := w`),
  — тоже значение → `ref_from_value`; решение — тот же `isRefValueWrapConversion`, что в семантике
  (`needsRefValueWrap`), НЕ копия control block.
  Ковариантный upcast ссылок
  (`shared<D>`→`shared<B>`) — прямая инициализация целевым типом (explicit-ctor).
  **In-place:** если инициализатор — конструкция-конструктор record (`:T(args)`/`T(args)` с
  `selection.effectiveSignature`/`CallExpr` callee-тип), тот же вход эмитит `ref_from_emplace<Owner>`/
  `ref_from_emplace_as<Owner, Actual>` (без временного объекта и копии при пользовательском деструкторе).
- **⚠ Граница нативного вызова (P1-4/TL-0106):** нативный импорт (`isNativeImport`) с объявленным возвратом
  `@[reftype("shared")@] T` — `std::shared_ptr<T>` (фабрики значения — `trust::ref_from_value<Owner>`)
  (`visit_CallExpr`); тип читается из аннотации callee (у `CallExpr::resultType` ref-вид не выставлен).
  `@[reftype("ptr")@] Void` → `void*` (TL-0105).
- **⚠ Объявление user-оператора — реализация + делегатор:** тело оператора эмитится как ИМЕНОВАННАЯ
  реализация под СВОИМ системным именем (dunder `_add_`); `target::cppOperatorImplName` — identity
  (единственный владелец), через `CppEmitContext::operatorImplName`. Свободная реализация изолируется
  `namespace trust` (dunder вне глобальной области), member — в области класса. C++ `operator…`
  (если оператор существует в C++) — тонкий ДЕЛЕГАТОР, вызывающий реализацию (`emitOperatorDelegator`:
  free → `trust::_add_(...)`, member → `this->_add_(...)`); операторы без C++-аналога
  (`//`,`//=`,`===`,`!==`; `target::cppOperatorHasCppForm=false`) делегатора не имеют — только реализация.
  Контракты/инъекции живут в РЕАЛИЗАЦИИ (единственный источник вычисления, [fact.owner]). Диспетчер выражения зовёт
  `CppEmitContext::operatorCppName` (operator… при C++-форме, иначе `trust::<dunder>`).
- **⚠ C++-имя нативной привязки кодоген НЕ хранит:** читается у `target::DeclCppFacts` по `DeclId`;
  предикат `@[matcher@]` резолвит семантика, кодоген по тексту не резолвит ([antipatterns.forbidden]).
- **⚠ Динамический каст `~>`/`~>?` и точный `~~>`/`~~>?` (`ExprEmitter::emitCastOp`):** читает ТОЛЬКО
  `Binary::m_castTarget`/`m_castStatic`/`m_castDowncast`/`m_op` (семантика — владелец). `m_castStatic` →
  `static_cast<T>` (элизия); downcast — `~>` → C++ `dynamic_cast` (подтип), `~~>` → `typeid`-identity (ровно
  тип); иначе `:Any` — `~>` → `trust::anyTypeMatches<T>(v, tid)` (подтип), `~~>` →
  `trust::anyTypeMatchesExactly<T>(v, tid)` (точный тег), затем `v.getAs<T>()`, провал →
  `std::bad_cast`; для `?`-форм (`CastSafe`/`CastExactSafe`) результат — `std::optional<T>` (провал →
  пусто). Целевой C++-тип — `m_names.emitTypeNameForNode(n.m_right)`; `tid` — `runtimeTypeIdLiteral(...)`.
  Своего решения «static/dynamic/exact» кодоген НЕ принимает ([fact.owner]/[fact.single-derivation]).
- **⚠ C++-класс контейнерного инстанса — ЕДИНЫЙ рендер по целевому факту, НЕ спец-ветка по виду:**
  `TypeNameResolver::renderNativeTemplate` печатает имя из `cppTemplate`-факта владельца (`.src` задаёт
  `std::vector`/`std::array`) + аргументы. Отдельного рендерера vector/array нет ([fact.owner]/[target.facts-owner]); инклуды
  `<vector>`/`<array>` — on-use.
- **Наборы типов как ЗНАЧЕНИЕ** кодоген не эмитит — явная ошибка; копий семантических фактов нет
  (форма/тип/имя — через аксессоры `types`, [fact.owner]/[fact.no-ordinal-coupling]).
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

- **⚠ Автоспециализация импортированного `std::hash<T>`:** для trust-record с const-методом `hash(): UInt64` (top-level namespace) кодоген эмитит `namespace std { template <> struct hash<Cpp> { size_t operator()(const Cpp&) const { return value.hash(); } }; }` — дефолтный `Hash = std::hash<K>` в `unordered_map`/`OrderedMap` работает без ручной C++-специализации. Граница native-вызова `shared`: `std::shared_ptr<T>` передаётся напрямую (без адаптера).

- **⚠ C-макросы и генерируемые имена (scoped guard):** `MacroGuard` включается ТОЛЬКО при
  внешнем `@[include]` (не `@trust/`/`@stdlib/`) и при `-fmacro-isolation` (default ON;
  `-fno-macro-isolation` отключает сбор имён, эмиссию pragma и диагностику) и собирает ВСЕ
  эмитируемые trust-идентификаторы
  (top-level объявления, поля, методы, enum-члены, локальные переменные, параметры); исключены
  нативные импорты (их имя — внешний ABI) и `EmbedExpr`. Имя объявления берётся ЕДИНЫМ аксессором
  `declaredNameOf`/`isDeclarationNodeKind` (`ast/decl_name.hpp`) — включая `TypeDecl`
  (`Name ::= :Class/Struct/Enum/alias`), чей LHS не является обходимым ребром Binary. Эмиссия:
  каждый pragma-блок обёрнут в `#if defined(__clang__) || defined(__GNUC__) || defined(_MSC_VER)`
  (на неподдерживаемом компиляторе блок не эмитится вовсе, чтобы не было `#undef` без восстановления):
  `#pragma push_macro`+`#undef` в начале и `#pragma pop_macro` в конце `.cppt`/`.hppt`; вокруг
  `{% ... %}` — точечный pop/push только для пересекающихся имён (`emitEmbedText`) — исходное
  макроокружение C++ сохраняется. Диагностика — `-Wcpp-macro-isolation` (Warning,
  `=error`/`=ignore`), текст указывает `-fno-macro-isolation`.
- **⚠ `_` в позиции значения (none-литерал):** `emitValueForTarget` эмитит `std::nullopt`
  (`Optional`) либо `T{}`-пустую обёртку (`shared`/`weak`/`unique`); `emitJumpValue` для `Void`/
  неизвестного возврата — `return;`, для обёрток — через `emitValueForTarget`.
- **⚠ Weak/Optional-ссылки в кодогене:** ковариантный upcast эмитится для `shared` и `weak`
  (`emitValueForTarget`); `Optional<ref>`-инициализация (`optionalInnerRef`) действует для любого
  `Optional<T>` (в т.ч. без `?`/attr) и оборачивает внутреннюю ссылку явно.

## Relations

- `ast`, `types`, `analysis`, `target` (целевые факты), `session` (порт прогона), `pipeline`; детали —
  `emit/MEMORY.md`, `type/MEMORY.md`, `module/MEMORY.md`.
