# MEMORY.md

> scope: include/verify (public API)
> role: persistent-memory
> last_reviewed: 2026-12-08
> review_period: 30

## Architecture

Слой доказательств — владелец модели обязательств и отчёта:
- `verify/model/` — модель обязательства/статуса/результата и её диагностики (детали — `obligation.hpp`/`diag.hpp`);
- `verify/proof_backend.hpp` — контракт сменного доказательного бэкенда (`makeProofReport`);
- `verify/certificate.hpp` — детерминированный JSON `*.trustcert` (`composeCertificate`);
- `verify/verify.hpp` — режим гейта `--verify=all` (владелец флага — `verify`).

## Facts and invariants

- **⚠ Envelope ≠ доказано:** обязательство вне области проверки получает `ProofStatus::Envelope`, а
  `makeProofReport` падает (EXPECT), если бэкенд объявил его иначе; гейт `--verify=all` отклоняет
  Envelope и Unknown так же, как Failed.
- **⚠ Порядок результатов = порядок обязательств:** `check()` возвращает ровно по одному статусу на
  обязательство (несовпадение размеров — EXPECT, не «всё доказано»).
- **⚠ Сертификат байт-стабилен:** порядок ключей и записей фиксирован входом; сортировок по
  нестабильным контейнерам нет, внешних JSON-зависимостей нет (собственный writer + экранирование).
- **⚠ `site` сертификата — ПУТЬ исходника, а не run-внутренний `FileIdx`:** путь даёт порт
  `SiteNameResolver` (реализация — карта исходников прогона), поэтому артефакт не зависит от порядка
  загрузки модулей (R3/R42) и читается адресатом вне прогона. Пустой путь для валидного диапазона —
  ICE; `<unknown>` печатается только для синтетических (invalid) локаций.
- **Зависимости:** `diag`, `location`; НЕ `pipeline`/`semantic`/`solver` — решатель подключается
  реализацией `ProofBackend`.

## Decisions

- Флаг `--verify` принадлежит `verify` (не `semantic`): гейт доказательств — не severity-диагностика
  и не режим кодогена.

## Relations

- `solver` (SMT-бэкенд как `ProofBackend`), `ir` (HIR/MIR — источник фактов), `pipeline` (стадия
  `Verify` и печать сертификата), `diag` (флаги).
