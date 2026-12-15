# MEMORY.md

> scope: include/formatter/impl
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Внутренняя зона форматтера: модель токена/зазора и классификация (`format_model.hpp` +
`src/.../token_gap.cpp`), `Emitter` (`emitter.hpp` + `src/.../emitter.cpp`) и точка входа
(`src/.../format.cpp`: прогон парсера для сбора токенов, затем `Emitter::run()`). Публичный API —
`formatter/format.hpp`.

## Facts and invariants

- **Классификация токенов — политика ФОРМАТИРОВАНИЯ, а не грамматики:** наборы `TermID` в
  `isBinaryOperator`/`isUnaryOperator`/`isNameLike` задают расстановку пробелов, а не разбор.
- **«Ключевые слова» не встроены:** эффективный список приходит в `config::FormatOptions.keywords`
  (DSL-макросы); распознавание не зависит от ведущего `@` (`stripMacroSigil`).
- **Зазор `verbatim`** (raw/embed/macro) сохраняется как есть; нормализуются только ведущие
  пробелы. Хвост после последнего токена при `verbatim` не теряется.
- **Унарный минус — позиция, а не токен:** лексер отдаёт `-` отдельным MINUS; `computeSpace`
  определяет унарность по ПРЕДЫДУЩЕМУ токену (оператор/открытие/запятая/двоеточие/no-paren keyword)
  и не ставит пробел после знака (`-5`), иначе это бинарный `a - 5`.

## Relations

- `formatter/format.hpp` (публичный API), `driver/project_config.hpp` (конфиг проекта `.trust-format`),
  `syntax` (TermID/парсер/макросы), `utils` (`stripMacroSigil`, `FileIO`).
