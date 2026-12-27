# MEMORY.md

> scope: include/utils/proc (+ src/utils)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Процесс/ОС-утилиты: работа с ELF-секциями, символьный backtrace, кеш в памяти, время/метки.

## Facts and invariants

- **⚠ `backtrace.hpp` осмыслен только при `-rdynamic`** (флаг выставлен глобально в корневом
  `CMakeLists.txt`); без него имена функций в стеке будут пустыми.
- **⚠ Отсутствие ELF-секции — `nullopt`, не ошибка:** решение «кеш невалиден» принимает потребитель
  (`toolchain/cache`), а не `readElfSection`.
- **⚠ Секция из библиотеки — единый путь `readSectionFromLibrary`:** `.so` читается как ELF, `.a` — поиск
  секции в ar-членах (первое совпадение); отсутствие — `nullopt`. Потребитель — извлечение рантайм-заголовков
  (`toolchain/build`).
- **⚠ Время форматируется ОДНИМ кодеком `formatTimestamp`:** буфер подбирается по фактическому
  результату `strftime` (не по длине ожидаемой строки); непоместившийся формат — `FAULT`, не обрезанная
  строка.

## Relations

- `toolchain` (кеш `--run`), `sourcemap`/`package` (ELF-секции), `utils/utils.hpp` (umbrella).
