// test/unit/stdlib/async_protocol_test.cpp
// Протокол frame-типов async-слоя совпадает с объявлением возможностей в `async.src`
// (`@[coroutine(awaitable)@]` у AsyncTask, `@[coroutine(yieldable)@]` у генераторов).
// Объявление в `.src` — декларация API нативного типа, а не второй источник истины: соответствие
// реальным C++-заголовкам фиксируется здесь (архитектурные проверки — тестами, AGENTS §16).
#include "stdlib/core/async/generator.hpp"
#include "stdlib/core/async/task.hpp"

#include <type_traits>
#include <utility>

#include <gtest/gtest.h>

namespace trust {
namespace {

/// Тип ожидаем: у него есть `operator co_await` (frame-тип сам по себе не обязан быть awaitable).
template <typename T>
concept AwaitableValue = requires(T&& value) { std::move(value).operator co_await(); };

// Детекторы членов promise: `requires { p.member(...) }` на КОНКРЕТНОМ типе — жёсткая ошибка
// (CWG 2542), поэтому отрицательные проверки идут через SFINAE-детекторы.
template <typename P, typename = void>
struct HasReturnVoid : std::false_type {};
template <typename P>
struct HasReturnVoid<P, std::void_t<decltype(std::declval<P&>().return_void())>> : std::true_type {};

template <typename P, typename V, typename = void>
struct HasReturnValue : std::false_type {};
template <typename P, typename V>
struct HasReturnValue<P, V, std::void_t<decltype(std::declval<P&>().return_value(std::declval<V>()))>> : std::true_type {};

template <typename P, typename V, typename = void>
struct HasYieldValue : std::false_type {};
template <typename P, typename V>
struct HasYieldValue<P, V, std::void_t<decltype(std::declval<P&>().yield_value(std::declval<V&>()))>> : std::true_type {};

using TaskValuePromise = Task<int>::promise_type;
using TaskVoidPromise = Task<void>::promise_type;
using SyncPromise = SyncGenerator<int>::promise_type;
using AsyncPromise = AsyncGenerator<int>::promise_type;

// AsyncTask: один результат (`return_value`), awaitable, БЕЗ yield_value.
static_assert(HasReturnValue<TaskValuePromise, int>::value);
static_assert(!HasReturnVoid<TaskValuePromise>::value);
static_assert(!HasYieldValue<TaskValuePromise, int>::value);
static_assert(AwaitableValue<Task<int>>);

// AsyncTask<Void>: пустая форма возврата (`return_void`), значения нет.
static_assert(HasReturnVoid<TaskVoidPromise>::value);
static_assert(!HasReturnValue<TaskVoidPromise, int>::value);
static_assert(AwaitableValue<Task<void>>);

// Генераторы: поток (`yield_value` + `return_void`), значения-результата НЕТ, awaitable НЕТ.
static_assert(HasYieldValue<SyncPromise, int>::value);
static_assert(HasReturnVoid<SyncPromise>::value);
static_assert(!HasReturnValue<SyncPromise, int>::value);
static_assert(!AwaitableValue<SyncGenerator<int>>);

static_assert(HasYieldValue<AsyncPromise, int>::value);
static_assert(HasReturnVoid<AsyncPromise>::value);
static_assert(!HasReturnValue<AsyncPromise, int>::value);
static_assert(!AwaitableValue<AsyncGenerator<int>>);

// D3: протоколы потребления разные типы (синхронный итератор vs `Task<optional<T>> next()`).
static_assert(!std::is_same_v<SyncGenerator<int>, AsyncGenerator<int>>);

} // namespace
} // namespace trust