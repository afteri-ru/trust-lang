# MEMORY.md

> scope: include/package
> role: persistent-memory
> last_reviewed: 2026-12-24
> review_period: 30

## Architecture

`.trust` — gzip-tar архив исходников с манифестом `trust.toml` в корне; единый способ доставки кода и
заголовков (stdlib, provider-пакеты, пользовательские). Модель/парсинг манифеста, целостность, упаковка.
Общие tar-примитивы — внутренний `package/archive/archive_io.hpp`; `manifest.hpp` и `package.hpp` — публичный
API корня. Зоны реализации: `archive/` (tar-примитивы, создание/распаковка, целостность, пакеты ресурсов)
и `manifest/` (разбор/валидация/запись `trust.toml`).

## Facts and invariants

- **Пакет всегда ОДИН:** `.trust` внутри — обычный файл, импортируемых вложенных пакетов нет. `name` —
  идентичность, имя архива совпадает, граф плоский.
- **Версия — semver ПАКЕТА, не компилятора:** `trustc --package` сохраняет авторскую `version`, при отсутствии —
  версию компилятора как provenance. Версия toolchain — `[build].toolchain`.
- **⚠ `dependencies` — только проверка НАЛИЧИЯ для загрузки:** `PackageStore::resolveRoot` сверяет, что
  объявленные пакеты есть на тех же путях поиска (диагностика «package 'X' requires package 'Y'»);
  разрешение версий и подпись — вне компилятора (отдельный `trust-pm`).
- **⚠ `[build].toolchain` — provenance компилятора, собравшего пакет:** для пользовательских пакетов
  версия/зависимости не гейт (разрешение — `trust-pm`); для ресурсных пакетов тулчейна
  (`stdlib.trust`) `package::verifyToolchainPackageProvenance` требует совпадения с
  `TRUST_VERSION` (целостность установки: рантайм-заголовки — из той же сборки, что и компилятор).
- **`module-root` (default `.`)** — scope root пакетных файлов; путь относительный, без `..`; `name` обязан
  совпадать с запрошенным.
- **⚠ Целостность обязательна:** `[files]` — MD5 каждого файла, кроме `trust.toml`. Нет манифеста/таблицы,
  несовпадение хеша, лишний/отсутствующий файл — ошибка `verifyPackage`, не пропуск проверки.
- **⚠ `[[artifact]]` — контракт линковки:** `kind` = source|package|toolchain|system; `requires` —
  потребность артефакта (транзитивно), ссылка на свой `provides` — ошибка; `[[link.headers]]` — заголовок →
  логические библиотеки.
- **⚠ Линковка demand-driven:** извлечение пакета link-опций не добавляет — только `@[link@]` или
  `[[link.headers]]`. Коллизия `provides`, неизвестный kind, отсутствующий файл — ошибка.
  Требование `capabilities` artifact'а (напр. `with-<feature>`) проверяется ДО линковки в `resolveLinkPlan`:
  kind="toolchain" доступен ⟺ его toolchain-библиотека присутствует (`locateToolchainLibrary`) —
  deployment-факт, а не флаг сборки компилятора.
- **Раскладку описывает манифест** (`[[layout.layers]]`); система сборки её не знает и лишь вызывает
  `--package <каталог>`. В архив кладётся копия `trust.toml` с `[build]`/`[files]`.
- **Пакет ресурсов toolchain** — `<share/trust>/<name>.trust` относительно exe (`TRUST_RESOURCE_DIR`); кэш
  извлечения — `<packageCacheDir>/<name>-<md5(archive)[0..12]>/`.
- **⚠ Provenance ресурсного пакета — единая точка `extractAndVerifyPackage`:** при распаковке архива из
  `<share/trust>` проверяется `[build].toolchain` (совпадение с текущим компилятором); проверка также
  выполняется при валидации stdlib-кеша и при чтении записи архива без распаковки
  (`readResourcePackageEntry`). Пользовательские пакеты не гейтятся (версии/зависимости — `trust-pm`).
- **⚠ `StdlibCacheResult` — типизированный исход доступа к кэшу (`status`/`entry`/`error`):** `kHit`/`kUnavailable`. `kUnavailable` (нет XDG/HOME, права, ошибка распаковки/целостности) — штатный случай для вызывающего: fallback в build/temp-каталог с ПОВТОРНОЙ проверкой целостности (`extractAndVerifyPackage`), а при неудаче — обычная диагностика (`pipeline::ErrorId::StdlibUnavailable`), НЕ `FAULT`/ICE (внешняя ошибка достижима из пользовательского окружения, [ice.only-unreachable]).
- **⚠ Кэш распаковки stdlib (≠ packageCacheDir):** XDG_CACHE_HOME/trust-lang/stdlib/<md5>, атомарный rename,
  LRU 30 сут; пользовательские пакеты НЕ кэшируются.
- **⚠ Пакеты воспроизводимы:** createTarGz — `--sort=name --mtime=@0`, [build].created — дата (не время);
  иначе md5 архива при репаке меняется и ломает ccache (dep-hash stdlib в `.cppt`).

## Decisions

- Вынесено из `utils`/`pipeline`: нужно И pipeline, И module_loader.

## Relations

- ← `utils`, `location` (расширения генерируемых артефактов — единый владелец `location/module_name.hpp`); →
  `pipeline` (`--package`/`--extract`, include-пути, link-plan), `module_loader` (исходники из
  пакета), `stdlib/core` (сборка `stdlib.trust`).
