# MEMORY.md

> scope: include/transpiler (public API)
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

`CppTranspiler` — единственный публичный API (`transpiler/transpiler.hpp`, флаги — `transpiler/emit/diag.hpp`):
фасад-драйвер (`driver/`), HIR-вход, данные анализа — только из полей узлов. Транспилятор — ТОЛЬКО
кодогенерация (анализ структуры зашит lowering'ом). Конструируется из порта `CodegenServices` (псевдоним
единого порта прогона `RunServices`, `session/run_services.hpp`), собираемого `Pipeline`; поэтому
`session_lib` — PUBLIC-зависимость.

| internal-подкаталог | ответственность |
|---|---|
| `transpiler/emit/` | `CppEmitContext` и эмиттеры Decl/Stmt/Expr/Contract; все детали эмиссии — там |
| `transpiler/type/` | `TypeEmitter`/`TypeNameResolver`/`TypeIncludeCollector`: C++-имя, include/link/POD |
| `transpiler/module/` | модульные юниты: заголовок модуля, out-of-line, umbrella-фасад |

## Facts and invariants

- **⚠ Вход — HIR** (клон AST + lowering): исходная AST не читается/не мутируется; `SemicolonStmt`, метки/goto,
  временные материализованы; MIR не подаётся. Данные анализа — только из полей узлов; `SymbolTable` не
  передаётся.
- **⚠ Одна единица — один транспилятор:** транзиентные факты эмиссии не переживают второй `generate*`;
  повторный вызов — ICE (E6/R1).
- **Term-изоляция:** транспилятор не обращается к Term — только `MapperRange`/текст узлов-носителей.
- **⚠ Runtime-дескрипторы — по планам, а не по виду оператора:** `runtimeMetadataNeedOf` над
  `TypeCheckPlan`; повторного решения по `m_op`/`Group` в кодогене нет.
- **Класс эмитит ЕДИНЫЙ `DeclEmitter::emitCppClass(CppClassSpec)`:** record, обёртка нативного типа и
  генерируемый builtin-класс лишь собирают спеку. Члены — в порядке объявления; доступ — по
  `AstNodeBase::visibility`.
- **⚠ C++-имя нативной привязки кодоген НЕ хранит:** читается у `target::DeclCppFacts` по `DeclId`;
  предикат `@[matcher]` резолвит семантика, кодоген по тексту не резолвит (R53).
- **Наборы типов как ЗНАЧЕНИЕ** кодоген не эмитит — явная ошибка; копий семантических фактов нет
  (форма/тип/имя — через аксессоры `types`, R1/R14).

## Decisions

- **Временные переменные создаёт ТОЛЬКО анализатор (lowering)** — реальные узлы AST с уникальным именем и
  выведенным типом; исключения: entry в однофайловом режиме, `x :=: _`, постфиксный `x++`/`x--`.
- **Init-условия:** `m_init` эмитится отдельным C++-блоком с вложенным оператором; кодоген временных не
  создаёт, `$^` в init/условии запрещён семантикой.
- **Кодоген НЕ зависит от анализатора:** общие продукты — `include/analysis`; режимы — данными.

## Relations

- `ast`, `types`, `analysis`, `target` (целевые факты), `session` (порт прогона), `pipeline`; детали —
  `emit/MEMORY.md`, `type/MEMORY.md`, `module/MEMORY.md`.
