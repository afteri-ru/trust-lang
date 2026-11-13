# MEMORY.md

> scope: include/utils/strings
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Строковые утилиты: текст/пути, разбор идентификаторов и сигналов, обратимый кодек trust-имени в C++
идентификатор, языковые C++-вставки `{% ... %}`, escape/unescape, JSON-экранирование и UTF-8.
Публичный зонтик — `utils/strings.hpp`.

## Facts and invariants

- **⚠ UTF-16 ↔ UTF-8 смещения — ЕДИНСТВЕННЫЙ кодек (`strings_utf8.hpp`):** `utf16ToByteOffset`/
  `byteOffsetToUtf16` (внутри — `detail::utf16UnitsOfCodePoint`: 4-байтовый UTF-8 = 2 UTF-16 units).
  Потребители — LSP (позиции/правки/textEdit). Вторая конверсия запрещена: расхождение кодировок портит буфер.
- **⚠ Разбор UTF-8 — ЕДИНСТВЕННЫЙ кодек компилятора (`strings_utf8.hpp`):** `decodeUtf8CodePoint`
  (ptr-форма), `decodeUtf8At` (offset-форма), `isUtf8ContinuationByte`, `utf8SequenceLength`. Копии
  lead/continuation-разбора запрещены. `runtime/trust/utf8.hpp` — рантайм-примитив wide-строк (контракт представления).
- **⚠ Кодирование байтов в hex-строку — ОДИН `hexEncode`** (span/string_view → строчная hex-строка).
  Локальные таблицы `"0123456789abcdef"` и циклы `byte>>4`/`byte&0xf` для СТРОКИ запрещены; потоковая
  печать C++-байтового литерала (`source_map`: `0xNN,`) — отдельный формат у своего владельца.
- **⚠ JSON-экранирование — ОДИН путь `strings_json.hpp`:** `escapeJson` (значение) и `jsonQuote`
  (string-literal, дополнительно `<` → `\u003c` для встраивания в `<script>`).
- **⚠ `isCppQualifiedName` (`strings_ident.hpp`)** — проверка ФОРМЫ spelling, эмитимого в C++ дословно
  (имена стек-чека, R53); манглинг к таким именам не применяется.
- **⚠ Публичный контракт — `utils/strings.hpp`;** заголовки этого каталога другие компоненты НЕ включают
  (`internal_boundary_guard`): даже `strings_text/ident/names` доступны снаружи только через фасад.
- **⚠ Набор сигилов и границы имени — ОДИН владелец `strings_ident.hpp`:** `isSigilChar` (`@ $ % :`),
  `stripLeadingSigil`; домены — `isIdentifierByte`, `isMacroNameByte`, `isQualifiedNameExtentByte`.
- **⚠ C++-имя — ЕДИНЫЙ ОБРАТИМЫЙ кодек (`strings_names.hpp`):** `encodeIdent`/`decodeIdent` инъективны
  (`decodeIdent(encodeIdent(x)) == x`): безопасное ASCII — тождественно; иначе — маркер `_u_` + `_HH_`
  на небезопасный байт. `nameToCpp` срезает ведущий `$` и разбирает `::` по сегментам. **Модуль в
  C++-имя НЕ входит** — повторять кодек по месту запрещено.

## Relations

- `utils/strings.hpp` (фасад), `syntax/macro.h`, `symbols/symbol_index.hpp` (потребители фасада).
