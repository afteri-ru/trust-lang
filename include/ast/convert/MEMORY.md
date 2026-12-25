# MEMORY.md

> scope: include/ast/convert
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

`TermToAstConverter` — loader-free конвертация Term→AST; внутренние хелперы — `term_to_ast_internal.hpp`,
обход — `term_visitor.hpp`; `jump_targets.hpp` — `JumpTargetsT<Target>`: единое правило целей
break/continue для HIR-lowering и CFG (реэкспорт через публичный `ast/clone.hpp`).

## Facts and invariants

- **`convertChild`/`convertChildren`/`convertModuleBody` объявлены ТОЛЬКО в публичном
  `ast/term_to_ast.hpp`;** `term_to_ast_internal.hpp` его включает и держит лишь внутренние хелперы.
- **`CheckAreaStmt`/`DebugStmt` из маркеров** строятся как ЛИСТ (не generic dispatch, не ContextMacro);
  атрибуты-требования CheckArea добавляются как manual=false; Debug-узел семантика УДАЛЯЕТ, транспилятор
  на нём — `FAULT`.
- **MODULE-конвертация — только рекурсивная конвертация данных:** загрузку и конверсию тела выполняет
  `ModuleLoader`, конвертер loader-free, индекс модуля берётся из `Term::m_moduleIndex`.
- **⚠ Trust-контракты:** `collectChildren()` их пуст — обходят явно (`m_expr`); маркеры с ВЕДУЩИМ `@`
  (`}@` конфликтует с `@@`). ⚠ trust-контракт-термы после имени кладутся в `m_sequence` терма-имени →
  `hasConvertibleChildren` обязан их ПРОПУСКАТЬ, иначе имя с контрактами (`x @{...@} := ...`) станет
  `CallExpr`.
- **⚠ `visit_ASSIGN` → `TYPE_DEFINE` в ДВУХ случаях:** RHS — `CLASS` (реализация типа) и LHS — терм ТИПА
  (`:A ::- T;` — ВТОРОЕ имя существующего типа; вызов `:Name(...)` исключён по `m_args`). Остальные `=` —
  присваивание/деструктуризация.
- **⚠ `SYSTEM_NAME` — три контекста, один источник:** в позиции имени объявления `declNameFromTerm`
  переводит литерал системного имени в dunder; в call-позиции `visit_SYSTEM_NAME` канонизирует поверхностное
  имя в reserved `_name_of_`-форму; как аргумент — отдельный узел `SystemName`. Обычный call-путь не
  путает пользовательскую `fields(...)` с рефлектором; неизвестный символ — ошибка.
- **⚠ `convertForKind<K>` определён ТОЛЬКО в `term_to_ast.cpp`.** Прямые вызовы из других TU
  (`term_to_ast_decl.cpp` → `TypeDecl`; `term_to_ast_expr.cpp` → `MathOp`, `AssignOp`, `RefTakeExpr`) требуют
  ЯВНЫХ инстанциаций в `term_to_ast.cpp` — иначе linker: undefined symbol `convertForKind<Kind>`.
  При `-O3` (release) имплицитная инстанциация не эмитится, если вызов заинлайнен (Debug маскирует
  пропуск). Добавляя прямой вызов `convertForKind<Kind>` в новой TU — добавь explicit instantiation.
- **⚠ `visit_TAKE` — специализация (операнд в ЕДИНСТВЕННОМ ребёнке `m_right`):** generic-путь разворачивает
  `m_right`-цепочку и для `*h.x` (операнд — FIELD `h.x`) добавляет лишний ребёнок `x`. RefTakeExpr/RefMakeExpr
  несут ОПЕРАНД (не список операторов); их `m_body` понижается без `SemicolonStmt` (`isOperandSequenceKind`, `ir/hir`).
- **⚠ `:Type(args)` в позиции аргумента: `argIsTypeForm` различает тип и значение по call-аргументам.**
  TYPE-терм БЕЗ call-аргументов — типовая форма (`:Rational`, `:MyClass<:Int8>`); TYPE-терм С
  call-аргументами (`:UInt8(x)`, `type_call`) — КОНСТРУКЦИЯ значения. Иначе `:A(:B(x))` ложно трактуется
  `isAllTupleTypeArgs` как параметризованная АННОТАЦИЯ, и внешний узел теряет значение (`cannot assign a type`).

## Relations

- `syntax` (Term), `ast/nodes` (классы), `module_loader` (модульные тела), `semantic`.
