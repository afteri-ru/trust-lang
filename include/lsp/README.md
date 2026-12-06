# LSP - Language Server Protocol

## Назначение

LSP-сервер на stdin/stdout для интеграции с IDE (VSCode). Обеспечивает автодополнение, go-to-definition, hover-диагностику, форматирование и двухоконную навигацию между trust- и C++-кодом.

## Особенности реализации

- **In-process транспиляция** - преобразование Trust → C++ выполняется внутри LSP-сервера через Context (без внешнего компилятора), с построением source-map в памяти.
- **Двухоконная навигация** - source-map позволяет переключаться между исходным `.src` и сгенерированным `.cppt` кодом; go-to-definition и hover работают в обе стороны. Переход по ССЫЛКЕ (в т.ч. в чужой модуль) и hover-документация разрешённого объявления используют проекцию семантики (`references`).
- **Кеширование** - результат транспиляции и source-map кешируются по пути документа (буфер + debounce), с инвалидацией при изменениях и auto-transpile при cache-miss.
- **Единый источник имён для автодополнения** - без лексических проходов по тексту: пользовательский код из таблицы анализатора `SymbolIndex`, встроенные типы/методы/функции/macros из глобального `BuiltinCatalog` (имена типов — ядро `TypeSystem::builtinCore()`, члены — semantic-прогон stdlib `.src`, predef/DSL-макросы). Видимость и поисковые области (`... = X`), реэкспорт фасадов, локальные/экспортированные namespace-алиасы и module-алиасы (`\m::`, `\facade::outer::ns::`) — проекция семантики; одноимённые экспорты разных модулей вставляются квалифицированно (`\lib::f`).
- **Диагностика + quickfix** - публикация всех severity (`publishDiagnostics`) и `textDocument/codeAction` (kind `quickfix` по `fixits`); конверсии Severity→LSP/range - в общем `sourcemap/protocol.hpp`.
- **Transport** - Content-Length / JSON-RPC 2.0 поверх stdin/stdout, без внешних зависимостей от LSP-клиента.
- **Playground-вывод** (`--json` / `--html`) - godbolt-стиль двухоконный playground (Trust | сгенерированный C++): JSON-контракт `{source, cpp, trustToCpp, cppToTrust}` для live-пере-транспиляции и самодостаточный HTML-фрагмент с встроенными Monaco-редакторами, Monarch-подсветкой Trust и JS-навигацией. Подробнее - `lsp/HTML.md`.