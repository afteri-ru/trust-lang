# MEMORY.md

> scope: include/lsp/services
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Stateless-сервисы LSP: публикация диагностик/символов, completion, hover, навигация, code action,
форматирование и `DocumentManager` (кэш `CachedSource`). Диспетчер — `lsp/catalog`.

## Facts and invariants

- **⚠ Позиции LSP — единый кодек UTF-16 ↔ байты** (`utils/strings/strings_utf8.hpp`): `character` —
  UTF-16 code units, смещения в буфере — байты; LSP-семантика поверх кодека — `lsp_utils::lineView`
  (единственное вычисление границ строки), `positionToOffset`, `fullDocumentUtf16Range`. Второй
  конверсии/разбора строк быть не должно: расхождение кодировок кладёт инкрементальную правку внутрь
  UTF-8 последовательности и обрезает textEdit/formatting-range на не-ASCII тексте.
- **⚠ Нет текста — правка НЕ применяется:** `applyContentChanges` возвращает `nullopt`, если документ
  не открыт и файл не читается; `didChange` тогда буфер не трогает.
- **⚠ Сбой форматтера — LSP-ошибка, а не пустой список правок:** нечитаемый файл и `!FormatResult::ok`
  отвечают `kLspInternalErrorCode`.
- **⚠ `AnalysisService::transpileSource` — `std::optional<std::string>`:** `nullopt` — прогон выполнен,
  значение — текст ошибки для лога (диагностики публикуются отдельно). Пустая строка успехом не является ([diag.fail-closed]).
- **⚠ Символы — из `SemanticModel::symbols()`:** имя ХРАНИТСЯ С сигналом (`$`/`%`/`@`/`:`), `namespacePath`
  — без сигналов; сопоставление под курсором — `utils::stripLeadingSigil`. Индекс собирается ОДИН раз в
  фазе семантики.
- **⚠ `CachedSource` держит `std::optional<SemanticModel>`:** сайты импорта, реэкспорт фасадов,
  `using`-скоупы, namespace-алиасы и ссылки читаются из модели (копий нет); сайты уже отфильтрованы по
  `importer == mainModuleIndex`.
- **⚠ Завершение не показывает невидимые имена (per-site):** фильтр — `isSymbolVisible`; позиционный
  фильтр — ТОЛЬКО для объявлений текущего файла. Private/import-hidden типы — только для собственного
  модуля; квалифицированные имена фильтруются по `namespacePath`.
- **⚠ Переход/hover по ССЫЛКЕ — из `SemanticModel::references()`:** диапазон ссылки расширяется до
  конца qualified-токена; относительное имя разрешается от `projectDir`, а не от CWD.
- **⚠ Тексты символов — view в пул строк компиляции:** `SemanticModel` держит `shared_ptr` пула,
  `CachedSource` держит `Context`; `name`/`documentation` валидны между запросами.
- **⚠ Члены типа для completion — ЕДИНЫЙ путь `MethodTable::memberKeysOf`:** включает overlay `.src`, базы, вторые имена и fallback на абстрактные builtin; второй обход (вручную по `TypeStore::methodsOf`) неполон и запрещён ([fact.single-derivation]). `BuiltinCatalog` держит semantic-модель stdlib и отдаёт члены через этот путь; ядро `types` — только имена типов.
- **⚠ Тип литерала для member-completion — `semantic::literalTypeNameOfText` (публичный API владельца):**
  у незавершённого буфера узла AST может не быть, поэтому LSP читает единственное правило
  «написание → имя базового типа» (`semantic/literal_type_name.hpp`); собственной классификации нет.
  Имена типов — у `types/names.hpp`, не строками по месту.
- **⚠ TypeId резолвится ТОЛЬКО в реестре своего файла:** индексы разных документов могут совпадать.
- **⚠ `pendingTranspile_` обходится в детерминированном порядке:** сортировка по пути перед обработкой
  ([determinism.reproducibility]).
- **⚠ Нет прогона в кэше — ICE, не «нет диагностик»:** `publishDiagnostics` проверяет `sourceMap`
  (`EXPECT`).
- **⚠ Док макроса различает два отсутствия:** `fileMacroDoc` возвращает `std::optional<string_view>`;
  `nullopt` — прогона нет, пустой view — дока по ключу нет ([diag.fail-closed]).
- **⚠ Навигация из `<enc>.hppt` ([artifacts.source-map]):** `cppToTrustCache_` содержит и заголовки модулей; `getCachedReader`
  для запроса из сгенерированного артефакта резолвит `cppReaderIdx` по ЕГО файлу в карте. Целевой путь
  `definition` — по файлу-владельцу диапазона, а не документ запроса.
- **Диагностики:** `publishDiagnostics` публикует записи по URI ФАЙЛА ИХ ДИАПАЗОНА (кросс-файловый Note
  не теряется), запрошенный файл — последним; range — ЕДИНЫМ декодером `diag::diagnosticLocation`,
  severity — `severityToLsp` (LSP-специфика — 0-based `{line-1, column-1}`).

## Relations

- `lsp/catalog`, `symbols` (`SymbolIndex`), `pipeline` (проекции), `session` (`Context`), `diag`,
  `types/names`, `utils/strings`.
