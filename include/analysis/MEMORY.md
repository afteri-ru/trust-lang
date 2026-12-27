# MEMORY.md

> scope: include/analysis
> role: persistent-memory
> last_reviewed: 2026-12-27
> review_period: 30

## Architecture

Контракт анализа для БЭКЕНДОВ и верификатора (header-only): поведенческие режимы компилятора
(`modes.hpp` — `BehavioralModes`, значения `--solver-mode`/`--stack-check`/`-Wsolver-loop`, имена
нативных функций контроля стека), классификация рантайм-проверок (`runtime_checks.hpp` —
`RuntimeCheckKind`, `runtimeCheckOf`) и потребности в runtime-метаданных типа
(`type_check_metadata.hpp` — `RuntimeMetadataNeed`, `runtimeMetadataNeedOf`). Правила анализа живут в
`semantic`, структура тела — в `ir`, символы — в `symbols`.

## Facts and invariants

- **⚠ `builtin_catalog.hpp` — единый нейтральный каталог идентичности встроенных операций ([call.single-entity-and-axes]):**
  `BuiltinOpKind` (`kIntrinsic`/`kRuntimeSymbol`), `IntrinsicId`, `RuntimeSymbolId`,
  `builtinTensorMethodDeclId` / обратный `tensorMethodIdOfDecl`, `builtinStdFormatDeclId`, `ArgumentLowering` (`kDeclared`/`kPassthrough`/
  `kPrintFormatArgs`, `runtimeSymbolArgumentLowering`) и их детерминированные синтетические `DeclId`
  (аналог `Builtin::ID` Clang/`LangItem` Rust). Единый дескриптор `BuiltinCallableDescriptor` (строгий
  sum-type операции + проекции `kind`/`sourceName`/`signature`/`checker`/`lowering` из того же X-macro)
  читается по `DeclId` (`builtinCallableOfDecl`) или по имени (`builtinCallableByName`); name resolution
  материализует его идентичность на `IdentName::resolvedBuiltin`, потребители текст callee не разбирают.
  Tensor-методы и целевая функция `std::format` — синтетические объявления (`CallableOverload` с
  `signatureDependent`), а не `BuiltinOp`. Только
  compile-time seed-метаданные; рантайм-вид операции хранится в записи `BuiltinOp` единого
  `CallableRegistry` (`types`). Целевые C++-факты (C++-символ/заголовки) в каталог не входят ([target.facts-owner]) —
  они у `target`, связь по типизированному id.
- **⚠ Нейтральный каталог операций представления — `representation_operations.hpp` ([representation.operation-catalog]):**
  X-macro `TRUST_REPRESENTATION_OPERATION_TABLE` (`id, name, owner`); `owner` — семантический
  владелец проверки ([codegen.not-validator], до HIR). Требуемые семантические факты каталог не дублирует (их читают
  через аксессоры владельцев — `runtimeCheckOf`, `LogicalConversion`, lowering). Capability-столбцы
  бэкендов (C++ — `target/representation_ops.hpp`, LLVM — `llvmgen/representation_ops.hpp`, SMT —
  `solver/representation_ops.hpp`) ключуются `RepresentationOperation` per-operation. Второго перечня
  операций у бэкенда нет; отсутствие записи в столбце — `FAULT` (fail-closed). Материализованные
  факты AST → операция (единственное сопоставление) — `representation_operation_facts.hpp`
  (`RefTakeExpr::TakeLowering`, `LogicalConversion`, `RuntimeCheckKind`, `RefMakeExpr::MakeLowering`).
  Capability-записи `ResetHandle`/`ResetOptional`/`RefCopyValue`/`CovariantSharedUpcast`/`CovariantPtrUpcast`
  не порождаются отдельным AST-фактом: сброс и ковариантность исполняются через таблицу [reference.operation-contract]
  (`ref_operation`/`ref_conversion`) и столбцы бэкендов; второй факт-маппинг не вводится.

- **⚠ Поведенческие режимы приходят ДАННЫМИ:** значения разрешают владельцы флагов —
  `semantic` (`semantic::behavioralModesFromOptions`: solver/stack-check+RTTI/method-tables/reflection) и
  `transpiler` (`transpiler::codegenModes`: `-foverflow-check`/`-fcomments`/`-Wbacktrace`/`-fmacro-isolation`). Host разрешает
  BASELINE (`semantic`-часть) и передаёт стадиям `StageContext::modes`; свои кодоген-флаги C++-плагин
  применяет САМ (`transpiler::codegenModes`) внутри своей роли. Потребители
  (кодоген, верификатор) НЕ обращаются к `diag::Options`/`FlagKind` — иначе появились бы
  зависимости `transpiler`/`solver` → `semantic`.
- **⚠ `runtime_checks.hpp` — единый предикат «какая проверка нужна узлу»** по ФАКТАМ семантики
  (`Binary::m_overflowCheck`, `RefTakeExpr::m_lowering`), а не по повторному выводу из типов/скоупов.
  Политика (флаги) остаётся у потребителя; проверки, которых у кодогена нет, классификатор НЕ выдумывает.
  Потребители: кодоген/верификатор (`runtimeCheckOf`) и `semantic/verify/function_attrs`
  (`throwsAtRuntime` — «может ли узел бросить», включая `.at()`/any_cast/аллокацию);
  второй классификации «по opcode/Group» быть не должно. **Форма рантайм-защиты арифметики**
  (`ArithmeticGuardForm` kNone/kOverflow) — единый `arithmeticGuardFormOf` (классификация
  `runtimeCheckOf` + политика `-foverflow-check`, включая `++`/`--`); кодоген ветвится по форме,
  а целевой примитив (`TargetContract::cppOverflowBuiltin`) — реализация проверяемой формы.
- **⚠ `type_check_metadata.hpp` — единый вывод потребностей runtime-метаданных из фактов семантики**:
  `RuntimeMetadataNeed` — битовые флаги `descriptor|methods|names` (не взаимоисключающие), `methods`/
  `names` требуют `descriptor`. Источники — `TypeCheckPlan` проверок и `Binary::m_castTarget`
  (рантайм-каст `~>`/`~>?` требует дескриптор цели). Читают кодоген и сборка; второй вывод по `m_op`/`Group` запрещён.
- **⚠ Поведенческие режимы `BehavioralModes` включают runtime-метаданные:** `runtimeTypeInfo`, `methodTables`,
  `reflection` — разрешаются семантикой из её флагов и передаются кодогену как данные (не читать Options).
- **Имена функций контроля стека — из единого реестра интринсиков** (`types/intrinsics.hpp`):
  `analysis::stack_check_fn` — константы-ссылки `intrinsicName(id)`; по ним распознаёт семантика и
  эмитит кодоген (`emitIntrinsic` → `handleStackCheckNative`); отдельных строковых списков нет.

- **⚠ `builtin_class.hpp` — единый предикат «реализация builtin генерирует C++-класс»**
  (`builtinImplGeneratesCppClass`: базисы в синтаксисе или член с телом). Читают семантика (include типа =
  заголовок модуля-владельца) и кодоген (эмиссия класса) — второй копии правила быть не должно.

## Decisions

- Value-типы режимов принадлежат нейтральному компоненту: `transpiler`/`solver` получают данные, не
  завися от анализатора.

## Relations

- `ast` (узлы для `runtimeCheckOf`), `semantic`/`transpiler` (владельцы флагов), `transpiler`/`solver` —
  потребители; `ir` — структура тела, `symbols` — таблица символов.
