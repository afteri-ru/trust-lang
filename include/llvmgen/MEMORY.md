# MEMORY.md

> scope: include/llvmgen (public API)
> role: persistent-memory
> last_reviewed: 2026-12-15
> review_period: 30

## Architecture

`llvmgen` — нативный LLVM-бэкенд: фасад `llvmgen/llvmgen.hpp` (`emitIr`, `emitObject`,
`mangleFunction`), диагностики владельца — `llvmgen/diag.hpp` (`Unsupported`, `Codegen`).
Две цели компонента: статический `llvmgen_lib` (HIR-понижение через `impl/codegen.cpp`,
линкуется в `trustc`) и SHARED `trust_llvm` (`libtrust-llvm.so` — `impl/llvm_bridge.cpp`,
`impl/object_emit.cpp`, `impl/mangle_service.cpp`; только LLVM/Clang, без проектных статических
библиотек). Граница между ними — plain-API мост `impl/llvm_bridge.hpp` (`IrBridge`, только
std-типы). Стадия конвейера — `pipeline/backend/backend_llvm.cpp`.

## Facts and invariants

- **⚠ Классификация типов — по `TypeId`, НЕ по строковым именам типов (R1/R39):** тип возврата берётся
  из семантически материализованной аннотации (`IdentType::resolvedState`/`resolvedTypeId`),
  скалярный вид — сравнением канонических `TypeId` (через `TypeReadModel::store().desugaredTypeId`
  и `getType(type::...)`) и группы `groupOf == Group::kVoid`. Совместимость литерала/возврата
  проверяет семантика (R39): бэкенд не пересчитывает конверсии (литерал `0` — `Int8`, допустимо
  расширяется до `Int32`).
- **⚠ Только `HIR` — вход lowering'а** (R39): бэкенд читает HIR и `RunServices`, не резолвит
  семантику повторно.
- **⚠ Triple — единственный источник `TargetContract::effectiveTriple()`:** стадия читает целевой
  контракт (`BackendRequest::target`), передаёт effective triple в `emitIr`/`emitObject`; хост
  в `llvmgen` не вычисляется повторно.
- **⚠ Манглинг имён C++-рантайма — только через Clang** (`MangleContext`): ручного Itanium-манглера
  нет; имя обязано совпадать с рантайм-архивом `libtrust_llvm_rt.a` (C++-шим, собирается Clang
  при сборке компилятора; `trust/llvm_runtime.h`). Ошибка парсинга/манглинга — `nullopt` +
  диагностика `Codegen`, не ICE.
- **⚠ `libtrust-llvm.so` не линкует проектные статические библиотеки:** только LLVM/Clang, иначе
  дублируется состояние `diag`/AST между `.so` и исполняемым файлом (и возникает требование PIC
  ко всем компонентам). Связь со снижением — через std-only `IrBridge`.
- **⚠ Встраиваемый C++ и ручные (source-level) атрибуты не поддерживаются:** `EmbedExpr`,
  нативные C++-привязки и любой ручной атрибут (`attrIsManual`) — fail-closed диагностика
  `llvmgen::DiagId::Unsupported` (R9). Авто-атрибуты анализатора не отклоняются.
- **⚠ Неизвестные escape-последовательности строкового литерала — `Unsupported`** (не тихий
  пропуск/переинтерпретация).
- **⚠ Эмиссия объекта — PIC** (`Reloc::PIC_`): по умолчанию хост-Windows/Linux-драйвер линкует PIE;
  без PIC объект не линкуется в PIE.
- **⚠ Сборка гейтится `TRUST_BUILD_LLVM_BACKEND` (default OFF):** манифест компонента объявлен всегда, но
  при OFF `trust_llvm` (LLVM/Clang) и per-pipeline линковка не создаются, `impl/codegen.cpp` под
  `#ifdef TRUST_HAS_LLVM_BACKEND` компилируется в пустой TU, а стадия `Llvm` — fail-closed stub
  (`pipeline/backend/backend_llvm_stub.cpp`). `--backend=llvm`/`--emit-llvm` при OFF отвергаются CLI.

## Decisions

- Clang и LLVM — в одном `libtrust-llvm.so` (один фасад и одна единица деплоя); Clang —
  первоклассная зависимость (манглинг).
- Поддерживается скалярное подмножество (entry-функция без параметров, строковый литерал в
  `@print`, `return`); прочие узлы/типы — диагностика `Unsupported`. Линковка объекта с
  рантайм-архивом — слой `builddriver`; неподдерживаемые опции сборки отклоняются явно.

## Relations

- `ir` (HIR), `session` (`RunServices`), `diag`, `target` (`effectiveTriple`, `runtime_symbols`),
  `types` (TypeId/TypeReadModel), `attrs` (`attrIsManual`), `pipeline` (стадия `Llvm`),
  `runtime` (`src/runtime/llvm/runtime_print.cpp` — рантайм-шим).
