# MEMORY.md

> scope: include/target
> role: persistent-memory
> last_reviewed: 2026-12-22
> review_period: 30

## Architecture

`TargetContract` — per-run владелец целевых C++-фактов (вне языковой модели): `TargetInfo` (целевая
платформа), `DeclCppFacts`
(C++-имя/суффикс объявления), `TypeCppFacts` (C++-имя/include/libs/шаблон и поля стандарта, материализуемые
из `@[cpp_std@]` объявления типа и проверяемые ON-USE кодогеном, не на загрузке модуля),
`MethodDelegates` (делегаты нативных методов), `ParsedTriple` (`target/triple.hpp`), таблица рантайм-символов (`runtime_symbols.hpp`),
общий разбор C++-имени (`cpp_name_parts.hpp` — `splitCppName`/`namespacesToOpenForFullName`/`requiresCppLinkage`, используется семантикой и кодогеном).
Порт — `Context::target()`/`Context::declCppFacts()` (невладеющий, внедряет `Pipeline`). Компонент не
зависит от `types`/`ast`.

## Facts and invariants

- **⚠ Рантайм-символы: языковая идентичность и целевая проекция разделены ([target.facts-owner]/[call.single-entity-and-axes]):** `RuntimeSymbolId`,
  имя в trust-коде и синтетический `DeclId` принадлежат нейтральному каталогу `analysis/builtin_catalog.hpp`;
  `target/runtime_symbols.hpp` владеет только целевыми C++-фактами (C++-символ, include-заголовки),
  ключ — типизированный `RuntimeSymbolId` (не ordinal, [fact.no-ordinal-coupling]; покрытие проверяется compile-time `static_assert`).
  Кодоген получает C++-имя по `DeclId` через запись `BuiltinOp` (`CallableRegistry::builtinOpOf`) →
  `RuntimeSymbolId` → `runtimeSymbolName`; второй копии C++-имени в `DeclCppFacts` нет ([fact.owner]).
- **⚠ Узкий C++-класс строки (`std::string`) — целевой факт `target/cpp_string_class.hpp::isCppNarrowStringClass`;**
  семантика не хардкодит C++-орфографию ([target.facts-owner]).
- **⚠ [representation.operation-catalog]: C++-столбец операций представления — `target/representation_ops.hpp`:** ключ —
  `RepresentationOperation` нейтрального каталога `analysis/representation_operations.hpp` (второго перечня
  операций нет), per-operation запись поддержки (`cppRepresentationSupported`, все операции поддержаны);
  недостающая запись — `FAULT`; `ref_emit` проверяет поддержку через `EXPECT`. Целевые факты
  (стандарт/рантайм-символ) принадлежат владельцам (`target/cpp_features.hpp`, `target/runtime_symbols.hpp`,
  `semantic/verify/representation_checks`) и в столбце не дублируются. `analysis` не линкует `ast_lib`, а
  `target` включает только leaf-каталог (`representation_operations.hpp`), поэтому `target→analysis` не
  создаёт зависимости от `ast`/`types`.
- **⚠ `DeclCppFacts` неизменяем после назначения (D1):** `setCppName`/`setCppAliasName`; также хранит
  обязательные `#include`-директивы целевой функции (`requiredIncludesOf`, напр. `std::format` →
  `#include <format>`) — целевой факт, не языковая модель.
  повтор только с тем же значением; иная перезапись — `EXPECT` (ICE), а не тихая подмена символа.
- **⚠ C++-факты вида ссылки (`RefType`) — `target` ([target.facts-owner]):** `RefCppFacts` (шаблон-обёртка + include)
  засеваются `Pipeline` из `builtinRefCppSeed()` (ключ — `RefType` из `trust/type_state.hpp`;
  seed-проекции `cppTypeFactsFromSeed`/`seedBuiltinRefCppFacts` — единая точка для боевого и тестового
  засева); кодоген читает `TypeCppFacts::refCppTemplateOf`/`refIncludesOf` (через `TypeCppFactsView`),
  в `types` строк C++-имён обёрток нет. `refTypeCppName` получает `templateCpp` от вызывающего.

- **⚠ Ширина символа и triple — целевые факты `TargetContract` ([fact.owner]/[target.facts-owner]):** `TargetContract` считает ОДИН раз
  `ParsedTriple` (`target/triple.hpp`: `llvm::Triple` — нормализация/arch/os/env; host при пустом
  `TargetInfo::triple` — `llvm::sys::getDefaultTargetTriple`). Ширина `wchar_t` — `TargetContract::osWcharWidth()`
  (Windows 16 / прочие 32 из единой X-macro `TRUST_TARGET_OS_TABLE`); `charWidthOf` читает её. Потребитель
  `syntax` НЕ классифицирует triple: `Context::targetOs/targetArch/targetTriple` отдают готовые строки, `@_TARGET_*`
  — проекции; классификация платформы — только здесь (второго хранилища/windows-детекции нет).
- **⚠ `TargetInfo` — единственное представление целевой платформы ([fact.owner]/[target.facts-owner]/[toolchain.outside-pipeline]):** значения (triple/стандарт
  C++/features/провайдер/устройство) считаются ОДИН раз при создании контракта
  (`pipeline/run/target_options.hpp` → ctor `TargetContract`) и хранятся у владельца; стадии бэкенда читают
  `RunServices::target().targetInfo()`, сборка — `Pipeline::targetContract().targetInfo()`. `TargetInfo::device`
  (cpu|gpu) отражается в generated C++ (`build.conf`, `builddriver`). Копий в
  артефактах/`PipelineOpts` нет; `kDefaultCppStandard` — единственный источник стандарта.
- **⚠ Хранилища целевых фактов НЕ очищаются `TypeSystem::reset()`:** контракт привязан к прогону
  (`Pipeline` создаёт новый `TargetContract` на каждый запуск), а не к реестру типов; `DeclId`/`TypeId`
  детерминированы, повторный прогон переписывает те же ключи. **Следствие:** провайдерские определения
  не «протекают» между запусками, т.к. каждый запуск получает свежий контракт; `reset()` реестра их не
  трогает.
- **⚠ Ширина символа — целевой факт (`TargetContract::charWidthOf`), НЕ `Data` и НЕ `types`:** `Data`
  группы `kChars`/`kStrings` — код семейства; `wchar_t` платформенно-зависим (ширина — см. буллет о triple
  выше). Solver читает ширину через этот аксессор; при отсутствии C++-реализации — неинтерпретированный
  сорт (выдуманной ширины нет).
- **⚠ `TypeCppFacts`/`DeclCppFacts`/`MethodDelegates` — единственные владельцы ([fact.owner]):** адресация тип-фактов —
  по каноническому ключу `TypeStore::cppFactsKeyOf` (чистый предикат в `types`); seed интринсиков засевает
  `Pipeline` из `builtinCppSeed()`, `hasUser` отличает пользовательскую реализацию от seed. Строка seed с
  `cppTemplate` (например `allocator → std::allocator`, `#include <memory>`) заполняет `CppTypeFacts::cppTemplate`. Читатели:
  порт кодогена `transpiler/type/TypeCppFactsView` (карта + языковые предикаты адресации) и отдельный путь
  семантики через `Context`. Второго хранилища нет. `DeclCppFacts` также владеет целевым фактом
  `bodyInHeader` («тело free-функции обязано быть в заголовке модуля»): вычисляется ОДИН раз
  C++-бэкендом (правило `bodyMustBeInModuleHeader`) при построении проекции заголовка (`pipeline`),
  читается эмиссией заголовка (C++-плагин) через `bodyInHeaderOf` ([fact.single-derivation]/[backend.no-reanalysis]; второго пересчёта нет).
- **⚠ Include значения-функции (`std::function`) — целевой факт контракта:** `TargetContract::functionValueIncludes()`;
  кодоген (`TypeCppFactsView::preprocIncludesOf`) читает только этот аксессор.
- **⚠ C++-кодек имени — здесь, а не в языковой модели ([target.facts-owner]/[fact.canonicalizer]):** `cppOperatorName` (написание
  `operator<sym>`) — единственная реализация C++-формата оператора; `cppOperatorGlyph` — единственный
  владелец trust-глиф→C++-глиф для инфиксной эмиссии ([fact.owner]). ЕДИНЫЙ источник обоих — X-macro таблица
  `TRUST_CPP_OPERATOR_TABLE` (`cpp_name.cpp`), перечисляющая ТОЛЬКО операторы, чей C++-spelling отличается
  от `operator<symbol>` (множество операторов — `types`; второй таблицы target не хранит). Аксессоры —
  проекции: `operatorFormGlyph` (глиф `operator<>`; пусто ⇒ делегатор не генерируется) и `infixToken`
  (инфиксный глиф; для `===`/`!==` — встроенный `==`/`!=`, т.к. `operator===` нет). Реализация оператора —
  именованная функция под своим dunder-именем: `cppOperatorImplName(dunder)` — IDENTITY (`_add_`→`_add_`,
  `_floordiv_`→`_floordiv_`; изоляция — `namespace trust`, эмитит кодоген);
  `cppOperatorHasCppForm` — есть ли у оператора C++-аналог (делегатор). Для операторов без C++-аналога
  (`//`/`//=`/`===`/`!==`) `operator…` не генерируется: `cppOperatorName` даёт dunder-имя
  (`_floordiv_`/`_eqexact_`), точка вызова — `trust::<dunder>`. То же у перегружаемого `.`
  (`_dot_`): в C++ `operator.` не существует — строка таблицы `O(spell::kMember, "_dot_", "", "")`,
  эмитится именованный вызов `(obj)._dot_("name")`.
  `target` не знает `TypeId` (ребро `target→types` не вводится). Генерации суффиксов/манглинга имён
  нет: C++-имена различает C++-ABI.
- **⚠ C++-примитив ПРОВЕРЯЕМОЙ арифметики — здесь ([target.facts-owner]):** `cppOverflowBuiltin(ArithOverflowOp)`
  (`__builtin_{add,sub,mul}_overflow`, GCC/Clang) — единственный владелец написания проверяемой формы
  `+ - *`/`+= -= *=`/`++ --` и защиты `INT_MIN / -1`; кодоген не хардкодит builtin. Встроенная
  целочисленная арифметика НЕ перегружаема (C++ не даёт `operator+` для int): примитив реализует ФОРМУ
  (`analysis::arithmeticGuardFormOf`), а не пользовательский оператор; форма — её целевая реализация.
- **⚠ Форма доступа `[]` — целевой факт привязки ([target.facts-owner]):** `MethodDelegates` хранит пару
  `{cppName, SubscriptForm}` (`member-method`/`subscript`/`multidim-subscript`/`call`/`free-function`);
  форма выводится из spelling'а делегата (`operator[]`→subscript, `operator()`→call, `seq_at`→free-function,
  иное→member-method). Кодоген печатает форму ИЗ ПРИВЯЗКИ (`subscriptFormOf`) — компиляторных веток по
  виду контейнера нет. `kFreeFunction` = свободная рантайм-функция индексации (`trust::seq_at`,
  проверяемая, отрицательный отсчёт от конца).
- **⚠ Унификация с `:Array`/`:Vector` — через `.src`-алиас (НЕ по C++-имени):** написания `std::vector`/
  `std::array` задаёт `.src` (`cppTemplate`), а ЕДИНСТВЕННЫЙ путь сведения `std::vector<T>` ≡ `:Vector<T>` —
  `.src`-алиас `:std::vector ::- :Vector;` (`stdcpp/vector.src`). Резолверных спец-веток по `cppTemplate` нет;
  сравнение по целевому C++-имени запрещено (§3.C).
  `types` орфографию контейнеров не хранит.
- **⚠ Целевой стандарт C++ — уровни из `target/cpp_standard.hpp` ([fact.owner]/[target.facts-owner]):** X-macro таблица
  `TRUST_CPP_STANDARD_TABLE` (c++11..c++26) — ЕДИНСТВЕННЫЙ источник enum `CppStandard`, написания
  (`cppStandardSpelling`) и порядка (`cppStandardAtLeast`); `parseCppStandard` — парсер, `nullopt` при
  неизвестном. Stored value — строка `TargetInfo::cpp_standard` (round-trip в `build.conf -std=`),
  дефолт `kDefaultCppStandard` = `cppStandardSpelling(kDefaultCppStandardLevel)` (не дублируется).
  `TargetContract::cppStandardLevel()/supportsCppStandard()` — предикаты. Опция драйвера `--cpp-standard`
  заполняет `TargetInfo` (`target_options.hpp`, FAULT при неизвестном).
  **База (floor) — минимальный уровень таблицы (`c++11`):** ниже неё целевой стандарт не опускается
  (`--cpp-standard` валидирует уровни таблицы), поэтому требование ≤ базы вакуумно (`supportsCppStandard(Cpp11)`
  всегда истинно) и в `.src` не указывается; отсутствие `@[cpp_std@]`/окна = «нет требований выше базы».
  Явный `@[cpp_std("c++11")]` осмыслен только как понижение унаследованного требования.
- **⚠ Версии стандарта хардкодятся ТОЛЬКО для генератора ([fact.owner]/[target.facts-owner]):** каталог «генерируемая конструкция →
  мин. стандарт» — `target/cpp_features.hpp` (`CppFeature`, ЕДИНСТВЕННЫЙ источник). Требования
  стандарта у ВСЕГО ОСТАЛЬНОГО (заголовки/модули/библиотеки) объявляются ТОЛЬКО в `.src` соответствующих
  моделей через `@[cpp_std(...)@]` и проверяются ДИНАМИЧЕСКИ при загрузке/использовании имени. Таблицы
  «заголовок/библиотека → стандарт» в компиляторе НЕТ (запрещена).
- **⚠ Каталог фич и декларативное требование стандарта (`target/cpp_features.hpp`, [target.facts-owner]):** X-macro
  `TRUST_CPP_FEATURE_TABLE` (CppFeature→min standard) — ЕДИНСТВЕННЫЙ источник (`cppFeatureMinStandard`).
  Внутренние конструкции кодогена (IfConsteval=C++23, StdFormat=C++20) и ПОЛЬЗОВАТЕЛЬСКОЕ/стандартное
  требование `@[cpp_std("c++NN")@]` проверяет `semantic/verify/representation_checks` ([codegen.not-validator]); диагностики —
  `SemanticCppStandardTooLow`/`SemanticCppStandardRemoved` (Error, fail-closed). Проверка `@[cpp_std@]` — на
  сайте вызова функции (в т.ч. нативный импорт) и при использовании типа. Кодоген лишь не эмитит метод с
  `@[cpp_std@]` выше целевого (`CppEmitContext::declaredCppStdOf`).

- **⚠ Окно целевого стандарта у `@[include@]` + авто-вывод `@[cpp_std@]` (`target/cpp_include.hpp`, [target.facts-owner]):**
  `@[include("hdr"[, "min"[, "removed"]])@]` — запись заголовка с ОКНОМ `[min,removed)` целевого стандарта:
  `#include` эмитится только если target ∈ окна (`cppIncludeActiveAt`; гейт — единый `recordRequiredInclude`
  и точки чтения атрибута: `TypeIncludeCollector::collectInclude`, `ScopeIntegrationGuard`, `namespace_scope`
  (per-scope), `class_decl_analyzer`/`type_decl_analyzer`). Явный `@[cpp_std@]` объявления ПЕРЕБИВАЕТ; при его
  отсутствии окно ВЫВОДИТСЯ из `@[include@]` (`effectiveDeclStdWindow`) — дублирование `@[include@]+@[cpp_std@]`
  не нужно. **Распространение с области** (`ast::term_to_ast::propagateScopeStdAttributes`) учитывает И
  `cpp_std`, И include-окно области (`effectiveDeclStdWindow`): собственное окно объявления (любое из двух)
  не перезаписывается унаследованным; глобальная область `:: { ... }` — штатный носитель scope-атрибута для
  свободных функций/операторов глобального уровня. Проверка `@[cpp_std@]` — на сайте вызова функции/оператора
  (`representation_checks`, включая операторный `CallSelection`) и при использовании ТИПА — ТОЛЬКО при
  использовании: на интерфейсном проходе (`EmitModeState::interfaceEmit`, header-проход `generateHeaderToFile`)
  НЕ выполняется, иначе ре-экспорт c++20-типа (`\std();` с `Iterator`/`AsyncTask`) отвергал бы программу под
  младшим стандартом ([target.facts-owner]).

## Decisions

- **`TargetContract` — контракт C++-бэкенда, а не «единственной цели навсегда»:** платформенная часть
  (`TargetInfo`: triple/features/provider) отделена от C++-фактов (`DeclCppFacts`/`TypeCppFacts`/
  `MethodDelegates`/runtime symbols). LLVM-бэкенд вводит свой контракт с тем же портом `Context::target()`;
  C++-факты он не наследует ([toolchain.outside-pipeline]/[target.facts-owner]).
- Целевые C++-факты вынесены из `types`/`ast` в `target`: языковая модель
  целевых фактов не хранит; `types` не зависит от `target` ([component.acyclic-graph]); C++-рендеринг — `transpiler`.

## Relations

- Порт: `session::Context::target()`; владелец: `pipeline::Pipeline`; читатели: `transpiler`
  (`TypeCppFactsView`), `semantic`.
