// stdlib/async/when.hpp - combinators over several awaitable tasks for the Trust standard library.
// Реализация `|**|`/`|***|` — единственная точка замены на планировщик (P2300): язык эмитит
// `co_await trust::when_all/when_any(...)` и модель не меняется.
// Своего шедулера слой не имеет: задачи ожидаются последовательно (when_all — все, when_any —
// первый УСПЕШНО завершившийся по порядку ожидания, остальным requestStop()). Результаты в язык не выносятся.

#pragma once

#include <coroutine>
#include <tuple>
#include <utility>

#include "cancellation.hpp"
#include "task.hpp"

namespace trust {

template <typename... Ts>
Task<std::tuple<Ts...>> when_all(Task<Ts>... tasks) {
    co_return std::tuple<Ts...>{co_await std::move(tasks)...};
}

namespace detail {

template <std::size_t I, typename Tuple>
Task<void> whenAnyStep(Tuple& tasks, int& chosen) {
    if constexpr (I < std::tuple_size_v<Tuple>) {
        if (chosen >= 0) {
            std::get<I>(tasks).requestStop();
            co_return;
        }
        try {
            (void)co_await std::move(std::get<I>(tasks));
            chosen = static_cast<int>(I);
        } catch (const OperationCancelled&) {
            // Отменённая задача не считается «завершившейся».
        }
        co_await whenAnyStep<I + 1>(tasks, chosen);
    }
}

} // namespace detail

/// Индекс первого завершившегося узла; -1 — все отменены.
template <typename... Ts>
Task<int> when_any(Task<Ts>... tasks) {
    std::tuple<Task<Ts>...> bundle(std::move(tasks)...);
    int chosen = -1;
    co_await detail::whenAnyStep<0>(bundle, chosen);
    co_return chosen;
}

} // namespace trust