# MEMORY.md

> scope: . (root, project-level)
> role: persistent-memory
> last_reviewed: 2026-12-29
> review_period: 30

## Architecture

TrustLang — компилятор высокоуровневого языка: C++-бэкенд (транспиляция в C++, default) и нативный
LLVM-бэкенд (`llvmgen`, скалярное подмножество без встраиваемого C++). Три бэкенда поставляются как
**runtime-плагины** (`libtrust-cpp-<major>.so`/`libtrust-llvm-<major>.so`/`libtrust-smt-<major>.so` +
versionless симлинки `libtrust-<label>.so`, кладутся РЯДОМ с исполняемыми файлами; загружаются `dlopen`;
host `trustc` не имеет их в DT_NEEDED); `major` = версия компилятора (единая нумерация, [representation.versioned-with-compiler]) — это позволяет
не поставлять ненужный бэкенд (LLVM/SMT — опциональны,
`TRUST_BUILD_LLVM_BACKEND`/`TRUST_BUILD_SMT_BACKEND`, default OFF); ABI разделён по видам внестадийных
операций (дескриптор `BackendAbi` с единым входом `runStage`, `abiRevision`/`abiFingerprint` +
`CppCodegenOps`/`SmtOps`; capability — `BackendCapability`, поставщик разрешается реестром) —
`pipeline/backend/backend_abi.hpp`,
загрузчик —
`pipeline/backend_loader.hpp`. Ни один бэкенд не обязателен: доступность вывода определяется наличием
запрошенного плагина. Идентичность бэкенда — перечисление
`BackendId` (`BACKEND_PLUGIN_LIST` в `pipeline/backend/backend.hpp`; [antipatterns.forbidden] — не по строке). Архитектура компонентов — в `include/<c>/MEMORY.md`
(корень — публичный API и общие правила; internal-подкаталоги — детали реализации); это единственный
источник истины о компонентах. Пользовательская документация — `docs/content/ru` (первоисточник), `en` —
синхронный перевод.

## Facts and invariants

- **⚠ Вывод возврата лямбды (L1) — в `VarTyper::typeLambdaNode`:** из значений всех `return` (вложенные
  лямбды не обходятся); нет value-return → Void; смешение value/void, разные типы, unknown, trust-тип —
  явная ошибка. Материализация — в `FuncDecl::m_type` с inferred-битом (единственный владелец; кодоген
  печатает `-> Ret`).
- **⚠ Лямбда: захват/вызов/представление:** захватываются только automatic-локальные/параметры; value-capture
  — копия (C++ `mutable`), ref-capture — view источника. Default-значения в функциональный тип не входят:
  полная арность через значение, опущение — только inline-IIFE; арность/типы IIFE проверяет анализатор.
- **⚠ Функциональный тип `:Function<...>`:** return-first; резолв/построение — `TypeResolution` +
  `getOrCreateFunctionType`; совместимость — `functionValueTypesCompatible` (`types/call`); вызов значения
  проверяет арность/типы (`CallTyper::typeFunctionValueCall`), default-аргументы доступны только у
  непосредственно объявленной lambda-переменной.
- **⚠ Generic-лямбда / closure-модель:** generic-лямбда имеет собственный НОМИНАЛЬНЫЙ closure-тип
  (`ClosureTypeData{signature, DeclId}`); в C++ он эмитится **именованным closure-классом** с шаблонным
  `operator()` (без `auto` — тип определяет анализатор). Обычная лямбда остаётся
  `FunctionTypeData`/`std::function`. Конверсия generic-closure в `:Function` запрещена (шаблонный
  call-оператор); присваивание между разными лямбдами — несовместимость номинальных типов.
- **⚠ Видимость на сайте импорта — одно правило:** `types/names.hpp` (см. `types/names/MEMORY.md`).
- **⚠ ICE — единый канал `utils/ice.hpp`:** марки и публикация через `ContextProvider::publishIce` в
  `DiagnosticEngine` владельца ДО броска (см. `utils/MEMORY.md`); `EXPECT` — инвариант, `FAULT` —
  невалидные входные данные, тихий fallback запрещён.
- **Принимаемые правила языка с единым владельцем:** переполнение — `semantic/typer` +
  `analysis/runtime_checks.hpp`; проверка типов `~`/`~~`/`<~` — `types/call` + `semantic/typer`;
  встроенный тип — `types` (предобъявление) и `stdlib/core/builtin` (реализация); потоки — launch/применимость
  `semantic/ref/thread_check` + эффекты/авто-атрибуты `semantic/verify/function_attrs`; HIR/MIR, фазы и
  бэкенды — `ir`/`pipeline`; признак «СТАТИЧЕСКИЙ член» (запись `@::name` → `ns::Class::name`) —
  `utils::isStaticName` (единый предикат для семантики членов, кодогена и рефлексии).
- **⚠ Замена члена внешнего класса (member-level export):** член `::-`-ИМПОРТА нативного класса С ТЕЛОМ =
  «реализацию даём мы»; кодоген эмитит OUT-OF-CLASS определение члена в `.cppt` (`DeclEmitter::emitNativeClassMemberImplementations`);
  тело проходит ОБЩИЙ конвейер анализа (ClassDecl пропускается семантическим проходом). Владелец семантики —
  `semantic/decl` (`class_decl_analyzer`), кодогена — `transpiler/type`.
- **⚠ Модуль вне C++-ABI:** C++-символ модуль не содержит; C++-имя — единый обратимый кодек
  `utils::encodeIdent`/`decodeIdent`; префиксы путей — тип первого компонента (см. `location/MEMORY.md`,
  `module_loader/path/MEMORY.md`).
- **⚠ Строковые типы: семейство — идентичность, кодек — единый:** группы `kChars`/`kStrings`, где `Data` —
  код семейства; предикат `types/group.hpp::isCharStringFamilyGroup` — единственный для проверок
  семейства (присваивание/аргумент/литерал коллекции). C++-spelling семейств и runtime-aliases строятся из
  ОДНОГО X-macro перечня `runtime/trust/type_state.hpp::TRUST_STRING_FAMILY_TABLE`. Любая перекодировка — рантайм-примитив
  `@trust/unicode.hpp` (через кодовые точки; строгий контракт: невалидная последовательность — ошибка, без
  U+FFFD). `:Any` хранит все семейства (обобщение по семейству в быстрой ветке `variant`; код 6 (`std::basic_string<TChar>`) — любая из трёх широких форм).
- **⚠ Строковые операторы `+`/`*`/`+=`/`*=` — встроенный примитив строкового ТИПА** (не пользовательский
  `_add_`/`_mul_): `+`/`+=` — конкатенация одного семейства, `*`/`*=` — повторение (строка × целое, порядок
  любой); владелец семантики/кодогена — `stdlib/core/builtin/MEMORY.md` (`BinaryTyper::typeStringBinary` / `emitStringBinary`).
- **⚠ Default-аргументы:** владелец выражения — объявление (`Parameter::m_value`/`CallArgument::m_value`); метаданные вызова несут
  только `CallableParamInfo::defaultsDecl` (DeclId). Вызов подставляет default в правильный слот
  (`CallExpr::boundArgs` записи `BoundArgument`), кодоген эмитит вызов аксессора в области объявления
  (C++-default = `<accessor>()`); AST в `types` не хранится.
- **⚠ Неявный приёмник `$0`:** в теле экземплярного метода доступ к членам текущего объекта — по короткому имени (`field`, `method()`) или через dot-сигил (`.field`, `.method()`); семантика C++: локальный/параметр затеняет член, член затеняет глобал; в статическом методе/лямбде/вне типа — диагностика. Владелец предиката — `NamespaceScope::hasImplicitReceiver()`.
- **⚠ Роль/вид типа — внутренний факт `TypeId`, а не `.src` ([type.role-in-typeid]):** классификация по группе/виду
  (роль контейнера, 1D/ND, символьное семейство) кодируется в `TypeId` (`Group`/`Data`) и НЕ объявляется в
  `.src`. Сравнение с `TypeId` группы допустимо для жёстко привязанных сценариев (авто-каст односимвольной
  строки в `char`, 1D контейнера, N-D тензора) — только через именованный предикат владельца `types`,
  без ad-hoc диспетчеризации по имени/типу в потребителях.
- **⚠ Целевой стандарт C++ ([target.facts-owner]):** уровни — `target/cpp_standard.hpp` (c++11..c++26, единый X-macro),
  stored-значение `TargetInfo::cpp_standard`, нейтральная опция `--cpp-standard`. Каталог фич кодогена —
  `target/cpp_features.hpp` (`requireCppFeature`); декларативное требование объявления — `@[cpp_std("c++NN")@]`
  (`requireDeclaredCppStandard`). Конструкция/объявление, невыразимое под целевым стандартом → ошибка
  `CppStandardTooLow` (fail-closed). Аналог `if consteval`: `@[comptime@]` + cond-маркер `_` (C++23);
  `@[comptime@]` с условием — `if constexpr`. **⚠ Версии стандарта хардкодятся ТОЛЬКО для генератора (его
  генерируемых конструкций — каталог фич); требования заголовков/модулей/библиотек — ТОЛЬКО в `.src`
  моделей (`@[cpp_std@]`/окно `@[include@]`), проверка ДИНАМИЧЕСКИ при загрузке/использовании имени; компилятор-side таблицы
  «заголовок/библиотека → стандарт» нет.** База — минимальный уровень таблицы (`c++11`): требование ≤ базы
  вакуумно и не указывается; глобальная область `:: { ... }` — носитель scope-атрибута `@[cpp_std@]` для
  свободных функций/операторов.

- **⚠ Единая сущность вызова и идентичность ([call.single-entity-and-axes]):** свободная функция, метод, оператор, конструктор, лямбда, интринсик, рантайм-символ, tensor-метод, call-operator типа значения и конструктор альтернативы `:Variant` — одна запись `Callable` в едином `CallableRegistry` по `DeclId` (вид: `CallableOverload` либо `BuiltinOp`; синтетические `DeclId` — из нейтрального каталога `analysis/builtin_catalog.hpp` + `builtinCallOperatorDeclId`/`builtinVariantAlternativeDeclId`; коллизия дискриминатора — FAIL). Формат-вызов — обычный вызов выбранной функции (`std::format` — синтетическое объявление, `trust::formatPrintf`/`trust::formatDynamic` — runtime-символы), формат-строка — обычный аргумент 0; tensor-метод, call-operator и variant-конструктор — обычные синтетические `CallableOverload`-объявления (не `BuiltinOp`). Результат выбора на узле вызова (`CallExpr`, `Binary`/`RefTakeExpr`-оператор, конструктор `DictLiteralNode`) — один `CallSelection` (`callee`, `effectiveSignature`, `axes`, `methodOwner` — владелец метода/квалифицированного статического члена); понижение аргументов вызова (print/format/варargs-runtime) — факт записи `Callable` (`argumentLowering`, единый аксессор `CallableRegistry::argumentLoweringOf`), а не форма вызова. Форма вызова — две ортогональные оси `CallAxes`: `CallSyntax` (direct/dot/explicit-instance/qualified-static/explicit-template), `CallCalleeKind` (function/operator/conversion/constructor/aggregate/indirect; метод — `function` с `methodOwner`; ctor включает альтернативу `:Variant`; `indirect` — callee-выражение: call-operator при валидном callee, иначе косвенный); общий доступ к фактам вызова — `CallSiteView`/`callSiteOf` для `CallExpr`/`Binary`/`RefTakeExpr`/`DictLiteralNode`. Категория callee (intrinsic/runtime-символ) читается из записи `BuiltinOp` по `DeclId` (`builtinOpOf`), а не из осей. Единый дескриптор встроенной операции (`BuiltinCallableDescriptor`: вид/имя/`DeclId`/вид сигнатуры/`ArgumentLowering`/проверочный хук) — единственный источник её описания; поиск имени в name resolution материализует идентичность на `IdentName` (`resolvedBuiltin` для builtin, `resolvedStaticOwner` для владельца квалифицированного члена), потребители читают факты по `DeclId` и не разбирают текст callee. Кодоген проецирует C++-имя по `DeclId` (`projectMethodTarget`/`projectFreeFunctionCallee`/`projectCallee`) и не переразрешает метод/имя по тексту; для value-call (`calleeKind=kIndirect`) печатает callee-выражение.
- **⚠ Представление `:Enum` — производный факт от типа значений (`enumRepresentationOf`, `types`):** машинное целое (`Group::kIntegers|kUnsigned`) → `CPlain` (обычный unscoped `enum TAG : underlying { MEMBER = value, ... }`, тег — trust-имя или `@[export("TAG")@]`), иначе (`Bool`/строки/`Rational`/`Any`) → `Wrapped` (`struct : trust::Enum`). Хранимого признака нет (`EnumTypeData::cAbi` удалён); владелец C-тега — `EnumTypeData::cppName`. `@[export("TAG")@]` на `:Enum` — C-тег (простое имя без `::`, обязателен аргумент); при нецелом `valueType` — конфигурируемая диагностика `EnumExportIntegral` (default Error, `-Wenum-export-integral=ignore` → тег игнорируется, enum остаётся Wrapped); тег (`EnumExportTag`/`EnumExportTagIs`, default Error, отключаемые). Хелперы `count`/`fromName`/`fromValue` есть у обоих представлений: `Wrapped` — методы `trust::Enum`-базиса; `CPlain` — однострочные обёртки в области имени enum (`<Tag>$` namespace; вложенный — статические члены класса-владельца) + ADL `printData`, делегирующие в ЕДИНЫЙ рантайм `trust::enumFromName/enumFromValue/enumNameOf/enumCount` по таблице `trust::EnumMember` (`@trust/enum.hpp`; логика поиска/печати — один раз, без per-member if/сравнений в сгенерированном коде). `is_scoped_enum` = `Wrapped`. Атрибуты `used`/`section` на перечислителе `CPlain` невыразимы — конфигурируемая `EnumMemberAttr` (`-Wenum-member-attr=ignore` → не печатаются).

## Decisions

- **Раскладка компонента: корень — только публичный API.** Детали — в internal-подкаталогах
  (`cmake/internal_dirs.cmake`); гейты среды сборки — `cmake/MEMORY.md` (AGENTS.md §16).
- **Пакеты/`.deb`/VSIX — только в `Release`;** provider-пакеты — отдельные `.trust` в `share/trust`.
- **Пакеты — только исходники; предкомпилированное — кеш прогона.** Версии/зависимости/подписи разрешает
  внешний `trust-pm`; компилятор не гейтит пользовательские пакеты. ABI — только C++/C; числовая
  раскладка типов — контракт представления, версионируемый вместе с компилятором ([representation.versioned-with-compiler]; кеши и артефакты
  действительны только для создавшего их компилятора).
- **⚠ Версия по режиму сборки:** `TRUST_VERSION` = SHORT (release) / FULL (dev); для deb — отдельный
  `TRUST_DEB_VERSION` (release = SHORT; dev = `X.Y.Z~<date>.<hash>`, ниже релиза) — детали в `cmake/MEMORY.md`.
- **⚠ Плагины версионируются версией компилятора ([representation.versioned-with-compiler]):** суффикс файла плагина / версионированный каталог /
  ELF SOVERSION = `TRUST_VERSION_MAJOR`; отдельного ABI-счётчика нет, раскладку интерфейса валидирует
  `struct_size` (fingerprint). Раскладка дистрибутива — LLVM-стиль (один версионированный каталог + симлинки
  в предопределённых местах), детали/инвариант чистоты дерева — `cmake/MEMORY.md`.
- **Граница оптимизации — приоритет, не запрет (Оси A/B):** машинный middle-end отсутствует; языковой
  уровень (T1 → T2 `std::variant` → T3 `:Any`/`trust::Any`) — часть модели (`optimize`, `types`).
- **Целевая модель включает LLVM-бэкенд:** ABI/layout/mangling делегируются целевому контракту;
  целевые факты — `target` (`ARCHITECTURE.md` [fact.delegated]/[target.facts-owner]/[toolchain.outside-pipeline]).
- **Конвейер — данные, не `if`:** `PIPELINE_PHASE_LIST`/`BACKEND_STAGE_LIST` (`pipeline`).
- **Две оси идентичности бэкендов, НЕ один enum:** `BackendId` (загружаемый плагин: `.so`/символ/роль/`BackendOpsKind`) и
  `StageId` (шаг конвейера `Solver/Cpp/Llvm/Verify/Noop`) — разные множества (связь many-to-many: `Smt`-плагин
  обслуживает `Solver` и `Verify`, `Noop` — без плагина); единственная связь — столбец `plugin` строки стадии.
  `BackendAbi::roleOps` — типизированные ролевые таблицы (`CppCodegenOps`/`SmtOps`, доступ `backendOps<T>`/
  `BackendRegistry::requireOps<T>`, без `void*`-каста); `abiFingerprint` строится из `BACKEND_ABI_PAYLOAD_TYPES`;
  `CppCodegenOps` — единый вход `generatePackage` (C++-вывод/проекция заголовка в плагине, [backend.boundary-by-tool]); `SmtOps` —
  `solverRun` + `solverName` (план SMT владеет стадия `Solver`, `Verify` потребляет её артефакт);
  артефакты пишутся host-сервисами (`saveCppAndEmbedSourceMap`/`writeTextArtifact`, [artifacts.source-map]).
- **Доказательства — слой `verify`:** модель обязательств/`*.trustcert`; решатель — сменный `ProofBackend`.
- **⚠ Один владелец факта — единственный путь вычисления:** одно хранимое представление и один
  аксессор владельца; второе хранилище/ordinal coupling запрещены (`ARCHITECTURE.md` §3).
- **Архитектура ≠ семантика; сборка ≠ проверки:** архитектурные требования проверяются тестами, не
  системой сборки (AGENTS.md §15/§16).
- **⚠ Классы C++ stdlib — canonical std-идентичность:** при наличии прямого std-аналога тип имеет
  каноническое C++-имя и полный C++ ABI (базовый класс/шаблон со списком методов без обёрток; ошибки —
  стандартные исключения). TrustLang-алиасы (`Vector`, `Array`, `Optional`, `Complex32`, `Exception`,
  `Byte`, `Word`, `DWord`, `Single`, `Double`, `Dictionary`, …) — вторые имена того же `TypeId`, объявляемые
  в `.src`/ядре; в примерах и документации — канонические std-имена. Встроенные шаблоны (`std::basic_string`,
  `std::vector`, `std::array`, `std::optional`, `std::span`, `std::complex`, `std::atomic`, `std::pair`,
  `std::tuple`) — builtin/`.src`-маркер/seed в `types` + интерфейс и C++-имя из `.src`. **⚠ Низкоуровневый
  const типового аргумента (`:T^` → identity `const T`, бит 26 TypeKind) — единственный способ выразить
  `std::pair<const K,V>` и `std::span<const Elem>`; в позициях значения const затухает (decay).**
  `std::span<Elem>` — мутабельный (полный ABI), read-only-срез — `std::span<Elem^>`; `std::map`/`unordered_*`
  `value_type` = `std::pair<const K,V>` (helper `MapValue` удалён); `std::atomic<T>` — в `std:: {}`
  (`Atomic`/`atomic` — вторые имена); `std::chrono::<clock>::time_point` — член-тип часов; распределения
  `<random>` (`uniform_int_distribution<T>`/`uniform_real_distribution<T>`) — шаблоны. `:Tuple` — языковой
  именованный кортеж (trust-идентичность, C++-генерация `std::tuple<...>`), НЕ алиас `std::tuple<T...>`
  (позиционный C++-шаблон — отдельный тип). Trust-идентичность остаётся только у типов без прямого
  std-аналога (`Dict`, `OrderedMap`, `Range`, `BigInteger`, `Rational`, `Tensor`, `Iterator`, `IntrusivePtr`,
  `AccessShared`, потоки/async-слой — только TrustLang, без C++-интеропа) или функционально более широких
  (`Any`/`Variant`/`MetaInfo`/`TypeInfo` — шире прямых аналогов `std::any`/`std::variant`/`std::meta::info`/`std::type_info`);
  `:Enum` с целочисленными значениями генерирует C++ `enum`).
  Форматирование: `std::format`/динамическая format-строка → `std::format_error`, printf-стиль →
  `std::runtime_error`. Таблица — `docs/content/ru/docs/types/concept.md`. **C++11-fallback `std::optional`/`std::expected`:** под C++11/14 (optional) и C++11..20 (expected) std-типов нет — тот же `TypeId` связывается с trust-реализацией (`trust::Optional`/`trust::Expected`, companion `@stdlib/builtin/{optional,expected}.hpp`) через `@_OPTION_SWITCH_` по `@_TARGET_CPP_STANDARD_` в `.src`; под C++17+/C++23+ — строго `std::optional`/`std::expected` (полный ABI). Кодоген не хардкодит `std::optional`/`std::nullopt` — единые аксессоры `optionalTemplateCpp`/`optionalTypeCpp`/`optionalNulloptCpp` (`emit_common.hpp`). `std::expected`/`std::bitset<N>`/`std::valarray<T>` — модули `stdcpp/{expected,bitset,valarray}.src`; `trust/checked_cast.hpp` C++11-совместим.
  **C++11-fallback прочих std-сущностей (тот же `TypeId`, companion-заголовок + `@_OPTION_SWITCH_`):** `std::string_view`→`trust::StringView`, `std::span`→`trust::Span`, `std::format`/`std::format_error`→`trust::format`/`trust::FormatError` (поля `{}`/`{N}`, спецификатор формата — fail-closed; литеральный формат-вызов идёт через `trust::format` под <c++20; `formatDynamic`/`@print` остаются C++20), `std::filesystem`→`trust::Path`/`trust::FilesystemError`/`trust::fs*` (POSIX). Прямые std-классы добавлены: `std::ratio` (`ratio.src`), `std::chrono::duration`+типовые длительности (`chrono.src`), `std::numeric_limits<T>` (`limits.src`), `std::exception_ptr`/`current_exception`/`rethrow_exception` (`exception.src`), `std::reference_wrapper`/`ref`/`cref` (`functional.src`). Потоки/async/синхронизация — trust-идентичность by design (уровень языка); streams и `std::initializer_list` не вводятся; исторический блог не переводится.
- **Безопасность — обязательное целевое требование (не «zero-cost»-опция):** принцип C++ «нет
  накладных расходов за неиспользуемое» НЕ применяется к надёжности/отсутствию ошибок; гарантии и
  safety-проверки (наблюдаемые, [target.executability]/[safety.observability]) не отключаются/не ослабляются ради удобства или
  производительности; понижение требований — только при доказанной безопасности (SMT/контракты).

## Relations

- Перекрёстные связи — в `MEMORY.md` компонентов. Build-хелперы/CI-гейты — `cmake/MEMORY.md`.
- Компонентные знания обязательны перед планированием: AGENTS.md п.11, `.clinerules/TASK.md`.
