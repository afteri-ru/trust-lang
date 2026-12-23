# MEMORY.md

> scope: include/utils/strings
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Строковые утилиты: текст/пути, разбор идентификаторов и сигналов, обратимый кодек trust-имени в C++
идентификатор, языковые C++-вставки `{% ... %}`, escape/unescape, JSON-экранирование и UTF-8.
Публичный зонтик — `utils/strings.hpp`.

- **⚠ Разбор escape-последовательностей тела литерала — ОДИН `parseCppStringEscape`** (`strings_escape.hpp`,
  `CppStringEscape{kSimple/kNumeric/kCodePoint}`): и `unescapeCppString` (сборка байтов, `\u`/`\U`→UTF-8),
  и width-aware подсчёт единиц `stringLiteralUnitCount` (для правила «односимвольный литерал → `Char`»)
  читают этот решатель; своих копий switch-таблицы быть не должно. Различие `\xNN`/`\ooo` (числовая
  единица, narrow=байт) и `\u`/`\U` (кодовая точка, в narrow→UTF-8) важно для широких семейств.
## Facts and invariants

- **⚠ UTF-16 ↔ UTF-8 смещения — ЕДИНСТВЕННЫЙ кодек (`strings_utf8.hpp`):** `utf16ToByteOffset`/
  `byteOffsetToUtf16` (внутри — `detail::utf16UnitsOfCodePoint`: 4-байтовый UTF-8 = 2 UTF-16 units).
  Потребители — LSP (позиции/правки/textEdit). Вторая конверсия запрещена: расхождение кодировок портит буфер.
- **⚠ Разбор UTF-8 — ЕДИНСТВЕННЫЙ кодек компилятора (`strings_utf8.hpp`):** `decodeUtf8CodePoint`
  (ptr-форма), `decodeUtf8At` (offset-форма), `isUtf8ContinuationByte`, `utf8SequenceLength`. Копии
  lead/continuation-разбора запрещены. `runtime/trust/unicode.hpp` — рантайм-примитив кодеков строк
  (контракт представления; строгий, через кодовые точки).
- **⚠ Кодирование байтов в hex-строку — ОДИН `hexEncode`** (span/string_view → строчная hex-строка).
  Локальные таблицы `"0123456789abcdef"` и циклы `byte>>4`/`byte&0xf` для СТРОКИ запрещены; потоковая
  печать C++-байтового литерала (`source_map`: `0xNN,`) — отдельный формат у своего владельца.
- **⚠ JSON-экранирование — ОДИН путь `strings_json.hpp`:** `escapeJson` (значение) и `jsonQuote`
  (string-literal, дополнительно `<` → `\u003c` для встраивания в `<script>`).
- **⚠ C++-escape — фиксированная octal-ширина:** `escapeCppString` кодирует `\0` как `\000`, прочие
  управляющие — три octal-цифры; иначе следующая цифра/hex-символ поглощается escape'ом и смысл литерала
  меняется. `unescapeCppString` читает до трёх octal-цифр (симметрично).
- **⚠ `isCppQualifiedName` (`strings_ident.hpp`)** — проверка ФОРМЫ spelling, эмитимого в C++ дословно
  (имена стек-чека, [antipatterns.forbidden]); манглинг к таким именам не применяется.
- **⚠ Публичный контракт — `utils/strings.hpp`;** заголовки этого каталога другие компоненты НЕ включают
  (физическая видимость include, см. cmake/header_view.cmake): даже `strings_text/ident/names` доступны снаружи только через фасад.
- **⚠ Набор сигилов и границы имени — ОДИН владелец `strings_ident.hpp`:** `isSigilChar` (`@ $ % :`),
  `stripLeadingSigil`; домены — `isIdentifierByte`, `isMacroNameByte`, `isQualifiedNameExtentByte`.
- **⚠ C++-имя — ЕДИНЫЙ ОБРАТИМЫЙ кодек (`strings_names.hpp`):** `encodeIdent`/`decodeIdent` инъективны
  (`decodeIdent(encodeIdent(x)) == x`), три формы: безопасное ASCII — тождественно; ПОЛНОСТЬЮ русское имя
  (только кириллица+цифры+`_`) — маркер `ru_` + транслитерация (расширенный читаемый ГОСТ: `y` — введениe
  digraph, `х`→`x`, `щ`→`shh`); прочее небезопасное (смешанные кодировки, не-русский Unicode, keyword,
  похожее на маркер) — маркер `u_` + непрерывные hex-пары (имя с `u_` ПОЛНОСТЬЮ состоит из парных hex).
  `nameToCpp` срезает ведущий `$` и разбирает `::` по сегментам. Namespace-путь с extension-сегментами
  кодирует целевой кодек `target/cpp_name_codec.hpp` (сегмент `Class$`), не `strings_names`.
  **Модуль в C++-имя НЕ входит** — повторять кодек по месту запрещено.
- **⚠ Сгенерированный внутренний C++-идентификатор обязан начинаться с кодек-префикса `u_`/`ru_`**
  (пример — uid рантайм-дескриптора типа `u_rt_<hex>`): кодек экранирует ЛЮБОЕ пользовательское имя,
  начинающееся с `u_`/`ru_`, поэтому такой сгенерённый идентификатор не столкнётся с C++-именем пользователя.

## Relations

- `utils/strings.hpp` (фасад), `syntax/macro.h`, `symbols/symbol_index.hpp` (потребители фасада).
