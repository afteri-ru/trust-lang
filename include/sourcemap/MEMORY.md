# MEMORY.md

> scope: include/sourcemap
> role: persistent-memory
> last_reviewed: 2026-12-27
> review_period: 30

## Architecture

Хранение исходников (`.src`) и вывода (`.cppt`/`.hppt`), диагностики по диапазонам, маппинг вход↔выход,
msgpack-сериализация. Детали формата — `sourcemap/README.md`; реализация — `store/` (хранение) и
`serialize/` (reader/codec); запись — `writer*.cpp`.

## Facts and invariants

- **⚠ Tagged-пространства позиций:** `Context` (builder, offset от body) и `SourceMapReader` (reader,
  offset от полного содержимого = prepend+body). `packed`-представление идентично, поэтому смешение
  скрыто на битовом уровне; типы параметризованы тегом, кросс-передача запрещена компилятором.
- **⚠ Позиционная арифметика карты — ОДИН вход (`SourceMap::mappingAt`/`rangesAtLine`):** `mappingAt`
  находит nearest-preceding запись и проецирует диапазон, `rangesAtLine` — все содержащие диапазоны;
  проекция записи — единственный помощник `shiftedRangeIn`, сторона карты выбирается по `fileIdx`
  позиции. Конфликт ключа writer'а — единый формат ICE (`expectUnmapped`).
- **⚠ Хранилище карты — protected; чтение только через аксессоры:** `fileEntryOf` (const) — единственный
  внешний доступ к `FileEntry`; запись (`mutableFileEntry`, `FileEntry::setSource`/`setFilename`/`appendSource`) — только
  зона компонента (writer/reader). Ленты маппингов наружу не выдаются: потребители обходят их через
  `forEachMapping`/`forEachNameMapping`/`mappingsFrom` (read-model, [layer.owner-transfer]/[sourcemap.map-owner]). `fileEntryOf` не отдаёт
  мутабельную запись даже read-only стороне.
- **⚠ 1-based vs 0-based (ловушка):** source map — 1-based (первый символ = offset 1), лексер внутри —
  0-based, поэтому при создании диапазона токена обязателен `+1`. Синтаксические ошибки bison — 0-based
  (отдельный механизм).
- **⚠ Диапазон и имя — разные механизмы:** name-mapping (`addNameMapping`) — список 1:N и НЕ ключуется
  диапазоном; range-mapping (`mapStart`/`mapStop`) ключуется началом trust-диапазона 1:1 и падает
  `FAULT` при повторе. `MapStartEntry::recordRange=false` создаёт запись только для позиции имени ([artifacts.source-map]).
  `saveOutput` при `suppressMapping()` — `EXPECT`.
- **⚠ Пара раскрытия макроса — `m_macroForward` (input→input, `use → definition`), ключ — начало `use`:**
  читается `macroDefinitionAt` и `macroExpansionChain` (единственный поиск — `store/macro_lookup.hpp`).
  Ловушка: вложенный вызов переиспользует диапазон внешнего (`call_range`) → цепочка одноуровневая. Имя
  раскрытия не хранится: слово текста по точке использования (`store/word_at.hpp`).
- **`TaggedFile`/`TaggedLocation` — НЕЗАВИСИМЫЕ битовые раскладки** (бит 31 — флаг; вход и выход
  различаются разрядностью).
- **`SourceMapReader` загружается из embedded ELF-секции `.debug_trust_map` (`fromElf()`);** внешние
  `.map`/`.trust` не используются. msgpack-типы нужны только reader-стороне (writer объявляет reader
  вперёд); встраивание — байтовый массив в генерируемом `.cppt`.
- **⚠ Шапка генерируемых артефактов детерминирована (только ДАТА, не время):** `utils::currentDate()` —
  единый помощник; иначе MD5 выходного файла менялся бы каждый прогон, ломая [determinism.reproducibility] и ccache-хиты.
- **⚠ `outputTruncate` — откат только неподтверждённого хвоста:** удаляет байты после `size`
  при условии, что они не имеют маппингов (напр. пустая namespace-обёртка/«сиротский» отступ без
  объявлений); сбрасывает `m_reader` и кэш `FileEntry`. Маппинги на откатываемый диапазон запрещены.
- **⚠ Postlude — симметрия prepend, но НЕ конец файла:** `OutputBuffer.m_postlude` (пишет `outputPostlude`) —
  секция кода, обязанного стоять ВНЕ пользовательских `namespace` (напр. `std::formatter<T>` для типа в `ns`).
  `flushPostlude` переносит её в ТЕЛО в текущей позиции; вызывается при выходе на ГЛОБАЛЬНЫЙ уровень
  (закрытие внешнего `namespace`). Конец файла недостаточен: specialized `std::formatter` должен быть виден
  точкам использования В ТЕЛЕ (напр. `main`), которые идут ПОСЛЕ `namespace`-блока. `outputResult` =
  `prepend + body + остаток_postlude` (остаток — страховка).

## Decisions

- Source map выделен из `diag`: чистые диагностики/опции не зависят от хранения исходников и msgpack.

## Relations

- `diag` (severity), `utils` (cache/file_io/elf/zstd), msgpack/LLVM MD5; владелец `SourceMapWriter` —
  `session` (`Context`); детали — `store/MEMORY.md`, `serialize/MEMORY.md`.
