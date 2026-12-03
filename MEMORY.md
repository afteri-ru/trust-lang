# MEMORY.md

> scope: . (root, project-level)
> role: persistent-memory
> last_reviewed: 2026-12-06
> review_period: 30

## Architecture

TrustLang — транспилятор высокоуровневого языка в C++. Архитектура компонентов — в `include/<c>/MEMORY.md`
(корень — публичный API и общие правила; internal-подкаталоги — детали реализации); это единственный
источник истины о компонентах. Пользовательская документация — `docs/content/ru` (первоисточник), `en` —
синхронный перевод.

## Facts and invariants

- **⚠ Вывод возврата лямбды (L1) — в `VarTyper::typeLambdaNode`:** из значений всех `@return` (вложенные
  лямбды не обходятся); нет value-return → Void; смешение value/void, разные типы, unknown, trust-тип —
  явная ошибка. Материализация — в `FuncDecl::m_type` с inferred-битом (единственный владелец; кодоген
  печатает `-> Ret`).
- **⚠ Лямбда: захват/вызов/представление:** захватываются только automatic-локальные/параметры; value-capture
  — копия (C++ `mutable`), ref-capture — view источника. Default-значения в функциональный тип не входят:
  полная арность через значение, опущение — только inline-IIFE; арность/типы IIFE проверяет анализатор.
- **⚠ Функциональный тип `:Function<...>`:** return-first; резолв/построение — `TypeResolution` +
  `getOrCreateFunctionType`; совместимость — `functionValueTypesCompatible` (`types/call`); вызов значения
  проверяет арность/типы (`CallTyper::checkFunctionValueCall`), default-аргументы доступны только у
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
  бэкенды — `ir`/`pipeline`.
- **⚠ Модуль вне C++-ABI:** C++-символ модуль не содержит; C++-имя — единый обратимый кодек
  `utils::encodeIdent`/`decodeIdent`; префиксы путей — тип первого компонента (см. `location/MEMORY.md`,
  `module_loader/path/MEMORY.md`).
- **⚠ Строковые типы: семейство — идентичность, кодек — единый:** группы `kChars`/`kStrings`, где `Data` —
  код семейства (1..6); предикат `types/group.hpp::isCharStringFamilyGroup` — единственный для проверок
  семейства (присваивание/аргумент/литерал коллекции). C++-spelling семейств и runtime-aliases строятся из
  ОДНОГО X-macro перечня `runtime/trust/type_state.hpp::TRUST_STRING_FAMILY_TABLE`. Любая перекодировка — рантайм-примитив
  `@trust/unicode.hpp` (через кодовые точки; строгий контракт: невалидная последовательность — ошибка, без
  U+FFFD). `:Any` хранит все семейства (обобщение по семейству в быстрой ветке `variant`; код 6 (`StrTChar`) — любая из трёх широких форм).
- **⚠ Строковые операторы `+`/`*`/`+=`/`*=` — встроенный примитив строкового ТИПА** (не пользовательский
  `_add_`/`_mul_): `+`/`+=` — конкатенация одного семейства, `*`/`*=` — повторение (строка × целое, порядок
  любой). Семантика — `BinaryTyper::typeStringBinary`; кодоген — `emitStringBinary` (`trust::str_repeat`).
- **⚠ Default-аргументы:** владелец выражения — объявление (`ArgNode::m_value`); метаданные вызова несут
  только `CallableParamInfo::defaultsDecl` (DeclId). Вызов подставляет default в правильный слот
  (`CallExpr::boundArgs` записи `BoundArgument`), кодоген эмитит вызов аксессора в области объявления
  (C++-default = `<accessor>()`); AST в `types` не хранится.

- **⚠ C-enum (`:CEnum`):** отдельный ABI-тип: эмитится `enum <tag> : <integral> { MEMBER = value, ... }` (unscoped, фиксированный underlying), а не `struct : trust::Enum`. `@[export("TAG")]` на объявлении типа задаёт C-тег ТОЛЬКО для `:CEnum` (на прочих типах — прежняя ошибка «does not apply to a type»); владелец тега — `EnumTypeData::cppName`, признак — `EnumTypeData::cAbi`. `:Enum` остаётся C++-обёрткой `trust::Enum` (count/fromName/fromValue), у C-enum хелперов нет.

## Decisions

- **Раскладка компонента: корень — только публичный API.** Детали — в internal-подкаталогах
  (`cmake/internal_dirs.cmake`); гейты среды сборки — `cmake/MEMORY.md` (AGENTS.md §16).
- **Пакеты/`.deb`/VSIX — только в `Release`;** provider-пакеты — отдельные `.trust` в `share/trust`.
- **Пакеты — только исходники; предкомпилированное — кеш прогона.** Версии/зависимости/подписи разрешает
  внешний `trust-pm`; компилятор не гейтит пользовательские пакеты. ABI — только C++/C; числовая
  раскладка типов — контракт представления, версионируемый вместе с компилятором (R48; кеши и артефакты
  действительны только для создавшего их компилятора).
- **Версия по режиму сборки:** `TRUST_VERSION` = SHORT (release) / FULL (dev).
- **Граница оптимизации — приоритет, не запрет (Оси A/B):** машинный middle-end отсутствует; языковой
  уровень (T1 → T2 `std::variant` → T3 `:Any`/`trust::Any`) — часть модели (`optimize`, `types`).
- **Целевая модель включает LLVM-бэкенд:** ABI/layout/mangling делегируются целевому контракту;
  целевые факты — `target` (`ARCHITECTURE.md` R4/R37/E20).
- **Конвейер — данные, не `if`:** `PIPELINE_PHASE_LIST`/`BACKEND_STAGE_LIST` (`pipeline`).
- **Доказательства — слой `verify`:** модель обязательств/`*.trustcert`; решатель — сменный `ProofBackend`.
- **⚠ Один владелец факта — единственный путь вычисления (R1–R51):** одно хранимое представление и один
  аксессор владельца; второе хранилище/ordinal coupling запрещены (`ARCHITECTURE.md` §3).
- **Архитектура ≠ семантика; сборка ≠ проверки:** архитектурные требования проверяются тестами, не
  системой сборки (AGENTS.md §15/§16).
- **Безопасность — обязательное целевое требование (не «zero-cost»-опция):** принцип C++ «нет
  накладных расходов за неиспользуемое» НЕ применяется к надёжности/отсутствию ошибок; гарантии и
  safety-проверки (наблюдаемые, R47/R52) не отключаются/не ослабляются ради удобства или
  производительности; понижение требований — только при доказанной безопасности (SMT/контракты).

## Relations

- Перекрёстные связи — в `MEMORY.md` компонентов. Build-хелперы/CI-гейты — `cmake/MEMORY.md`.
- Компонентные знания обязательны перед планированием: AGENTS.md п.11, `.clinerules/TASK.md`.
