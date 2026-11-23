// stdlib/async/thread_pool.hpp - fixed-size thread pool for the Trust standard library.
// The execution engine is the C++26 `std::execution` (P2300) model: `AsyncPool` is backed by an
// `exec::static_thread_pool` (vendored NVIDIA/stdexec reference implementation). This unifies the
// coroutine executor with the senders/receivers model while the pthread primitives
// (`@stdlib/thread.hpp`) remain the low-level thread foundation.
// Implementation split (the public header stays free of stdexec):
//   - this header declares `AsyncPool` with an opaque engine (`AsyncPoolEngine`); it does NOT
//     pull stdexec, so generated programs compile fast and their emitted build dirs stay small;
//   - the stdexec-based engine (ctor/dtor/`launch`) is COMPILED into the `trust-runtime` library,
//     which generated programs link by default (`[[link.headers]]` -> trust-runtime, pthread).
// `co_await pool.schedule()` suspends the coroutine and resumes it on a pool worker: the engine
// submits `stdexec::schedule(pool_scheduler) | stdexec::then(resume)` as a fire-and-forget
// operation (the scheduler is the single execution path). `AsyncPool::current()` is the pool of
// the worker currently running a task (nullptr outside). Destruction sets the shutdown flag, then
// the engine requests stop, drains the queued work and joins its workers; scheduling after
// shutdown is an explicit error at the `co_await` point (never a silent drop).
// Precondition: the pool must outlive every coroutine scheduled on it.

#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "cancellation.hpp"
#include "task.hpp"

namespace trust {

/// Opaque executor engine (holds the stdexec static_thread_pool); defined in the trust-runtime
/// library (`src/runtime/thread_pool_engine.cpp`), so this header stays stdexec-free.
struct AsyncPoolEngine;

namespace detail {

/// Fire-and-forget driver: runs ONE task to completion on a pool worker and records its outcome
/// into the shared `JoinState`; self-destroys at completion (`final_suspend` = `suspend_never`).
/// `initial_suspend` = `suspend_always`: the frame is created inert and started by `launch`.
struct JoinDriver {
    std::coroutine_handle<> handle{};

    struct promise_type {
        JoinDriver get_return_object() noexcept { return JoinDriver{std::coroutine_handle<promise_type>::from_promise(*this)}; }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_never final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { std::terminate(); }
    };
};

/// Shared completion state of a when_all/when_any join. All fields are guarded by `m`. The
/// consumer is resumed by the driver observing the LAST completion, but only when `active` is set
/// (the awaiter has really suspended) - never before suspension, which would resume a live coroutine.
struct JoinState {
    std::mutex m;
    std::coroutine_handle<> consumer{};
    std::size_t remaining = 0;
    bool active = false;
    bool anyWinner = false;
    std::exception_ptr firstError;
    std::vector<std::shared_ptr<CancelState>> cancels;
};

/// Run one task on a pool worker; record success/error, pick the when_any winner (cancelling the
/// losers), and resume the consumer once the last task has completed.
template <typename T>
JoinDriver joinOne(Task<T> task, JoinState* state, bool firstOnly, std::size_t index) {
    bool ok = false;
    std::exception_ptr error;
    try {
        if constexpr (std::is_void_v<T>) {
            co_await std::move(task);
        } else {
            (void)co_await std::move(task);
        }
        ok = true;
    } catch (const OperationCancelled&) {
        // Отмена «проигравшей» задачи в when_any ожидаема; в when_all отмена — ошибка ожидания.
        if (!firstOnly) {
            error = std::current_exception();
        }
    } catch (...) {
        error = std::current_exception();
    }
    std::coroutine_handle<> resume{};
    {
        std::lock_guard<std::mutex> lock(state->m);
        if (ok && firstOnly && !state->anyWinner) {
            state->anyWinner = true;
            for (std::size_t j = 0; j < state->cancels.size(); ++j) {
                if (j != index && state->cancels[j] != nullptr) {
                    state->cancels[j]->requestStop();
                }
            }
        }
        if (error && state->firstError == nullptr) {
            state->firstError = error;
        }
        if (--state->remaining == 0 && state->active) {
            resume = state->consumer;
        }
    }
    if (resume) {
        resume.resume();
    }
}

} // namespace detail

class AsyncPool {
  public:
    explicit AsyncPool(std::size_t thread_count = defaultThreadCount());

    ~AsyncPool();

    AsyncPool(const AsyncPool&) = delete;
    AsyncPool& operator=(const AsyncPool&) = delete;
    AsyncPool(AsyncPool&&) = delete;
    AsyncPool& operator=(AsyncPool&&) = delete;

    [[nodiscard]] std::size_t threadCount() const noexcept { return m_thread_count; }

    class ScheduleAwaiter {
      public:
        explicit ScheduleAwaiter(AsyncPool* pool) noexcept
        : m_pool(pool) {}

        bool await_ready() const noexcept { return false; }

        /// Состояние отмены берётся у ожидающей корутины; при уже запрошенной отмене работа не
        /// ставится в очередь (корутина возобновляется сразу и ожидание завершается OperationCancelled).
        template <typename Promise>
        void await_suspend(std::coroutine_handle<Promise> handle) {
            if constexpr (requires(Promise& p) { p.cancelState(); }) {
                m_state = handle.promise().cancelState();
            }
            if (cancellationRequested(m_state)) {
                handle.resume();
                return;
            }
            m_pool->launch(handle);
        }

        void await_resume() const { throwIfCancelled(m_state); }

      private:
        AsyncPool* m_pool;
        CancelStatePtr m_state;
    };

    /// Awaiter of a structured-concurrency join: starts every task on this pool and resumes the
    /// awaiting coroutine only after ALL of them complete (losers of when_any are cancelled and
    /// also awaited - a running frame is never destroyed).
    template <typename... Ts>
    class JoinAwaiter {
      public:
        JoinAwaiter(AsyncPool* pool, bool firstOnly, Task<Ts>... tasks)
        : m_pool(pool)
        , m_firstOnly(firstOnly)
        , m_tasks(std::move(tasks)...) {
            m_state.cancels.reserve(sizeof...(Ts));
            for (std::size_t i = 0; i < sizeof...(Ts); ++i) {
                m_state.cancels.push_back(std::make_shared<CancelState>());
            }
        }

        JoinAwaiter(const JoinAwaiter&) = delete;
        JoinAwaiter& operator=(const JoinAwaiter&) = delete;

        bool await_ready() const noexcept { return sizeof...(Ts) == 0; }

        bool await_suspend(std::coroutine_handle<> consumer) {
            {
                std::lock_guard<std::mutex> lock(m_state.m);
                m_state.consumer = consumer;
                m_state.remaining = sizeof...(Ts);
                m_state.active = false;
            }
            startAll(std::index_sequence_for<Ts...>{});
            std::lock_guard<std::mutex> lock(m_state.m);
            // Все драйверы успели завершиться (или не стартовали) до приостановки: не подвешиваемся.
            if (m_state.remaining == 0) {
                return false;
            }
            m_state.active = true;
            return true;
        }

        void await_resume() {
            if constexpr (sizeof...(Ts) == 0) {
                return;
            }
            if (m_firstOnly) {
                // when_any: при наличии победителя исход проигравших игнорируется, но без
                // победителя ошибка НЕ глотается (иначе провал стал бы «тихим успехом»).
                if (m_state.anyWinner) {
                    return;
                }
                if (m_state.firstError != nullptr) {
                    std::rethrow_exception(m_state.firstError);
                }
                throw OperationCancelled();
            }
            if (m_state.firstError != nullptr) {
                std::rethrow_exception(m_state.firstError);
            }
        }

      private:
        template <std::size_t... I>
        void startAll(std::index_sequence<I...>) {
            (startOne<I>(), ...);
        }

        template <std::size_t I>
        void startOne() {
            auto& task = std::get<I>(m_tasks);
            task.setCancelState(m_state.cancels[I]);
            auto driver = detail::joinOne(std::move(task), &m_state, m_firstOnly, I);
            try {
                m_pool->launch(driver.handle);
            } catch (...) {
                driver.handle.destroy(); // the frame was never started: reclaim it explicitly
                std::lock_guard<std::mutex> lock(m_state.m);
                if (m_state.firstError == nullptr) {
                    m_state.firstError = std::current_exception();
                }
                --m_state.remaining;
            }
        }

        AsyncPool* m_pool;
        bool m_firstOnly;
        std::tuple<Task<Ts>...> m_tasks;
        detail::JoinState m_state;
    };

    [[nodiscard]] ScheduleAwaiter schedule() noexcept { return ScheduleAwaiter(this); }

    /// Pool of the currently executing worker thread (nullptr outside the pool).
    [[nodiscard]] static AsyncPool* current() noexcept;

    /// Start every task on this pool concurrently; resume after ALL complete. The first error is
    /// rethrown at the await point (structured join).
    template <typename... Ts>
    [[nodiscard]] JoinAwaiter<Ts...> when_all(Task<Ts>... tasks) {
        return JoinAwaiter<Ts...>(this, false, std::move(tasks)...);
    }

    /// Start every task on this pool concurrently; the first SUCCESS wins and the remaining tasks
    /// are cancelled (cooperative) but still awaited before resumption.
    template <typename... Ts>
    [[nodiscard]] JoinAwaiter<Ts...> when_any(Task<Ts>... tasks) {
        return JoinAwaiter<Ts...>(this, true, std::move(tasks)...);
    }

  private:
    static std::size_t defaultThreadCount() noexcept;

    /// Проверяется ДО конструирования движка: 0 воркеров — явная ошибка.
    static std::uint32_t checkedThreadCount(std::size_t thread_count);

    /// Подставить возобновление корутины в очередь планировщика stdexec (fire-and-forget).
    void launch(std::coroutine_handle<> handle);

    std::unique_ptr<AsyncPoolEngine> m_engine;
    std::size_t m_thread_count = 0;
};

} // namespace trust