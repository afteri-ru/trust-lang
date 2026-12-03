# MEMORY.md

> scope: include/target
> role: persistent-memory
> last_reviewed: 2026-12-01
> review_period: 30

## Architecture

`TargetContract` — per-run владелец целевых C++-фактов (вне языковой модели): `TargetInfo` (целевая
платформа: triple, стандарт C++, features, провайдер сборки), `DeclCppFacts`
(C++-имя/суффикс объявления), `TypeCppFacts` (`TypeId → {cppName, preprocIncludes, libs, cppTemplate}`),
`MethodDelegates` (делегаты нативных методов), таблица рантайм-символов (`runtime_symbols.hpp`).
Порт — `Context::target()`/`Context::declCppFacts()` (невладеющий, внедряет `Pipeline`). Компонент не
зависит от `types`/`ast`.

## Facts and invariants

- **⚠ `TargetInfo` — единственное представление целевой платформы (R1/R37/E20):** значения (triple/стандарт
  C++/features/провайдер/устройство) считаются ОДИН раз при создании контракта
  (`pipeline/run/target_options.hpp` → ctor `TargetContract`) и хранятся у владельца; стадии бэкенда читают
  `BackendRequest::target->targetInfo()`, сборка — `Pipeline::targetContract().targetInfo()`. `TargetInfo::device`
  (cpu|gpu) отражается в generated C++ (`build.conf`, `builddriver`). Копий в
  артефактах/`PipelineOpts` нет; `kDefaultCppStandard` — единственный источник стандарта.
- **⚠ Хранилища целевых фактов НЕ очищаются `TypeSystem::reset()`:** контракт привязан к прогону
  (`Pipeline` создаёт новый `TargetContract` на каждый запуск), а не к реестру типов; `DeclId`/`TypeId`
  детерминированы, повторный прогон переписывает те же ключи. **Следствие:** провайдерские определения
  не «протекают» между запусками, т.к. каждый запуск получает свежий контракт; `reset()` реестра их не
  трогает.
- **⚠ Ширина символа — целевой факт (`TargetContract::charWidthOf`), НЕ `Data` и НЕ `types`:** `Data`
  группы `kChars`/`kStrings` — код семейства; `wchar_t` платформенно-зависим, поэтому ширина считается по
  ЦЕЛЕВОМУ triple (`windows/mingw/cygwin` → 16, иначе 32; пустой triple — хост). Solver читает ширину через
  этот аксессор; при отсутствии C++-реализации — неинтерпретированный сорт (выдуманной ширины нет).
- **⚠ `TypeCppFacts`/`DeclCppFacts`/`MethodDelegates` — единственные владельцы (R1):** адресация тип-фактов —
  по каноническому ключу `TypeStore::cppFactsKeyOf` (чистый предикат в `types`); seed интринсиков засевает
  `Pipeline` из `builtinCppSeed()`, `hasUser` отличает пользовательскую реализацию от seed. Строка seed с
  `cppTemplate` (например `Optional → std::optional`, `#include <optional>`) заполняет `CppTypeFacts::cppTemplate`. Читатели:
  порт кодогена `transpiler/type/TypeCppFactsView` (карта + языковые предикаты адресации) и отдельный путь
  семантики через `Context`. Второго хранилища нет.
- **⚠ Include значения-функции (`std::function`) — целевой факт контракта:** `TargetContract::functionValueIncludes()`;
  кодоген (`TypeCppFactsView::preprocIncludesOf`) читает только этот аксессор.
- **⚠ C++-кодек имени — здесь, а не в языковой модели (R37/R5):** `cppOperatorName` (написание
  `operator<sym>`) — единственная реализация C++-формата оператора; `cppOperatorGlyph` — единственный
  владелец trust-глиф→C++-глиф для инфиксной эмиссии (R1). ЕДИНЫЙ источник обоих — X-macro таблица
  `TRUST_CPP_OPERATOR_TABLE` (`cpp_name.cpp`), перечисляющая ТОЛЬКО операторы, чей C++-spelling отличается
  от `operator<symbol>` (множество операторов — `types`; второй таблицы target не хранит). Аксессоры —
  проекции: `operatorFormGlyph` (глиф `operator<>`; пусто ⇒ делегатор не генерируется) и `infixToken`
  (инфиксный глиф; для `===`/`!==` — встроенный `==`/`!=`, т.к. `operator===` нет). Реализация оператора —
  именованная функция под своим dunder-именем: `cppOperatorImplName(dunder)` — IDENTITY (`_add_`→`_add_`,
  `_floordiv_`→`_floordiv_`; изоляция — `namespace trust`, эмитит кодоген);
  `cppOperatorHasCppForm` — есть ли у оператора C++-аналог (делегатор). Для операторов без C++-аналога
  (`//`/`//=`/`===`/`!==`) `operator…` не генерируется: `cppOperatorName` даёт dunder-имя
  (`_floordiv_`/`_eqexact_`), точка вызова — `trust::<dunder>`.
  `target` не знает `TypeId` (ребро `target→types` не вводится). Генерации суффиксов/манглинга имён
  нет: C++-имена различает C++-ABI.
- **⚠ C++-примитив ПРОВЕРЯЕМОЙ арифметики — здесь (R37):** `cppOverflowBuiltin(ArithOverflowOp)`
  (`__builtin_{add,sub,mul}_overflow`, GCC/Clang) — единственный владелец написания проверяемой формы
  `+ - *`/`+= -= *=`/`++ --` и защиты `INT_MIN / -1`; кодоген не хардкодит builtin. Встроенная
  целочисленная арифметика НЕ перегружаема (C++ не даёт `operator+` для int): примитив реализует ФОРМУ
  (`analysis::arithmeticGuardFormOf`), а не пользовательский оператор; форма — её целевая реализация.
- **⚠ Форма доступа `[]` — целевой факт привязки (R37):** `MethodDelegates` хранит пару
  `{cppName, SubscriptForm}` (`member-method`/`subscript`/`multidim-subscript`/`call`/`free-function`);
  форма выводится из spelling'а делегата (`operator[]`→subscript, `operator()`→call, `seq_at`→free-function,
  иное→member-method). Кодоген печатает форму ИЗ ПРИВЯЗКИ (`subscriptFormOf`) — компиляторных веток по
  виду контейнера нет. `kFreeFunction` = свободная рантайм-функция индексации (`trust::seq_at`,
  проверяемая, отрицательный отсчёт от конца).
- **⚠ Унификация с `:Array` — целевой предикат `TargetContract::isArrayUnifiedTemplate`:** написания
  `std::vector`/`std::array` (mutable/const представление Array) — факт C++-бэкенда (R37); `types`
  орфографию контейнеров не хранит.

## Decisions

- **`TargetContract` — контракт C++-бэкенда, а не «единственной цели навсегда»:** платформенная часть
  (`TargetInfo`: triple/features/provider) отделена от C++-фактов (`DeclCppFacts`/`TypeCppFacts`/
  `MethodDelegates`/runtime symbols). LLVM-бэкенд вводит свой контракт с тем же портом `Context::target()`;
  C++-факты он не наследует (E20/R37).
- Целевые C++-факты вынесены из `types`/`ast` в `target`: языковая модель
  целевых фактов не хранит; `types` не зависит от `target` (R34); C++-рендеринг — `transpiler`.

## Relations

- Порт: `session::Context::target()`; владелец: `pipeline::Pipeline`; читатели: `transpiler`
  (`TypeCppFactsView`), `semantic`.
