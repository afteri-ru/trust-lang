# Agent Guidelines

## Planning

### 1. Planning tasks

**Think through and understand the task before writing code. Step back when necessary.**

- State assumptions clearly. Present alternatives. Never guess - ask.
- Convert tasks into verifiable success criteria before writing code.
- For multi-step tasks, outline a brief plan with checkpoints.

---

## Rules for coding

### 2. Simplicity First

**Minimum code for the problem. Nothing speculative.**

- No features beyond what was asked. No unrequested abstractions or "flexibility".
- No error handling for impossible scenarios.
- If a solution is much larger than the problem, rewrite it: size and split boundaries are decided
  by responsibility, never by a numeric threshold on lines or bytes.
- Documentation is expressed by names first: variables, functions, parameters, types and
  constants must be self-describing (meaning, units, ownership). A comment explains WHY
  (invariant, constraint, non-obvious decision), not WHAT the code does. A comment that
  restates the code must be replaced by a rename or an extracted function.

### 3. Surgical Changes

**Touch only what the task requires. Clean up your own orphans.**

- Match existing style. Do not "improve" adjacent code or formatting.
- Remove imports/variables/functions YOUR changes made unused.
- Do not refactor unrelated code.
- Delete obsolete CODE: an implementation replaced by a new one after a refactor, a duplicated
  helper, or an unused utility (hasher, free function, alias of another operation) MUST be
  removed in the same change - not kept "for the future" and not hidden behind a deprecation
  wrapper.
- Data structures are NOT dead code. Such a field is removed only by an explicit architecture decision, never as a side effect of "dead code" cleanup.
- If an architectural field has no reader, document its purpose/contract instead of deleting it;
  never introduce a second ad-hoc representation of the same data.

### 4. Eliminate Duplication

**Reuse. One source of truth per concern. Prefer compile-time checks.**

- Check for existing implementations before writing new code.
- Avoid duplicating logic or checks.
- Prefer `static_assert` and type system over runtime checks.
- **Один владелец факта — единственный путь вычисления ([fact.owner]):** у каждого факта компилятора ровно одно
  хранимое представление и ровно один именованный аксессор; второе хранилище запрещено, проекция читается
  только через аксессор владельца. Полный перечень требований и целевая модель — `ARCHITECTURE.md` (§3);
  этапы переделки — `.clinerules/backlog/arch-NN-*.md`.
- **Единственный вход вычисления ([fact.single-derivation]):** производное вычисляется одним именованным вызовом (мемо + защита
  от циклов); пересчёт мимо владельца запрещён.
- **Запрещён ordinal coupling ([fact.no-ordinal-coupling]):** два независимых контейнера одного набора не связываются по индексу;
  связь — по ключу (имя/id) либо один контейнер записей.
- **Контракт ≠ реализация ([builtin.contract-not-implementation]):** интерфейс владеет именами и контрактами, реализация добавляет члены
  единственным оверлеем; слияние — ровно один запрос.
- **Architecture anti-patterns (запрещены):** `double-bookkeeping` (вторая запись о том же факте),
  `shadow-cache` (локальная копия факта без владельца и инвалидации), `recompute-instead-of-query`
  (пересчёт факта мимо владельца), `derived-as-source` (производное как источник истины),
  `stringly-typed identity` (типизированный факт представляется текстом и разбирается из текста вместо
  типизированного идентификатора/поля таблицы; **строковая идентификация — имя как ключ — сохраняется**),
  `eager-derived-materialization`.
- **Чтение производного — только через аксессор владельца;** новый потребитель не копирует данные ([fact.owner]/[layer.owner-transfer]).
- **Имя аксессора — по факту:** `fieldsOf`/`identityOf`/`is<Predicate>`; стиль имён (`getData`/`getInfo` и т.п.)
  — предмет `CODESTYLE.md`, а не отдельного архитектурного id.
- **Инвариант, обязанный выполняться всегда → `EXPECT(...)`/`FAULT(...)` с диагностикой.** `EXPECT` работает
  и в release (это ICE с бэктрейсом); `ASSERT`/`VERIFY` — только debug-предположения (отключаются под `NDEBUG`).

### 5. No fallback for invalid data - raise an error (use FAULT and EXPECT with a diagnostic)

**Invalid input → FAULT or EXPECT, never use a silent fallback.**

- Any function that receives invalid data **must** call FAULT() or EXPECT(), not return {}, nulllopt, or any silent default result.

- When changing the API contract, update your tests to reflect the new contract. Fallback code cannot be added to satisfy old test requirements.

- An empty value for std::optional is only allowed when the value is missing. It is invalid when invalid input data is passed (an error/FAULT/EXPECT must be returned).

- Every `EXPECT()` and `FAULT()` call must include a human-readable diagnostic string:
  - `FAULT("description", args...)` - description is the first argument;
  - `EXPECT(expr && "description")` - description is added via `&& "..."`.
  - A bare `EXPECT(expr)` without a description is allowed for obvious checks only.

- **`EXPECT`/`FAULT` (ICE) — только для недостижимого из пользовательского кода** (`ARCHITECTURE.md` [ice.only-unreachable]).
  Любое условие, **выразимое синтаксисом/пользовательским вводом** (конфликт имён, неоднозначная форма
  объявления, невалидная комбинация), закрывается **диагностикой** слоя-владельца ([diag.fail-closed]/[diag.ice-and-recovery]/[diag.layer-matches-check]); `EXPECT` для
  него запрещён. «Пользовательски-выразимо» = достижимо репро-примером на `.src`; проверка — поведенческим
  тестом (нет ICE на well-formed и на пользовательски-невалидном входе) и краш-регресс-набором.

- **Fix-it — где есть однозначная замена** (`ARCHITECTURE.md` Decisions; `diag::FixitSuggestion`,
  `DiagnosticEngine::fixit`). Если диагностика вызвана чисто синтаксической однозначной ошибкой формы
  (неверная запись маркера/разделителя, пропущенный `;`, лишние/недостающие скобки), она **сопровождается
  fix-it** с точной заменой; тест проверяет и диагностику, и fix-it. Fix-it не является источником истины и
  не ослабляет fail-closed ([diag.fail-closed]).

### 6. No Implicit Backward Compatibility

**Don't preserve history unless asked.**

- Never maintain backward compatibility unless explicitly required.
- Remove old code without deprecation layers or comments explaining removal.
- Breaking changes are default unless compatibility is specified.

### 7. Read and obey comments

**Always read comments and execute explicit requirements stated in them.**

- Comments may contain critical constraints (e.g. "The output directory cannot be deleted!").
- Never ignore, override, or remove a comment that states an explicit requirement.
- If a comment contradicts your intended change, stop and reconsider.

### 8. Use of Git or `.git` is prohibited.

**Use `.git` or any changes from `git`, or modifying or reorganizing Git data in any way, is strictly prohibited.**

- Any use of the `git` (including reading history ) is prohibited.
- Deny reading of the `.git` directory.
- Not allowed reading `git` history or creating stash.
- `grep` MUST **exclude** `.tasklog`, `.git`, `_build`, `.trust`, `node_modules`, `.cache` and other temporary/derived dirs (never scan them for patterns; never `grep -r` over the whole repo so they get included). **Обязательная форма** - явные `--exclude-dir` для всех временных/производных каталогов, а лучше и сужение корня поиска:
  - `grep -rn '<pattern>' src include test examples cmake --exclude-dir={_build,.tasklog,.git,_trust,.trust,node_modules,.cache}`
  - Нельзя: `grep -rn '<pattern>' .` (без исключений), `grep -rn '<pattern>' src` (если в `src` попадают производные файлы), поиск в `_build`/`.tasklog`/`.git` целиком.
  - `search_codebase`/поиск по коду - только по исходным каталогам (`src`, `include`, `test`, `examples`), без `_build`, `.tasklog`, `.git`.

---

## Quality Assurance

### 9. Follow CODESTYLE

**All code must follow [CODESTYLE.md](CODESTYLE.md) - naming conventions, formatting, prohibited and required patterns.**

- The naming conventions, formatting, prohibited and required patterns, code rules must follow [CODESTYLE.md](CODESTYLE.md)
- For compiler options and build targent in `CMakeLists.txt`.
- Format with `clang-format` (or the versioned binary `clang-format-<CLANG_VERSION>`) **BEFORE the build and BEFORE running tests — never after**. Rationale: formatting rewrites code, so the build/tests must run on the formatted source that will be committed; running them on unformatted code and formatting afterwards invalidates the results.
- Run `clang-tidy` and fix all warnings.

### 10. Tests Are Non-Negotiable

**Every change needs test coverage. Never disable or skip tests.**

- Write tests for additions and modifications: normal paths, edge cases, errors.
- Never remove, skip, or disable tests without explicit permission.
- Fix underlying code on failure -- do not silence the test.
- **Тяжёлый тест, компилирующий реальный C++, обязан разделять фазы:** лёгкая фаза (`--emit-cpp` +
  `%FileCheck`, проверка сгенерированного C++) выполняется всегда; compile-only фаза (`%trust -c` под
  `%compile-only`) — always-on, ловит невалидный C++ без стоимости link/run; гейтится только тяжёлая фаза
  (compile+link+run) через `%run-if-full`. Тест целиком НЕ пропускается — пропускается только тяжёлая часть
  (`SKIP heavy part`), лёгкая и compile-only всегда проверяют кодоген.

#### 10.1 Large refactor with mass edits: test isolation (sanctioned exception)

**For an architectural refactor whose intermediate states deliberately violate consistency
(second owner of a fact, partially migrated consumers) and whose test surface is rewritten
en masse, the test suites may be temporarily excluded from the build** — only with explicit
user permission and only for the duration of the stage. Purpose: keep the product build green
(`_build/trust-build.sh`) while the language model / component boundaries are being reworked, instead of
failing every suite on every intermediate step.

Order of execution (mandatory for such stages):

1. **Isolate tests.** Flip the single explicit switch `TRUST_REFACTOR_SKIP_TESTS=ON`
   (root `CMakeLists.txt`; default OFF) so `test/` suites are excluded from the build.
   The product libraries and binaries MUST still build (`_build/trust-build.sh` → 0 errors).
2. **Refactor + tests for the NEW contract only.** Perform the rework and add tests that pin
   the NEW behaviour/contract (intermediate goal: proof that the refactor itself is correct).
3. **Restore tests stage by stage.** Re-enable the previously isolated suites in
   independently verifiable portions, adapting each to the new architecture (one step at a
   time, never "all at once").

**Why this order (rationale).** The order is deliberate and cannot be collapsed:
- **Isolate first** keeps the build clean (`_build/trust-build.sh`) from the very first step, so a broken intermediate
  state (second owner of a fact, unmigrated consumer) is never mistaken for a product defect,
  and the refactor can proceed through deliberately inconsistent states.
- **New-contract tests are the ONLY verification while the rewrite is in flight.** They pin the
  NEW behaviour/contract — the intermediate goal is proving that the refactor itself is correct,
  independent of the old suite (which pins the OLD architecture and would otherwise fail on every
  step or force keeping the old structure alive).
- **Restore last, one verifiable portion at a time.** Adaptation is attributable per portion;
  "restore all at once" defeats the purpose (an all-or-nothing step hides which consumer/zone
  still violates the new architecture). Tests are ALWAYS adapted to the code, never the reverse
  (§10).

**Stepwise migration of a fact (temporary second owner — refactoring window only).** When a single
fact moves between components and one atomic edit is impractical, the migration MAY proceed in
verifiable green steps by giving the OLD representation a temporary, explicitly marked alias name
(e.g. `LegacyCppTypeFacts`) while the NEW owner is added under the final name. This is the ONLY
sanctioned way to hold two representations of a fact, and only inside the isolation window above.
Constraints:
- (a) allowed ONLY inside a declared architecture-refactor stage (the isolation window);
- (b) the temporary name MUST carry a comment marking it as a second owner of the refactoring window
  and naming the stage that removes it (e.g. `// ВТОРОЙ ВЛАДЕЛЕЦ (окно рефакторинга 09b-2ε), удаляется в ε4`);
- (c) it exists ONLY to keep the build green (`_build/trust-build.sh`) between steps and MUST be deleted by the stage's
  final step (ε4 / "deletion test" — `grep` finds no reference to the alias);
- (d) a temporary alias left in a finished stage is a defect (same weight as a leftover previous
  implementation); collapse `grep` by the alias name is part of the final DoD.

Target DoD of the stage: switch back to `TRUST_REFACTOR_SKIP_TESTS=OFF` (tests are the
default again); `_build/trust-build.sh` — 0 errors; `timeout 900 _build/trust-build.sh --target run_tests` — all suites green; no
leftovers of previous implementations (`grep` / "deletion test").

Rules: the switch is TEMPORARY and explicit — leaving it ON in a finished stage is a defect;
a permanent "skip tests" default is forbidden (§10). Intermediate red build/test is allowed
only inside the stage boundaries (see the consistency-break exception in `.clinerules/TASK.md`).

#### 10.2 No partial stage completion (ledger полноты согласованного скоупа)

**Согласованный скоуп закрывается по пунктам, а не по факту зелёной сборки.**

- Согласованный скоуп в `.tasklog/<taskid>.md` — нумерованный checklist проверяемых пунктов.
  Для каждого пункта ведётся статус `DONE` (с доказательством: файл/символ/тест/команда),
  `REJECTED` (только явное решение пользователя) или `OPEN` (что осталось и почему).
- Definition of Done этапа закрыт только когда ВСЕ его пункты `DONE`/`REJECTED`;
  частично реализованный этап имеет `OPEN` и не числится выполненным.
- Задача НЕ завершена при наличии `OPEN`-пункта в согласованном скоупе. Зелёные
  `_build/trust-build.sh` и `run_tests` — необходимое, но недостаточное условие.
- Остаток нельзя молча исключить, переформулировать как выполненное или отложить в backlog
  без явного согласия пользователя: он либо устраняется, либо пункт переоткрывается (`OPEN`).
- FINAL-аудит проверяет каждый пункт по фактическому коду и тестам, а не по тексту плана;
  найденный остаток блокирует завершение задачи. AUTONOMY не отменяет полноту согласованного
  скоупа: автономные решения касаются способа выполнения, а не подмены/отбрасывания пунктов.

- Tests **MUST** never be silently skipped - missing test infrastructure (GTest, lit, python3, etc.) is a **BUILD FAILURE, not a silent skip or GTEST_SKIP()**.
- Do not delete generated/output files unless asked.
- All tests **MUST** be executed with a timeout (e.g., via `timeout` command) to prevent infinite loops or resource exhaustion.
- **Ожидание фоновой сборки/тестов:** при опросе фоновых команд использовать РАЗНЫЕ интервалы и не повторять одинаковые паузы подряд; одинаковые повторяющиеся вызовы могут быть ошибочно приняты за зацикливание модели.
- **Tests are ALWAYS adapted to code changes, NEVER the reverse.** If a change intentionally alters behavior/structure (incl. AST/term shape, grammar, codegen), update the affected tests to reflect the new contract. Do NOT revert/weaken a correct change to keep outdated tests passing. This also applies to parser tests that pin internal term/AST structure: they must be updated alongside the change.
- **Тест обязан проверять ТРЕБУЕМОЕ (целевое) поведение, а не фиксировать текущее.** Тест — КОНТРОЛЬ требований, а не спецификация: требования фиксируются в `ARCHITECTURE.md` (каталог требований) и `MEMORY.md` компонента; тест проверяет соответствие им и падает при нарушении. Тест, закрепляющий ошибочное/нецелевое поведение (в т.ч. «зелёный» тест на баг, ослабленное ожидание, `GTEST_SKIP` на месте проверки), — дефект теста. Изменение требования ради «зелёного» теста запрещено: правка теста допустима только после того, как целевое поведение установлено архитектурой.
- **Запрещено использовать наблюдаемое (ошибочное) поведение теста как аргумент для подгонки кода под неверные ожидания.** Нельзя менять/ослаблять корректный код, чтобы «удовлетворить» неверный тест; нельзя объявлять задачу выполненной на основании зелёного теста, чьё ожидание не соответствует целевому поведению. Правильное действие — исправить тест под целевой контракт (и, при необходимости, устранить дефект в коде). Ссылка на «тест так ожидает» не является основанием ни для правки кода в сторону неверного поведения, ни для отказа от требования `ARCHITECTURE.md`.

### 11. Architecture and Persistent Memory (`MEMORY.md`)

**Do not read header or source files to analyze architecture.**

- The `MEMORY.md` file, when present, is the **sole source** of architectural information and of
  persistent memory for its scope (architecture + facts, decisions, relations). The component root
  `include/<component>/MEMORY.md` describes **only the public interface and general component
  rules**; implementation details live in `include/<component>/<internal-dir>/MEMORY.md` (each
  internal-dir file also covers the matching `src/<component>/<internal-dir>/`). Read the root file
  first, then the internal-dir file for the touched files.
- **A `MEMORY.md` is optional where no invariant is non-derivable** — the decision is made by
  content (is there a semantic trap that cannot be read off the code/API?), never by file size or
  file count. Where it exists, its non-obvious invariants are the WHY comments of the code and the
  file itself.
- When present, the file keeps the mandatory header and sections defined in
  `.clinerules/README.md`.
- A root `MEMORY.md` at the project root holds project-level facts, decisions, and
  cross-component relations.
- Read individual source/header files only when the task explicitly requires it or when modifying that specific file.
- Do not scan the project for "understanding" - read `MEMORY.md` or `README.md` first.
- **Exception**: when the task requires modifying/refactoring a specific type, read its complete
  definition (all fields, semantics, relationships) first - see `.clinerules/TASK.md`
  («Read structures before refactoring»). This does not contradict the rule: full type reading
  is done for the type being changed, not for analyzing the architecture.

### 11.1 Раскладка компонента (internal-подкаталоги)

- Корень `include/<c>/` — публичный интерфейс и общая архитектура: `CMakeLists.txt`, объявленные
  `PUBLIC_HEADERS`, `MEMORY.md`, `README.md` (обязателен для компонента) и интерфейсные/контрактные
  документы (описание опций CLI, публичных контрактов и т.п.). Детали реализации — в internal-подкаталогах;
  `README.md` внутри подкаталогов не требуется, знания реализации — в `MEMORY.md`, если нужны.
- Детали — в подкаталогах: `INTERNAL_DIRS` (`include/<c>/<dir>` и/или `src/<c>/<dir>`) или `PUBLIC_DIRS`
  (намеренно публичные, напр. `runtime/trust`). Подкаталог рекурсивен, классификация — по длиннейшему
  объявленному префиксу (`cmake/internal_dirs.cmake`).
- Реализация не лежит в корне `src/<c>/`: компонент, спроектированный как одна единица трансляции,
  объявляет флаг `ROOT_TU` в СВОЁМ манифесте (`trust_component(<c> ROOT_TU ...)`) — намерение рядом с
  компонентом, а не в центральном списке.
- Публичность include — ФИЗИЧЕСКАЯ (`cmake/header_view.cmake`): цель видит своё дерево + публичные виды
  объявленных деп; чужой internal-заголовок или необъявленная депа — ошибка компиляции. Каталог,
  достижимый из публичных заголовков, объявляется `PUBLIC_DIRS` (declaration = reality).
- Гейты (проверки среды сборки, §16): `subdir_layout_guard` (раскладка + `ROOT_TU`),
  `public_api_guard` (полнота/объявленность API, классификация подкаталогов), `component_kind_guard`
  (вид компонента и чистота декларации; `PUBLIC_COMPILE_OPTIONS` не ослабляет `-Werror`).
- Термин для каталога — «internal-подкаталог» / «публичный подкаталог» («зона»/`zone` — запрещены).

### 12. Keep file `MEMORY.md` and `README.md` Synchronized

**`MEMORY.md` and `README.md` must always reflect the actual implementation.**

- Optionality (§11) does not relax synchronization: a `MEMORY.md` that exists must match the code.
- If a code change reveals a discrepancy between `MEMORY.md`, `README.md` and the code - stop and report it.
- Update `MEMORY.md` in the same change set as the code modification.
- Mismatch between `MEMORY.md` or `README.md` and implementation is treated as a bug.

### 13. Source of documentation `docs/content`

**The Russian-language section `docs/content/ru` is the ONLY original source of documentation.**

- `docs/content/en` is a synchronous translation of `docs/content/ru` and is never an original source:
  it is edited only together with the corresponding `ru` change. English pages must not link to
  Russian-language originals (ru.wikipedia, habr.com/ru, etc.); use English equivalents or drop the link.
- The documentation serves as the basis for creating a site (taking into account the language prefix), so all links and anchors are written in English letters.
- The documentation describes the project's vision for its ultimate goal and may differ from the current implementation. Unrealized capabilities should be clearly identified (highlighted).
- **`docs/content` — только пользовательская документация. Материалы разработки (правила сборки, внутренние инструкции, соглашения об инструментах) туда писать ЗАПРЕЩЕНО:** их место — `AGENTS.md`, `CODESTYLE.md`, `README.md`, `MEMORY.md` компонентов и `.tasklog/`.
- Documentation serves only as a reference. A more important source of information for work is the task description or architecture.
---

**These guidelines are working if:** fewer unnecessary changes in diffs, fewer rewrites due to overcomplication, and clarifying questions come before implementation.

---

### 14. Build: options in `cmake/` zones, memory-aware parallelism

Корневой `CMakeLists.txt` содержит только последовательность `include(...)`; опции сборки объявлены в зонах `cmake/`: [`cmake/project_options.cmake`](cmake/project_options.cmake) (режимы, целевая матрица `TRUST_SECOND_CXX`, трассировка, отладочная информация, `TRUST_LIT_FULL`), `cmake/ccache.cmake` (`TRUST_USE_CCACHE`/`TRUST_CCACHE_MAXSIZE`), `cmake/parallelism.cmake` (`TRUST_BUILD_JOBS`/`TRUST_BUILD_MEMORY_*`), `cmake/build_wrapper.cmake` (`TRUST_TEST_JOBS`), `cmake/test.cmake` (per-test пределы), `cmake/testing.cmake` (`TRUST_REFACTOR_SKIP_TESTS`) и `test/**/CMakeLists.txt` (тестовые). Политика параллелизма
реализована ОДИН раз в `cmake/parallelism.cmake` (числа и формула — только там); соглашения о путях,
манифесте компонента и публичном API проверяются автоматически (`trust_component` + `cmake/check_*.cmake`).

- Сборка: `_build/trust-build.sh` (единственная точка запуска; `_build/Makefile` создаёт сам CMake
  автоматически при configure — рукописного Makefile-прокси нет). `-j` вручную
  НЕ передаётся — число задач вычисляется из ДОСТУПНОЙ памяти (MemAvailable) и запаса в cgroup.
- Тесты: `timeout 900 _build/trust-build.sh --target run_tests`.
- Трёхфазные тяжёлые lit-тесты (`TRUST_LIT_FULL`): тест, компилирующий реальный C++, обязан иметь
  **лёгкую фазу** (`--emit-cpp` + `%FileCheck`, проверка сгенерированного C++), выполняемую **всегда**;
  **compile-only фазу** (`%trust -c` под подстановкой `%compile-only`, always-on — выполняется и при
  `TRUST_LIT_FULL=OFF`, ловит невалидный C++ без стоимости link/run); и
  **тяжёлую фазу** (compile+link+run), обёрнутую подстановкой `%run-if-full`.
  **В dev по умолчанию опция OFF**: тяжёлая фаза пропускается (подстановка печатает `SKIP heavy part:
  TRUST_LIT_FULL=OFF`, rc 0), лёгкая и compile-only — нет; тест остаётся в отчёте `PASS` (не `UNSUPPORTED`).
  **Перед завершением задачи обязателен полный прогон**: `cmake -B _build -DTRUST_LIT_FULL=ON`, затем
  `timeout 900 _build/trust-build.sh --target run_tests`. **В release `TRUST_LIT_FULL=ON` всегда**
  (`OFF` — `FATAL_ERROR`). Опция влияет только на lit; `ctest`/`examples`/`integration`/`vscode`/`package`
  идут всегда. Вывод lit: полный — `Total Discovered Tests: N`, `Unsupported: 1` (штатный
  `debug/release_unavailable`); быстрый — тяжёлые части печатают `SKIP heavy part`, сами тесты остаются `PASS`.
- Фоновая сборка: `_build/trust-build.sh --background <name> [args...]`; ожидание — ОДИН вызов
  `_build/trust-build.sh --wait <name>` (должны быть разные временные интервалы, чтобы повторяющиеся одинаковые вызовы не были приняты за зацикливание).

### 15. Запрет формальных метрик вместо смысловых критериев

**Проверка — по смыслу, не по счётчику.**

- В систему сборки (`cmake/`, `CMakeLists.txt`, тесты, гейты) **запрещено вводить** проверки,
  основанные на размере файлов, количестве строк/функций, количестве пунктов/записей документации,
  байтовых лимитах и любых порогах объёма. Формальный поиск без анализа контекста не отличает
  нарушение от легитимного случая и потому не может быть критерием корректности.
- Допустимая проверка — смысловая: тип-система (`static_assert`, приватность, `friend`), проверка среды
  сборки (границы компонент, раскладка файлов, зависимости) — см. §16, поведенческий тест (вход →
  наблюдаемый результат), явное объявление намерения (например, список компонентов-одно-TU) вместо порога
  размера.
- Единственное исключение — разбор синтаксиса, где длина списка является частью грамматики
  (сегменты include-пути, поля записи матрицы), а не оценкой качества.
- Существующие проверки такого рода **удаляются**, а не «уточняются»: порог нельзя сделать
  корректным, меняя число. Замена — смысловое правило или отсутствие проверки.

### 16. Сборка ≠ проверки: архитектурные проверки вне системы сборки

**Сборка гарантирует только корректность кода и целостность среды сборки; проверки архитектурных требований — только тестами.**

- Система сборки (`cmake/`, `CMakeLists.txt`, `trust_component`, `make`) гарантирует **только корректность
  кода** (сборка/линковка) и **целостность среды сборки** — раскладку файлов, классификацию подкаталогов,
  зависимости компонент и доступность публичного API. **Только эти проверки допустимы в системе сборки.**
- **Запрещено** включать в систему сборки любые иные проверки архитектурных требований
  (`ARCHITECTURE.md`) — детекцию «единственного механизма», домены имён, «чистоту» бэкенда, сопоставление
  требований и артефактов и т.п., в том числе в виде поиска маркеров/подстрок по исходному тексту.
  Сборка и проверки — разные зоны ответственности; смешивать запрещено.
- **Архитектурные требования проверяются исключительно тестами** (`test/`): тип-система, «тест удаления»,
  поведенческий тест. Поиск маркеров/подстрок по исходному тексту критерием не является: он ложно
  срабатывает на комментарии и строковые литералы и фиксирует орфографию, а не факт.

## Persistent Memory (`MEMORY.md`)

Persistent memory is stored in `MEMORY.md` files together with the architecture documentation:
one per component/directory plus a root project-level `MEMORY.md`. There is **no separate
memory server**.

### Scope

- Root `MEMORY.md` - project-level facts, decisions, and cross-component relations.
- Per-component `MEMORY.md` - the component's architecture and persistent facts relevant to
  that directory (its context/scope).
- **Any directory/component may contain its own `MEMORY.md`**; the file describes the context
  of the directory where it is located. Root component files live in `include/<component>/`;
  implementation-detail files live in `include/<component>/<internal-dir>/` (internal directories
  have no own `CMakeLists.txt` and are not components); `test/` has its own.

### Rules (summary)

- Authoritative format - mandatory header metadata (`scope`, `role`, `last_reviewed`,
`review_period`) and mandatory sections (`## Architecture`, `## Facts and
invariants`, `## Decisions`, `## Relations`), as well as the rules for periodic
checks - are defined in `.clinerules/README.md`.

- Detailed criteria for what can/should be stored in `MEMORY.md` - see `.clinerules/TASK.md`

("Component Knowledge Check").

- Key principles: store only brief facts that are **difficult to determine** from code/API/documentation;
no timestamps, no error/task statuses, no plans (these should be in `.tasklog/`); Before adding, check for duplicates and, if necessary, shorten the information in the file, keeping the most important information in a more compact form; update the `last_reviewed` value after each review;

## Autonomous mode (AUTONOMY)

When the user activates the autonomy workflow (`.clinerules/workflows/AUTONOMY.md`), it takes
priority over every "stop and ask / stop and report options" clause of `.clinerules/TASK.md`
(see its "Autonomy override"). In autonomy:

- **Never stop to ask for a decision and never stop merely to present options.** Make the
  architecturally sound choice (analogous solutions in this codebase or industry practice), execute
  it, and record it under "Autonomous decisions" in the tasklog with the rationale.
- **An architecture change required to complete the agreed DoD is not a reason to stop.** It is a
  necessary consequence of the task: proceed, applying the consistency-break exception
  (`.clinerules/TASK.md`) and, for a mass test-surface rewrite, the `TRUST_REFACTOR_SKIP_TESTS`
  isolation (AGENTS §10.1).
- **Deferred / unrelated work is not a reason to stop:** record it in the tasklog (a backlog file
  only with explicit user approval) and continue with the agreed scope.
- **A merely large stage is not a reason to stop:** split it into independently verifiable
  sub-steps and continue (`.clinerules/TASK.md`, scope rule 6).
- **Control of correctness is on the FINAL stage, not on intermediate states.** Intermediate states
  may be red (consistency-break exception); "green" is never required of every intermediate step.
  The task is complete only when the final `_build/trust-build.sh` is 0 errors, the final
  `_build/trust-build.sh --target run_tests` is green,
  and no leftovers of previous implementations remain ("deletion test").
- Report instead of continuing only when progress or verification is genuinely impossible for a
  reason outside the repository (missing toolchain/compiler/dependency, unavailable resource), or
  when the action is irreversible/destructive. Otherwise the agent continues to completion and
  publishes the list of autonomous decisions at the end of the task.