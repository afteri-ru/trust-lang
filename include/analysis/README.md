# Analysis - контракт анализа для бэкендов

## Назначение

Header-only контракт между анализатором и его потребителями-бэкендами: поведенческие режимы
компилятора, классификация рантайм-проверок и нейтральный каталог операций представления ([representation.operation-catalog]).
Правила анализа — `semantic`, структура тела — `ir`, символы и видимость — `symbols`.

## Состав

- **`modes.hpp`** - `BehavioralModes`, `SolverMode`, `StackCheckMode`, `SolverLoopMode`, имена нативных
  функций контроля стека и чистые предикаты. Владелец `FlagKind` — `semantic`; значения разрешаются им
  (`semantic::behavioralModesFromOptions`) и передаются как ДАННЫЕ.
- **`builtin_catalog.hpp`** - нейтральный каталог идентичности встроенных операций (`BuiltinOpKind`,
  `IntrinsicId`, `RuntimeSymbolId`, `builtinStdFormatDeclId`, tensor-методы, синтетические `DeclId`; seed для
  `CallableRegistry`). Целевые C++-факты (C++-символ/заголовки) — `target`, не здесь.
- **`representation_operations.hpp`** - `RepresentationOperation`/`RepresentationOwner`,
  `representationOperationInfo`: единый каталог операций представления (имя контракта и владелец
  семантической проверки); бэкенды имеют per-operation capability-столбцы.
- **`representation_operation_facts.hpp`** - отображение материализованных фактов AST на операцию каталога.
- **`runtime_checks.hpp`** - `RuntimeCheckKind`/`runtimeCheckOf(node)`: единый предикат «какая
  рантайм-проверка нужна узлу» (переполнение по `Binary::m_overflowCheck`, деление/остаток на ноль,
  разыменование null по `TakeLowering`). Кодоген и верификатор не выводят это повторно.
- **`throwsAtRuntime(node)`** - единый предикат «может ли узел бросить»: объединяет `runtimeCheckOf`
  с языковыми источниками (индексация `.at()`, распаковка any_cast, аллокация `Append`). Потребитель —
  `semantic/verify/function_attrs` (эффекты тела); второй классификации по виду узла быть не должно.

## Принцип

Компонент расположен НИЖЕ `semantic` и `transpiler`: кодогенерация получает режимы данными и не зависит
от анализатора и от `diag::Options`.
