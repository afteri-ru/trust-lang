# MEMORY.md

> scope: . (root, project-level)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

TrustLang — транспилятор высокоуровневого языка в C++. Архитектура компонентов — в `include/<c>/MEMORY.md`
(корень — публичный API и общие правила; internal-подкаталоги — детали реализации); это единственный
источник истины о компонентах. Пользовательская документация — `docs/content/ru` (первоисточник), `en` —
синхронный перевод.

## Facts and invariants

- **⚠ Видимость на сайте импорта — одно правило:** `types/names.hpp` (см. `types/names/MEMORY.md`).
- **⚠ ICE — единый канал `utils/ice.hpp`:** марки и публикация через `ContextProvider::publishIce` в
  `DiagnosticEngine` владельца ДО броска (см. `utils/MEMORY.md`); `EXPECT` — инвариант, `FAULT` —
  невалидные входные данные, тихий fallback запрещён.
- **Принимаемые правила языка с единым владельцем:** переполнение — `semantic/typer` +
  `analysis/runtime_checks.hpp`; проверка типов `~`/`~~`/`<~` — `types/call` + `semantic/typer`;
  встроенный тип — `types` (предобъявление) и `stdlib/core/builtin` (реализация); потоки —
  `semantic/ref/thread_check` (контракт) и `stdlib/core` (pthread-реализация); HIR/MIR, фазы и
  бэкенды — `ir`/`pipeline`.
- **⚠ Модуль вне C++-ABI:** C++-символ модуль не содержит; C++-имя — единый обратимый кодек
  `utils::encodeIdent`/`decodeIdent`; префиксы путей — тип первого компонента (см. `location/MEMORY.md`,
  `module_loader/path/MEMORY.md`).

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

## Relations

- Перекрёстные связи — в `MEMORY.md` компонентов. Build-хелперы/CI-гейты — `cmake/MEMORY.md`.
- Компонентные знания обязательны перед планированием: AGENTS.md п.11, `.clinerules/TASK.md`.
