# MEMORY.md

> scope: include/stdlib
> role: persistent-memory
> last_reviewed: 2026-11-10
> review_period: 30

## Architecture

`include/stdlib` — КОНТЕЙНЕР стандартной библиотеки, не пакет: собственного `trust.toml` нет.
Он держит `stdlib_lib` (header-only interface) и единственный поставляемый пакет-подкаталог:

- `core/` — `stdlib.trust`: модули `.src` (в т.ч. модуль `tensor` — реализация built-in типа `Tensor`),
  `builtin/*.src`, C++-заголовки библиотечных типов; архивный namespace остаётся `stdlib/` и
  `include/stdlib/` (публичный `@stdlib/…`). Link-контракт тензора (`trust_tensor`) входит в `core/trust.toml`.

## Facts and invariants

- Пакет = каталог с `trust.toml` в корне. `include/stdlib` пакетом не является; пакеты
  добавляются root CMake после появления target `trustc`.
- `core/` — только физическая раскладка исходников; архивные пути и публичное пространство
  имён `stdlib`/`include/stdlib` не меняются.
- Каждый пакет сам регистрирует свой target в `TRUST_PACKAGE_TARGETS`.

## Decisions

- `tensor` находится в дереве stdlib, потому что его потребитель — конечное приложение, а не
  компилятор.

## Relations

- Ядро stdlib — `core/MEMORY.md`; tensor — `tensor/MEMORY.md`.
- Механизм пакетов — `include/package/MEMORY.md`.