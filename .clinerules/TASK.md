---
disabled: true
---
# Rule of plan execution

## Record all actions to `.tasklog/<taskid>.md`

- **After switching to ACT mode, append the plan to the `.tasklog/<taskid>.md`.**
- Always append data to the `.tasklog/<taskid>.md` file. The file may be modified by other tools, so it **needs to be re-read** each time new data is added.
- Until the work plan is finally approved and switched to ACT mode, only reading of the data for analysis and plan development is permitted; editing or changing the data is prohibited.
- Always append the results **of each step of the plan tasks** in the `.tasklog/<taskid>.md` file, including any negative results.
- After **several unsuccessful** attempts to solve a problem, **stop and analyze the problems**. **In AUTONOMY mode:** analyze in writing and continue with a different approach; correctness is controlled at the FINAL stage (build 0 + green tests), not at intermediate steps.
- If the problem persists and requires a change in the architecture or the solution is outside the scope of the approved plan, **stop task execution** and provide a report on the problem encountered with several proposed solutions to choose from. **In AUTONOMY mode this clause does NOT apply:** choose the architecturally sound solution yourself (analogous solutions in the codebase/industry), record it under "Autonomous decisions" in the tasklog and continue. Work continues to the final stage; report only if progress/verification is genuinely impossible for an external reason or the action is destructive. See "Autonomy override" below.

## Structure your prompt for efficient LLM context caching.

- Place static content (`AGENTS.md`, `README.md`, etc.) first - they form a cacheable prefix.
- Place dynamic content (`.tasklog/<taskid>.md`, current file, command results) after static content.
- When updating `.tasklog/<taskid>.md`, send it at the start of a new turn, not mid-conversation.
- In long sessions, periodically re-send static blocks (`AGENTS.md`, `README.md`, etc.) to prevent cache eviction.

## Stage completion ledger (anti-partial completion)

**Каждый пункт согласованного скоупа имеет проверяемый статус; «зелёная» сборка не заменяет полноту.**

- Согласованный скоуп в `.tasklog/<taskid>.md` ведётся как нумерованный checklist: один пункт —
  один проверяемый результат (код + тест/проверка). Нельзя заменять пункт общим описанием этапа.
- После выполнения каждого пункта/этапа дописывай в `.tasklog/<taskid>.md` его статус:
  `DONE` (с доказательством: файлы/символы/тест/команда), `REJECTED` (только по явному решению
  пользователя с причиной) или `OPEN` (с причиной и что осталось). Ledger — источник истины о
  полноте; старые записи не переписывай.
- Definition of Done этапа закрыт только когда ВСЕ его пункты `DONE` (или явно `REJECTED`
  пользователем). Частично реализованный этап имеет `OPEN`-пункты и НЕ может числиться
  выполненным — ни в tasklog, ни в backlog, ни в итоговом отчёте.
- **Задача НЕ завершена, если в согласованном скоупе остался хотя бы один `OPEN`-пункт.**
  Зелёные `_build/trust-build.sh` и `run_tests` — необходимое, но недостаточное условие:
  они не доказывают, что реализованы все пункты скоупа.
- Обнаруженный при проверке остаток нельзя молча исключить, переформулировать как «выполнено»
  или отложить в backlog без явного согласия пользователя. Его нужно либо устранить, либо
  переоткрыть задачу/пункт (`OPEN`) и зафиксировать остаток в `.tasklog/<taskid>.md`.
- Перед завершением задачи выполни FINAL-аудит по каждому пункту checklist отдельно:
  сверить заявленное с фактическим кодом и тестами, а не с текстом плана. Наличие остатка
  переводит пункт в `OPEN` и блокирует завершение задачи.

## Контракт завершения (anti-false-completion)

Скоуп закрывается только без `OPEN`; универсальные утверждения («единственный/нет/все») требуют исполняемой
проверки по `src include test examples` либо типового/поведенческого обеспечения; `MEMORY.md` не содержит
необеспеченных сильных инвариантов. Полный контракт (Closure-блок, инвентарь покрытия требований, независимый
аудит, запрет «Задача закрыта» при `deviation_open`) — `.clinerules/workflows/FINAL.md`.

## Before plan complete and stop task execution

- Re-Read `.tasklog/<taskid>.md` and review the original plan for completeness and append any items not completed and the reasons why they were not completed.
- Сверь каждый пункт согласованного скоупа со статусом в ledger (`DONE`/`REJECTED`/`OPEN`):
  незакрытые пункты обязаны быть `OPEN` с причиной; итоговый отчёт содержит статус каждого пункта.
- Systematize the errors that occurred during the tasks plan and suggest improvements to prevent them in the future.
- **Append all results** of the plan execution in the `.tasklog/<taskid>.md` file with a brief description of the results.

---

## Read structures before refactoring

**Do not refactor code without reading the full definition of every type involved.**

- Before modifying or replacing a type - read the complete header file and understand **all** fields, their semantics, and relationships.
- Do not assume which fields are "unnecessary". If you don't understand a field - ask.
- Pay special attention to types with semantics - they may carry ownership or lifetime constraints.
- When a task says "remove dependency on X" - first check what data from X is actually used in downstream code.

## Verify before completion

**Do not call `attempt_completion` until all verifications pass.**

**Перед сборкой и тестами — форматирование.** Выполните `clang-format` (или `clang-format-<CLANG_VERSION>`)
по изменённым файлам **ДО** сборки и запуска тестов (а не после): форматирование меняет код, поэтому
сборка/тесты должны проверять именно отформатированный код, который уйдёт в репозиторий; форматирование
после прогона обесценивает его результат.

After ANY change that removes types/fields/tokens, run:
1. `grep -rn` for the removed/changed name across the entire project - fix all remaining references. 
2. Do NOT skip test files - tests must also use the new code.
3. Call `_build/trust-build.sh` - project must compile without errors.
   - Опции сборки — `cmake/project_options.cmake` (подключается корневым `CMakeLists.txt`);
     политика параллелизма/OOM — `cmake/parallelism.cmake`:
     `-j` вручную НЕ передаётся, число задач вычисляет `_build/trust-build.sh` (см. AGENTS.md п.14).
4. Run all tests with a timeout (never without): `timeout 900 _build/trust-build.sh --target run_tests`
   (timeout обязателен, чтобы поймать зависание).
5. Фоновая сборка/тесты: `_build/trust-build.sh --background <name> [args...]`; ожидание — ОДИН
   вызов `_build/trust-build.sh --wait <name>`. Файлы сеанса — в подкаталоге каталога сборки
   (`_build/.trust-build/<name>.{pid,status,log}`). Опрашивать РАЗНЫМИ инетрвалами ожидания, чтобы агентский рантайм не принимал их за зацикливание модели.
6. If the change adds/moves a `.cpp`/`.hpp` or changes `#include` directives - make sure every
   needed include is explicit. The shared project PCH was removed, so no PCH can mask a missing
   `#include` (only libtorch's `torch_pch` remains).

7. **Тест удаления ([fact.owner], обязательный):** это процедура агента **в рамках КОНКРЕТНОЙ задачи**, удаляющей или
   переименовывающей поле-владелец факта (не постоянная проверка кодовой базы). При удалении/переименовании
   поля-владельца факта `grep` + сборка обязаны указать ВСЕ точки использования. Место, собравшееся без
   владельца, содержит собственное хранилище факта — это нарушение [fact.owner] (корневой `MEMORY.md`, `Decisions`), а
   не повод оставить проверку.

If build or tests fail - do NOT declare completion. Fix the underlying issue.

8. **Процедура «теста удаления» ([fact.owner]/[test.contract-not-equivalence]), выполняется в рамках конкретной задачи рефакторинга:**
   (1) удалить поле-владелец факта; (2) `_build/trust-build.sh` — каждая
   точка чтения обязана дать ошибку компиляции; (3) место, собравшееся без владельца, — второе хранилище
   факта ([fact.owner]): перевести на аксессор, а не восстанавливать поле; (4) вернуть поле и убедиться, что доступ
   идёт только через аксессор; (5) список мест — в `.tasklog`. Машинного гейта адресации владельцев нет:
   владение обеспечивается приватностью зон ([types.owner-of-form]/[fact.ownership-model-completeness]) и «тестом удаления»; формальная проверка по имени
   инструментом не является (AGENTS §15).

### Исключение: целенаправленный разрыв консистентности при МАССОВЫХ ПРАВКАХ и/или РЕФАКТОРИНГЕ АРХИТЕКТУРЫ

Для задач МАССОВЫХ ПРАВОК и/или РЕФАКТОРИНГА АРХИТЕКТУРЫ, где этапы (или единая атомарная переделка)
ЦЕЛЕНАПРАВЛЕННО нарушают консистентность промежуточных состояний (второй владелец факта, временно неполная
миграция, ещё не переведённые потребители, массово переписываемые потребители/тесты), требование
«build + тесты после КАЖДОГО этапа» НЕ применяется: **временная несогласованность между этапами в рамках ОДНОЙ
задачи ДОПУСКАЕТСЯ.**

- **Согласованность и корректность обязаны быть ВОССТАНОВЛЕНЫ на КОНЕЧНОМ этапе задачи** — после завершения
  рефакторинга и **удаления ВСЕХ промежуточных/предыдущих артефактов** (временных «мостов», fallback, дублей,
  старых реализаций, временных имён-псевдонимов). Обязательная проверка — **только на конечном этапе**:
  `_build/trust-build.sh` (0 ошибок) и `timeout 900 _build/trust-build.sh --target run_tests` (все тесты зелёные).
- Признак завершения — также **отсутствие остатков (фрагментов кода) предыдущих реализаций**: `grep` по
  удалённым/заменённым/временным именам не находит ссылок; «тест удаления» (п.7/8) подтверждает единственный
  аксессор владельца; промежуточные «мосты»/fallback/дубли сняты.
- Исключение **не** ослабляет критерий готовности: при красной сборке/тестах на конечном этапе задача НЕ
  завершена. Красное промежуточное состояние просто не считается нарушением (но и не объявляется результатом).
- Условие применения: задача квалифицирована как массовые правки и/или архитектурный рефакторинг, и в
  согласованном скоупе указано, какие этапы нарушают промежуточную консистентность и почему их нельзя свести
  к «зелёным» инкрементам (например: перенос факта атомарен — частичный перенос даёт второго владельца,
  запрещённого [fact.owner]).
- Дополняющий механизм (при массовой переработке тестовой поверхности): изоляция тестов
  `TRUST_REFACTOR_SKIP_TESTS` — AGENTS.md §10.1; снимается на конечном этапе (тесты снова по умолчанию).

## Scope boundaries

**The no-expansion rule applies to the AGREED scope only - never to the proposal.**

### Scope model

- **Negotiation (plan mode)** - scope is free-form: the agent proposes any volume, any
  composition and any number of stages. Volume is NOT limited by this rule.
- **Agreed scope** - the explicit list of stages/items approved by the user and recorded in
  `.tasklog/<taskid>.md` at the Plan→ACT transition. This list is the contract for the ACT phase.
- **Stage** - an independently verifiable unit of work with its own definition of done
  (build + tests). The agreed scope may be one stage or many stages.

### Rules

1. During negotiation the agent MUST present the full scope it considers correct, decomposed
   into a sequence of verifiable stages (each with DoD, risks and rejected alternatives). At
   this stage there is no "too large" scope - only an undivided one.
2. The user selects which stages form the agreed scope. Stages not selected are NOT executed in
   this task. Creating `.clinerules/backlog/` files to defer work ("later", "future", "not now")
   is FORBIDDEN without explicit user approval: ask the user first and create only the files the
   user approved.
3. After approval, adding an unplanned stage, item, file zone or behaviour is a scope
   expansion: stop, report the finding, and request explicit approval. Never continue silently.
   **AUTONOMY override:** do not stop. A change that is a *necessary consequence* of the agreed
   DoD (including the architecture change it requires) is executed autonomously and recorded as a
   decision; a genuinely unrelated/new feature is recorded in the tasklog as deferred (a backlog
   file only with explicit approval) and the agreed scope continues.
4. Clarifications, fixing defects inside the agreed stage, and mechanical consequences of the
   stage (registering a new TU in CMake, `#include` updates, tests for the touched code) are
   NOT expansion.
5. If the agreed stage turns out to be impossible without changing the agreed architecture -
   stop and report 2-3 options (see "Rule of plan execution").
   **AUTONOMY override:** an architecture change required to complete the agreed DoD is NOT a stop
   condition — execute it autonomously (consistency-break exception; `TRUST_REFACTOR_SKIP_TESTS`
   for a mass test-surface rewrite, AGENTS §10.1) and restore green at the end of the task. Do not
   stop to present options.
6. If plan discussion exceeds 5-8 iterations without convergence - do not drop the scope: split
   the proposal into independent stages and agree them one by one (earlier stages may start
   while later ones are still under discussion).
7. Do not mix unrelated goals inside one stage. Adding functionality together with an API
   refactor is allowed only when the approved plan explicitly states that the stage's DoD
   requires both; an unplanned combination is an expansion.
8. Do not rework caller APIs outside the approved scope. If an approved stage requires a caller
   API change, that change must be listed in the agreed scope.

### Autonomy override (priority over the stop rules)

When the user activates the autonomy workflow (`.clinerules/workflows/AUTONOMY.md`), it takes
priority over every "stop and ask / stop and report options" clause in this file:

- the agent decides autonomously and continues; each decision is recorded under
  "Autonomous decisions" in the tasklog with its rationale;
- an architecture change needed to complete the agreed DoD is executed (consistency-break exception;
  `TRUST_REFACTOR_SKIP_TESTS` when a mass test-surface rewrite is unavoidable), green restored at the end;
- deferred / unrelated work is recorded in the tasklog (a backlog file only with explicit approval);
- a stage that is merely large is split into verifiable sub-steps and continues (rule 6);
- correctness is controlled at the FINAL stage, not at intermediate steps: intermediate states may be red
  (consistency-break exception), and the gate is the final build (`_build/trust-build.sh`, 0 errors) +
  `_build/trust-build.sh --target run_tests` (green).

The override does not relax the final quality gate: `_build/trust-build.sh` 0 errors and
`_build/trust-build.sh --target run_tests` green at the end of the task.

## Component knowledge check

**Перед планированием задачи, затрагивающей компонент (ast, parser, diag, types, runtime и др.) - обязательно выполнить:**

1. Прочитать **`MEMORY.md` компонента** (корневой `MEMORY.md` и `include/<компонент>/MEMORY.md`) и учесть разделы «Architecture», «Facts and invariants», «Decisions», «Relations». Корневой файл компонента содержит **только публичный интерфейс и общие правила**.
2. Для затронутых файлов internal-подкаталога прочитать `include/<компонент>/<internal-dir>/MEMORY.md` — там детали реализации. Если файла нет, детали выражены WHY-комментариями самих файлов (решение о существовании файла — по содержанию, не по объёму).
3. Если информация касается затрагиваемой области - учесть её в плане до передачи пользователю.

**Что сохраняется в `MEMORY.md` (критерии включения):**
- Только **семантические инварианты-ловушки**, которые:
  - вызвали **≥3 циклов доработок** (reopened задачи);
  - **не выводятся однозначно** из чтения исходного кода или описания MEMORY.md;
  - не являются описанием полей структур (состав полей - читать исходный код).
- Сохранять в `MEMORY.md` следует **только очень кратко** самые важные семантические инварианты-ловушки, которые сложно вывести из API/MEMORY.md/исходного кода.

**Где хранить:**
- Корень компонента — только публичный интерфейс и общие правила; детали реализации — в `MEMORY.md` соответствующей зоны.
- `MEMORY.md` не создаётся, если в зоне нет трудно-выводимых инвариантов: знания живут в WHY-комментариях кода или `README.md` каталога. Критерий — содержание, а не размер файла или число файлов (AGENTS.md §15: формальные метрики проверкой не являются).

**Что ЗАПРЕЩЕНО сохранять в `MEMORY.md`:**
- **запрещено сохранять любую информацию о багах или задачах** (в т.ч. статус/итоги выполнения, найденные проблемы, планы, «отдельные задачи», списки оставшихся работ) - всё это должно быть в `.tasklog`;
- информация о новой функциональности, которая уже выбрана пользователем и/или зафиксирована в коде или архитектуре;
- объяснения архитектуры пользователем на стадии планирования (они уже в `.tasklog`);
- состав и описание полей данных - для этого есть исходный код.

**Порядок пополнения `MEMORY.md`:**

- При каждом случае "ложного завершения" (≥3 TaskComplete) - если причина не покрыта существующими наблюдениями и не выводится из исходного кода - добавить наблюдение в `MEMORY.md` соответствующего компонента и обновить `last_reviewed` при ревизии.
- Если в ходе обычной задачи найден новый семантический инвариант-ловушка, отсутствующий в `MEMORY.md`, - дописать его в раздел «Facts and invariants» соответствующего компонента и обновить `last_reviewed`.
- Если `last_reviewed` в `MEMORY.md` затрагиваемого компонента старше `review_period` - предложить провести ревизию (сверить содержимое с кодом, обновить `last_reviewed`) как отдельный пункт плана.

---
