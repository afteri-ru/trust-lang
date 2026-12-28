---
title: Опциональные значения (`std::optional<T>`)
weight: 12
tags: [types, optional]
---

`std::optional<T>` — значение, которое может отсутствовать. В C++ оно отображается на
`std::optional<T>` (заголовок `<optional>`). Каноническое имя типа — `std::optional<T>` (доступно после
явного импорта `\\stdcpp\optional();`); `Optional`/`TOptional`/`optional` — вторые имена того же `TypeId`. Под C++17+ тип — канонический
`std::optional<T>` (полный C++ ABI). Под C++11/14 `std::optional` в C++ отсутствует: тот же `TypeId`
связывается с trust-реализацией `trust::Optional<T>` (companion `@stdlib/builtin/optional.hpp`), пустое
значение — `trust::nullopt`, ошибка пустого `value()` — `trust::BadOptionalAccess` (наследник `std::exception`).

## Синтаксис объявления {#declaration}

Маркер `?` ставится **после имени**, до `:`/`:=`:

```trust
x? : Int32 := 5;          # std::optional<int32_t> x = 5;
x? : Int32 := _;          # пустой optional
x? := 5;                  # тип выводится из инициализатора, затем оборачивается
field? : Int32 := _;      # optional-поле
f(a? : Int32): Int32;     # параметр типа std::optional<int32_t>
```

Эквивалентная явная запись — публичный атрибут `@[optional@]` (как `@[const@]` для `^`):

```trust
@[optional@] x : Int32 := 5;      # то же, что `x? : Int32 := 5`
f(@[optional@] a : Int32): Int32; # параметр `a? : Int32`
```

Атрибут `optional` (и маркер `?`) допустим только на объявлении переменной/поля или параметра
функции. В остальных позициях (аргумент вызова, элемент словаря/enum/variant, цель деструктуризации,
тип, функция/класс) — явная ошибка.

### Отложенный вывод {#deferred-inference}

`x? := _;` — локальная optional-переменная с отложенным выводом внутреннего типа:

```trust
x? := _;
x = 5;                    # внутренний тип выведен как тип 5; итог std::optional<T>
```

Если тип так и не выведен — ошибка «cannot infer type» при выходе из скоупа. На уровне
модуля `x? := _;` требует явного типа, как и `x := _;`.

`x? := someOptional;` — ошибка: нельзя однозначно понять, нужен `std::optional<U>` или
`std::optional<std::optional<U>>`. Используйте явный тип или `x := someOptional;`.

## Явный тип `std::optional<T>` {#explicit-type}

В type-позициях (возврат, alias, cast, вложенность) используется явный конструктор:

```trust
g : std::optional<Int32> := 5;
n : std::optional<std::optional<Int32>> := _;   # вложенность только явно
```

Никаких `??`/`???`: сахар `?` — ровно один уровень.

## Арность и совместимость {#arity}

- `std::optional<T>` имеет ровно один типовой аргумент; `std::optional<T, U>` — ошибка.
- `std::optional<T> ← value` разрешено, если `value` совместим с `T`.
- `T ← std::optional<T>` запрещено: нужен явный доступ к значению.
- `std::optional<T> ← std::optional<U>` разрешено только при `T == U`.

## Доступ к значению {#access}

Значение извлекается **явно**; неявного (flow) сужения и неявного логического использования нет:

- `*opt` — проверенное снятие значения: пусто (`_`) → исключение (fail-closed, не UB); эквивалент
  `opt.value()`. Для чтения из константного `std::optional<T>` результат — `const T&`.
- `opt.has_value()` — проверка наличия (Bool); `opt.value()` — снятие (пусто → исключение);
  `opt.value_or(def)` — значение либо замена `def`; `opt.reset()` — сброс в пустое; `opt.swap(other)` — обмен.
  Вариадный `emplace(Args...)` не выражается одним типовым параметром и не объявляется.
- `if (opt)` (голый `std::optional<T>` как условие) — **ошибка**: наличие проверяется явно — `if (!!opt)`,
  `if (opt.has_value())` или `if (:Bool(opt))` (см. [Условия и циклы](../operators/flow/)).

```trust
o : std::optional<Int32> := 5;
if (o.has_value()) {      # или if (!!o)
    v := *o;              # проверенное снятие (пусто было бы исключением)
    @print("{}\n", v);    # 5
};
```

## Ссылки и `_` {#references}

Ссылочный вид применяется **до** optional-обёртки:

```trust
&* x? := 5;              # std::optional<shared<T>>
x? : &*Int32 := 5;       # то же явно
std::optional<&*Int32>        # короткая форма ссылки в типовом аргументе (без атрибута)
```

`x = _;` для optional-цели означает сброс в пустое значение (`std::nullopt`).

```trust
x? : Int32 := 5;
x = _;                   # x = std::nullopt
```

`_` — полноценный none-литерал в контекстных позициях: его допустимость определяется целевым
типом (инициализация/присваивание/`return`/аргумент вызова/элемент литерала):

```trust
g : std::optional<Int32> := 5;
x : std::optional<Int32> := _;        # std::nullopt
f(a : std::optional<Int32>): Void;
f(_);                            # пустой optional аргументом
h(): std::optional<Int32> := { return _; };
xs : std::vector<std::optional<Int32>> := [1, _ ,];   # контекстная обёртка элементов литерала
```

Для не-обёрточных целей (например `Int32`) `_` — ошибка компиляции с диагностикой о целевом типе.
То же правило действует для `shared`/`weak`/`unique` (`return _;` и аргумент `_` дают пустую
обёртку, а не `return;`/невалидный C++).

## Ожидаемый результат: `std::expected<T, E>` {#expected}

`std::expected<T, E>` — значение-или-ошибка (модуль `\\stdcpp\expected();`). Канонический тип —
C++23 `std::expected<T, E>` (полный ABI); под C++11..20 — trust-реализация `trust::Expected<T, E>`
(companion `@stdlib/builtin/expected.hpp`, тот же список методов). Ошибочное состояние создаётся
через `std::unexpected<E>` (ошибка доступа — `std::bad_expected_access<E>`). Методы: `has_value()`,
`value()`, `error()`, `value_or(def)`, `swap(other)`, разыменование `*e`. Ограничение:
специализация `std::expected<void, E>` не моделируется.

## Отличие от TypeScript {#typescript}

В TypeScript `x?: T` — это `T | undefined`, а union-типы уплощаются: отдельного
`Option<Option<T>>` нет. В TrustLang целевой тип — `std::optional<T>`, который **не
уплощается**. Поэтому вложенность выражается только явным `std::optional<std::optional<T>>`, и
арность `std::optional<T>` всегда равна 1.
