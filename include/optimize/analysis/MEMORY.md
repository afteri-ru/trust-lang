# MEMORY.md

> scope: include/optimize/analysis (+ src/optimize/analysis)
> role: persistent-memory
> last_reviewed: 2026-12-19
> review_period: 30

## Architecture

Зоны стадии: `binding` (декларация: узлы/тело/сигнатура) → `eligibility` (политика: допуск, кандидаты) →
`usage` (факты использования) → `decision` (cost-model T1/T2/T3 и единицы) → `materialize` (единственный
писатель факта `representation::RepresentationTable`). `FunctionGroup` — один контейнер записей ([fact.no-ordinal-coupling]) из трёх
подзаписей с единственным писателем каждая. Диагностика — `report.cpp` (интерфейсы зон `diag`/`<format>` не
видят).

## Facts and invariants

- **⚠ Сайт вызова — ВХОЖДЕНИЕ узла и записывается ОДИН раз:** `...` (Fill/Repeat) повторяет один
  `AstNodePtr` в нескольких позициях, а клон HIR сохраняет sharing; повторная запись того же `CallExpr*`
  нарушает контракт `addSiteUnit` (ровно одна запись) и дублирует диагностику `arg-wide-arg`.
- **⚠ Значение аргумента и узел параметра по ПОЗИЦИИ — единая проекция `ast` (`value_slots.hpp`):**
  `ast::argumentValueAt`/`ast::parameterAt`; зона `optimize` их не дублирует.
- **⚠ «Открытость» — один предикат владельца `types`:** `isOpenRepresentationMember` (`INVALID/Any/Auto`)
  используют и `valueLevelOf` (`classify.hpp`), и `closedUnionOf`; собственной композиции правила нет.
  `valueLevelOf` — уровень ЗНАЧЕНИЯ одиночного типа (T1/T2/T3); сводимость НАБОРА (член-набор →
  `kMemberIsSet`) — иной вопрос `closedUnionOf`, а не противоречие.
- **⚠ Единицы специализации схлопываются по `FunctionIdentity::sameSemanticType`,** а не по равенству
  `TypeId`: разные `TypeId` могут отображаться в один C++-тип, и перегрузки стали бы неразличимы.
- **⚠ Уровень и hotness — независимые оси:** `@[cold@]` запрещает только специализацию, но не понижает
  T1/T2; `@[hot@]` разрешает специализацию, но не отменяет T1 для одного типа.
- **⚠ Порог `arg-type-limit` — вход `decision` (глобальный флаг), а не поле группы:** его копия в
  `PolicyFacts` была бы энергичной материализацией производного и дублем глобального факта. Per-function
  политика выражается полем `PolicyFacts` у владельца (`eligibility`), а не копией значения флага.
- **⚠ `valueLevelOf` вынесен в `classify.hpp`:** `level.hpp` (словарь/политика) включается из `diag.hpp` и
  `decision.hpp`; включение `type_predicates` раньше `union_closure` делает `isTypeSetType` невидимым
  (циклический порядок `type_predicates → type_system → union_closure`).

## Decisions

- `FunctionGroup` — один контейнер записей, а не параллельные контейнеры по индексу ([fact.no-ordinal-coupling]).
- `usage` собирает сайты для ВСЕХ привязок; фильтрация «нужно ли решать» — в `decision` по политике
  (зона не читает состояние другой зоны).
- Причины отказа не хранятся ([write-point-check]): `eligibility` сообщает в точке, `decision` — по данным `UnionClosure`.
- `ReprLimit` — сильный тип: уровень и порог нельзя переставить в аргументах.

## Relations

- `types` (`closedUnionOf`, `UnionClosurePort`, `FunctionIdentity`), `representation` (форма единицы и
  таблица факта), `semantic` (сигнатура/`DeclId`/материализованный тип значения), `ir` (HIR, hotness),
  `ast` (обход), `diag` (регистрация и эмиссия).