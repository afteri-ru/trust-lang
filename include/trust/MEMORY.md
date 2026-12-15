# MEMORY.md

> scope: include/trust
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Компонент `include/trust` — ДЕКЛАРАЦИЯ пространства имён компилятора: библиотечной цели нет
(`trust_component(trust NO_LIB)`), каталог даёт генерируемые заголовки пакета: `trust/version.h`
(версия), `trust/llvm_runtime.h` (пути рантайм-архива и линкера LLVM-бэкенда) и README.
Рантайм-заголовки ВСТРОЕННЫХ типов — в `include/runtime/trust/`; исходники и заголовки
СТАНДАРТНОЙ БИБЛИОТЕКИ — в `include/stdlib/`.

## Facts and invariants

- **Общий заголовок контракта представления типов:** `TypeId`/`QualType` определены в `include/runtime/trust/type_state.hpp`
  и подключаются компилятором как `runtime/trust/type_state.hpp` (через `-I${PROJECT_INCLUDE_DIR}`).
  `include/runtime` НЕ входит в общие include-пути компилятора: переопределяемые runtime-заголовки
  доступны только самой runtime-библиотеке (и `utils/error.hpp` от них не зависит).

## Relations

- Встроенные типы, рантайм-заголовки и критерий встроенности — `include/runtime/MEMORY.md`.
- Стандартная библиотека — `include/stdlib/MEMORY.md` (контейнер),
  ядро — `include/stdlib/core/MEMORY.md`.
