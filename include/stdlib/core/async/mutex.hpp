// stdlib/async/mutex.hpp - async mutual exclusion for the Trust standard library.
// `co_await mutex.lock()` suspends until the FIFO turn; `unlock()` transfers ownership to the next
// waiter. A cancelled waiter never receives ownership (unlock skips it and it resumes with
// OperationCancelled); cancellation after the transfer releases the mutex before throwing.
// `try_lock()` never steals ownership from a queued waiter; destroying a locked or queued mutex
// terminates (programming error).

#pragma once

#include "../outcomes.hpp"

#include <coroutine>
#include <cstdio>
#include <deque>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <vector>

#include "cancellation.hpp"

namespace trust {

class AsyncMutex {
  public:
    AsyncMutex() noexcept = default;

    ~AsyncMutex();

    AsyncMutex(const AsyncMutex&) = delete;
    AsyncMutex& operator=(const AsyncMutex&) = delete;
    AsyncMutex(AsyncMutex&&) = delete;
    AsyncMutex& operator=(AsyncMutex&&) = delete;

    /// Ожидающий в FIFO: владелец очереди передаёт `granted` при передаче владения.
    struct Waiter {
        std::coroutine_handle<> handle{};
        CancelStatePtr cancel;
        bool granted = false;
    };

    class LockAwaiter {
      public:
        explicit LockAwaiter(AsyncMutex* mutex) noexcept
        : m_mutex(mutex) {}

        bool await_ready() {
            if (m_mutex->tryAcquire()) {
                m_owns = true;
                return true;
            }
            return false;
        }

        template <typename Promise>
        bool await_suspend(std::coroutine_handle<Promise> handle) {
            CancelStatePtr state;
            if constexpr (requires(Promise& p) { p.cancelState(); }) {
                state = handle.promise().cancelState();
            }
            if (cancellationRequested(state)) {
                // Отмена до ожидания: в очередь не встаём и владение не берём.
                m_state = state;
                return false;
            }
            auto waiter = std::make_shared<Waiter>(Waiter{handle, state, false});
            m_waiter = waiter;
            if (!m_mutex->suspend(waiter)) {
                m_owns = true;
                return false;
            }
            return true;
        }

        void await_resume() {
            const bool granted = m_waiter != nullptr && m_waiter->granted;
            if (!m_owns && !granted) {
                throw OperationCancelled(); // ожидание отменено: владение не передавалось
            }
            if (cancellationRequested(m_waiter != nullptr ? m_waiter->cancel : m_state)) {
                // Отмена пришла уже после передачи владения: вернуть блокировку, не теряя её.
                m_owns = true;
                m_mutex->unlock();
                m_owns = false;
                throw OperationCancelled();
            }
        }

      private:
        AsyncMutex* m_mutex;
        std::shared_ptr<Waiter> m_waiter;
        CancelStatePtr m_state;
        bool m_owns = false;
    };

    [[nodiscard]] LockAwaiter lock() noexcept { return LockAwaiter(this); }

    [[nodiscard]] bool try_lock() noexcept { return tryAcquire(); }

    void unlock();

  private:
    bool tryAcquire();
    /// Поставить ожидающего в FIFO; false — владение передано немедленно (приостановка не нужна).
    bool suspend(const std::shared_ptr<Waiter>& waiter);

    std::mutex m_mutex;
    bool m_locked = false;
    std::deque<std::shared_ptr<Waiter>> m_waiters;
};

inline AsyncMutex::~AsyncMutex() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_locked || !m_waiters.empty()) {
        std::fputs("trust::AsyncMutex: destroyed while locked or with queued waiters\n", stderr);
        std::terminate();
    }
}

inline bool AsyncMutex::tryAcquire() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_locked && m_waiters.empty()) {
        m_locked = true;
        return true;
    }
    return false;
}

inline bool AsyncMutex::suspend(const std::shared_ptr<Waiter>& waiter) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_locked && m_waiters.empty()) {
        m_locked = true;
        return false;
    }
    m_waiters.push_back(waiter);
    return true;
}

inline void AsyncMutex::unlock() {
    std::vector<std::coroutine_handle<>> to_resume;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_locked) {
            throw trust::OutcomeMinus("trust::AsyncMutex: unlock of an unlocked mutex");
        }
        bool transferred = false;
        while (!m_waiters.empty()) {
            std::shared_ptr<Waiter> waiter = m_waiters.front();
            m_waiters.pop_front();
            if (cancellationRequested(waiter->cancel)) {
                // Владение отменённому НЕ передаётся: он просыпается с отменой.
                to_resume.push_back(waiter->handle);
                continue;
            }
            waiter->granted = true;
            to_resume.push_back(waiter->handle);
            transferred = true;
            break;
        }
        if (!transferred) {
            m_locked = false;
        }
    }
    // Ownership is transferred to the next waiter; it must not re-acquire the lock.
    for (std::coroutine_handle<> handle : to_resume) {
        handle.resume();
    }
}

} // namespace trust
