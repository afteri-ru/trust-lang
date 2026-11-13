# MEMORY.md

> scope: include/types
> role: persistent-memory
> last_reviewed: 2026-11-22
> review_period: 30

## Architecture

Закрытая система типов: `TypeKind` — идентификация без реестра; `TypeSystem` — метаданные
пользовательских/параметризованных типов; `TypeId` — identity-view, `QualType` — qualifier-view того
же raw (определение и представление — `types/type/MEMORY.md`). Наружу — `TypeReadModel` (read-only) и
зоны записи; разрешение вызова — из `types/call`.

| internal-подкаталог | ответственность |
|---|---|
| `types/call/` | `resolveCall`, сигнатуры методов, binder'ы, унификация шаблонов, операторы, отношение проверки типов |
| `types/func/` | `FunctionIdentity`: каноническая идентичность сигнатур/перегрузок |
| `types/names/` | `StorageKey`, видимость на сайте импорта |
| `types/registry/` | реестр/зоны, интернирование, структурные виды, builtin-ядро |
| `types/subst/` | подстановка типовых параметров, унификация |
| `types/type/` | модель `TypeData`, `RefType`, представление `TypeId`, `MethodKey` |

## Facts and invariants

- **⚠ Отношение ПОДТИПА — единственный владелец `types/type_subtype.hpp` (`isSubtypeOf`):** его
  делегируют проверка наборов типов и граница типового параметра; вторая реализация подтипа запрещена (R1).
- **⚠ Capability политик доступа принадлежит `types`:** `types/access_policy.hpp` — единственный путь
  чтения (`isThreadSafeAccessPolicy`/`isSingleThreadAccessPolicy`); `semantic` имена политик не хардкодит.
- **⚠ Три уровня видимости — ЕДИНЫЙ источник `types/visibility.hpp`** (`TRUST_VISIBILITY_LEVELS`):
  enum, C++-ключевое слово и имя области; тот же тип — вариант наследования базы и доступ члена класса.
- **⚠ Встроенный тип — предобъявление + отдельная реализация:** предрегистрация в реестре (`registry`),
  реализация — ОПРЕДЕЛЕНИЕ `=` (`::=` для встроенного имени запрещён), одна реализация на `TypeId`
  (`stdlib/core/builtin`). Provider-gate — в `pipeline` до HIR.
- **⚠ Встроенные рефлекторы (`name`/`__name__`) — реестр `types/reflect/reflect_builtin_x.hpp`:**
  единственный источник имён/вида аргументов/описаний (enum, LSP-каталог, `-Whelp-reflect`); рефлектор
  фактов не хранит — это проекция владельцев. Публичный umbrella — `types/reflect.hpp`.
- **⚠ Три константности не смешивать:** type-level `kConstFlag`, declaration `attr::ReadOnly` (→ `const`
  + запрет записи), became-const (flow-факт DA).
- **`RuntimeSymbol`** — только не-типовые функции (X-macro); два имени — trust-код и C++-символ
  (`runtime_symbols.hpp`).
- **⚠ Таксономия `Group` — ОДИН перечень в `runtime/trust/type_state.hpp`:** из него генерируется `enum`
  (X-macro локален для заголовка); категория значения и трейты (`categoryMaskOf`/`traitsOf`,
  `isAbstractGroup`/`isMarkerGroup`/`isClassLikeGroup`/`isRuntimePolymorphicGroup`) — исчерпывающие
  `switch` без `default` в `types/group.hpp`. Локальные перечни групп запрещены (новый `Group` обязан
  ломать сборку, а не молча получать «нет категории»). Трейты — независимые оси, не сливаются в один предикат.
- **⚠ `TypeReadModel::groupOf` — единственный путь «каноническая группа типа»:** снимает алиасы;
  потребители не собирают `typeGroupOf(store().desugaredTypeId(...))` вручную (R2).
- **⚠ Целевые C++-факты (C++-имя/include/libs/шаблон, делегаты методов) — в компоненте `target`:**
  `types` их не хранит; адресация — `TypeStore::cppFactsKeyOf` (см. `target/MEMORY.md`).

## Decisions

- **Алиас — привязка ИМЕНИ, не свойство типа:** alias-метаданные живут в объявлении/analysis-таблицах;
  в рантайме алиасов нет. Пользовательский `::=` — новый номинальный `TypeId`, `::-` — второе имя.
- **Единая точка C++-идентичности сигнатур — `FunctionIdentity`** (AST-независима, `types/func`).
- **Native-контракт:** C++-делегация — только native free C-linkage single-signature; имена не манглируются.

## Relations

- `semantic` (писатель зон), `transpiler` (C++-рендеринг и порт целевых фактов), `runtime`
  (`type_state.hpp` — единственное определение `TypeId`/`QualType`), `symbols` (binder-контекст),
  `target` (C++-факты), `analysis` (режимы/классификация проверок).
