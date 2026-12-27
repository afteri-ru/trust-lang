# MEMORY.md

> scope: include/llvmgen (public API)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

`llvmgen` — нативный LLVM-бэкенд: фасад `llvmgen/llvmgen.hpp` (`emitIr`, `emitObject`,
`mangleFunction`), диагностики владельца — `llvmgen/diag.hpp` (`Unsupported`, `Codegen`).
**Реализация — runtime-плагин `libtrust-llvm.so`** (`cmake/backend_targets.cmake`): компонент
header-only (INTERFACE), а TU (`impl/codegen.cpp`, `impl/llvm_bridge.cpp`, `impl/object_emit.cpp`,
`impl/mangle_service.cpp`) собираются в разделяемую библиотеку-плагин (PIC, линкует LLVM+clang-cpp;
проектные статические либы НЕ линкуются — символы резолвит host). Плагин экспортирует один вход
`trust_backend_llvm()` (таблица `BackendAbi::stages`, [backend.boundary-by-tool]); host держит только строку стадии `Llvm`
(предикат запроса — единый `stages.hpp::slotRequested`).
Собирается только при `TRUST_BUILD_LLVM_BACKEND`; при OFF CLI отвергает `--backend=llvm`/`--emit-llvm`
по отсутствию плагина (`backendRegistry().abi(BackendId::Llvm)==nullptr`).

## Facts and invariants

- **⚠ Capability-столбец операций представления — `llvmgen/representation_ops.hpp` ([representation.operation-catalog]):** ключ —
  `RepresentationOperation` нейтрального каталога (per-operation запись); текущий скалярный subset не реализует ни одной операции
  представления HIR (столбец `kUnsupported`), и `codegen.cpp` для узла-операции выдаёт `Unsupported` с
  именем операции каталога; расхождение столбца и фактического lowering — `EXPECT`.

- **⚠ Классификация типов — по `TypeId`, НЕ по строковым именам типов ([fact.owner]/[backend.no-reanalysis]):** тип возврата берётся
  из семантически материализованной аннотации (`IdentType::resolvedState`/`resolvedTypeId`),
  скалярный вид — сравнением канонических `TypeId` (через `TypeReadModel::store().desugaredTypeId`
  и `getType(type::...)`) и группы `groupOf == Group::kVoid`. Совместимость литерала/возврата
  проверяет семантика ([backend.no-reanalysis]): бэкенд не пересчитывает конверсии (литерал `0` — `Int8`, допустимо
  расширяется до `Int32`).
- **⚠ Только `HIR` — вход lowering'а** ([backend.no-reanalysis]): бэкенд читает HIR и `RunServices`, не резолвит
  семантику повторно.
- **⚠ Triple — единственный источник `TargetContract::effectiveTriple()`:** стадия читает целевой
  контракт (`RunServices::target()`), передаёт effective triple в `emitIr`/`emitObject`; хост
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
  `llvmgen::DiagId::Unsupported` ([diag.fail-closed]). Авто-атрибуты анализатора не отклоняются.
- **⚠ Неизвестные escape-последовательности строкового литерала — `Unsupported`** (не тихий
  пропуск/переинтерпретация).
- **⚠ Эмиссия объекта — PIC** (`Reloc::PIC_`): по умолчанию хост-Windows/Linux-драйвер линкует PIE;
  без PIC объект не линкуется в PIE.
- **⚠ Сборка гейтится `TRUST_BUILD_LLVM_BACKEND` (default OFF):** манифест компонента объявлен всегда
  (header-only), но при OFF плагин `libtrust-llvm.so` не собирается, `find_package(Clang)` пропускается,
  а `--backend=llvm`/`--emit-llvm` отвергаются CLI по отсутствию плагина (`backendRegistry().available(BackendId::Llvm)` — false).
  При OFF-конфигурации удаляется старый `backends/libtrust-llvm.so` (иначе загрузчик обнаружил бы
  «сироту» и бэкенд считался бы доступным). LLVM-библиотека остаётся dependency проекта (MD5/ArrayRef/
  target parser вне бэкенда).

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
