// stdlib/thread.hpp - POSIX threads (pthread) of the Trust standard library.
//
// The pthread C-API boundary (`void*(*)(void*)` + `void*`) is hidden: a THREAD JOB is assembled by
// the static member templates `trust::ThreadJob::create` / `createGuarded` (trust: `ThreadJob::create`)
// and started by `trust::PThread::spawn(job[, attrs])`. The job body is a callable whose statically
// typed arguments are captured at factory time; nothing but the internal launch state travels
// through `void*`.
//
// Error delivery (orthogonal to the access-synchronization contract `@[thread_safe]`/access policy):
//   * a body exception is CAUGHT in the thread and stored (`std::exception_ptr`) - never terminate;
//   * `PThread::join()` rethrows the stored exception at the join point;
//   * a GUARDED job (`ThreadJob::createGuarded`) calls `on_error()` inside the thread instead; an
//     exception from the handler itself is stored and rethrown at join (still no silent loss).
// `PThread` is RAII: a joinable thread destroyed without join()/detach() terminates the process.
// `detach()` is allowed only for a guarded job (otherwise the body error would be lost) and
// `ThreadAttributes::detached()` follows the same rule. Body parameters of reference kinds are
// restricted by the analyzer to owning/shared views; raw/native references are rejected.

#pragma once

#include "outcomes.hpp"

#include <pthread.h>

#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

namespace trust {

namespace thread_detail {

/// Launch configuration produced by `ThreadAttributes` (pthread_attr_t + task name/detach state).
struct AttributesImpl {
    AttributesImpl() {
        const int rc = ::pthread_attr_init(&attr);
        if (rc != 0) {
            throw trust::OutcomeMinus("trust::ThreadAttributes: pthread_attr_init failed");
        }
    }
    ~AttributesImpl() { ::pthread_attr_destroy(&attr); }

    AttributesImpl(const AttributesImpl&) = delete;
    AttributesImpl& operator=(const AttributesImpl&) = delete;

    pthread_attr_t attr{};
    std::string name;
    bool detached = false;
};

/// Per-launch state shared by the starting thread and the `PThread` handle. The body exception is
/// written by the started thread; `join()` reads it after `pthread_join` (happens-before), but
/// `detach()` may read it WITHOUT a join — so `error` is guarded by a mutex (otherwise a data race).
/// For a detached guarded launch the handler is the only delivery path.
struct LaunchState {
    std::function<void()> body;
    std::function<void()> handler; // пусто = guarded-режим не выбран
    std::string name;
    /// Тело/ошибка обработчика. Пишется потоком, читается из join() и detach() -> под замком.
    std::exception_ptr error;
    mutable std::mutex mutex;
    /// Поток отсоединён: у ошибки нет точки join() — она обязана быть явной (terminate), не тихой.
    std::atomic<bool> detached{false};

    void setError(std::exception_ptr value) {
        std::lock_guard<std::mutex> lock(mutex);
        error = std::move(value);
    }

    /// Выполнить запуск: имя потока, затем тело. Исключения тела не покидают поток.
    void run() noexcept {
        if (!name.empty()) {
            const int rc = ::pthread_setname_np(::pthread_self(), name.c_str());
            if (rc != 0) {
                // Ошибка конфигурации запуска: доставляется в join(); у detached-потока join() нет.
                if (detached.load()) {
                    std::fputs("trust::PThread: pthread_setname_np failed in a detached thread\n", stderr);
                    std::terminate();
                }
                setError(std::make_exception_ptr(trust::OutcomeMinus("trust::PThread: pthread_setname_np failed")));
                return;
            }
        }
        try {
            body();
        } catch (...) {
            if (handler) {
                try {
                    handler();
                } catch (...) {
                    setError(std::current_exception());
                    // Поток отсоединён до/во время сохранения ошибки — join() недоступен: явный terminate.
                    if (detached.load()) {
                        std::fputs("trust::PThread: error handler failed in a detached thread (no join() to deliver it)\n", stderr);
                        std::terminate();
                    }
                }
            } else {
                setError(std::current_exception());
            }
        }
    }

    /// Доставить сохранённую ошибку вызывающему (вызывается из join()).
    void deliver() {
        std::exception_ptr captured;
        {
            std::lock_guard<std::mutex> lock(mutex);
            captured = error;
        }
        if (captured) {
            std::rethrow_exception(captured);
        }
    }

    [[nodiscard]] bool allowsDetach() const noexcept { return static_cast<bool>(handler); }

    /// Ошибка тела/обработчика уже сохранена (готова к доставке в `join()`).
    [[nodiscard]] bool hasError() const {
        std::lock_guard<std::mutex> lock(mutex);
        return static_cast<bool>(error);
    }
};

inline void* threadEntry(void* raw) {
    std::unique_ptr<std::shared_ptr<LaunchState>> holder(static_cast<std::shared_ptr<LaunchState>*>(raw));
    (*holder)->run();
    return nullptr;
}

} // namespace thread_detail

/// Параметры создания потока (pthread_attr_t). Копируемый handle; методы настраивают состояние.
class ThreadAttributes {
  public:
    ThreadAttributes()
    : m_impl(std::make_shared<thread_detail::AttributesImpl>()) {}

    /// Размер стека в байтах (не меньше PTHREAD_STACK_MIN; меньше — явная ошибка).
    void stackSize(std::uint64_t bytes) {
        if (!m_impl) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::stackSize: attributes object is moved-from");
        }
        if (bytes < static_cast<std::uint64_t>(PTHREAD_STACK_MIN)) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::stackSize: stack size is below PTHREAD_STACK_MIN");
        }
        const int rc = ::pthread_attr_setstacksize(&m_impl->attr, static_cast<std::size_t>(bytes));
        if (rc != 0) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::stackSize: pthread_attr_setstacksize failed");
        }
    }

    /// Имя потока (Linux task name: непустое, не длиннее 15 символов).
    void name(std::string value) {
        if (!m_impl) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::name: attributes object is moved-from");
        }
        if (value.empty()) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::name: thread name must not be empty");
        }
        if (value.size() > 15) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::name: thread name is longer than 15 characters (Linux task name limit)");
        }
        m_impl->name = std::move(value);
    }

    /// Отсоединённый поток. Допустим только для guarded-задачи (иначе ошибка тела была бы потеряна).
    void detached() {
        if (!m_impl) {
            throw trust::OutcomeMinus("trust::ThreadAttributes::detached: attributes object is moved-from");
        }
        m_impl->detached = true;
    }

  private:
    friend class PThread;
    std::shared_ptr<thread_detail::AttributesImpl> m_impl;
};

/// Задача потока: тело + политика доставки ошибки (guarded-режим устанавливает обработчик).
/// Собирается статическими member-шаблонами `create`/`createGuarded` (generic-методы: вывод
/// `F`/`Args...` выполняется на вызове); запуск — `PThread::spawn(job[, attrs])`.
class ThreadJob {
  public:
    ThreadJob() = default;

    /// Задача с перебросом ошибки тела в `PThread::join()`.
    template <typename F, typename... Args>
    static ThreadJob create(F fn, Args... args) {
        static_assert(std::is_invocable_v<F&, Args&...>, "trust::ThreadJob::create: body is not callable with the given arguments");
        static_assert(std::is_void_v<std::invoke_result_t<F&, Args&...>>, "trust::ThreadJob::create: thread body must return Void");
        auto body = [fn = std::move(fn), args = std::tuple<Args...>(std::move(args)...)]() mutable { std::apply(fn, args); };
        return makeThreadJobRaw(std::move(body), {});
    }

    /// Задача с доставкой ошибки тела в `on_error()` внутри потока. Обработчик вызывается без
    /// аргументов («0 аргументов» обеспечивает `static_assert`); результат обработчика — `Void`.
    /// Исключение самого обработчика сохраняется и перебрасывается в `join()`.
    template <typename F, typename H, typename... Args>
    static ThreadJob createGuarded(F fn, H handler, Args... args) {
        static_assert(std::is_invocable_v<F&, Args&...>, "trust::ThreadJob::createGuarded: body is not callable with the given arguments");
        static_assert(std::is_void_v<std::invoke_result_t<F&, Args&...>>, "trust::ThreadJob::createGuarded: thread body must return Void");
        static_assert(std::is_invocable_v<H&>, "trust::ThreadJob::createGuarded: thread error handler must be callable with no arguments");
        static_assert(std::is_void_v<std::invoke_result_t<H&>>, "trust::ThreadJob::createGuarded: thread error handler must return Void");
        auto body = [fn = std::move(fn), args = std::tuple<Args...>(std::move(args)...)]() mutable { std::apply(fn, args); };
        auto on_error = [handler = std::move(handler)]() mutable { handler(); };
        return makeThreadJobRaw(std::move(body), std::move(on_error));
    }

  private:
    friend class PThread;
    friend ThreadJob makeThreadJobRaw(std::function<void()>, std::function<void()>);

    ThreadJob(std::function<void()> body, std::function<void()> handler)
    : m_body(std::move(body))
    , m_handler(std::move(handler)) {}

    std::function<void()> m_body;
    std::function<void()> m_handler;
};

inline ThreadJob makeThreadJobRaw(std::function<void()> body, std::function<void()> handler) {
    return ThreadJob(std::move(body), std::move(handler));
}

/// RAII handle over `pthread_t` (join/detach/joinable). Move-only, like `std::thread`.
class PThread {
  public:
    PThread() noexcept = default;

    ~PThread() {
        if (m_joinable) {
            std::fputs("trust::PThread: destroyed while joinable (call join() or detach())\n", stderr);
            std::terminate();
        }
    }

    PThread(const PThread&) = delete;
    PThread& operator=(const PThread&) = delete;

    PThread(PThread&& other) noexcept
    : m_handle(other.m_handle)
    , m_state(std::move(other.m_state))
    , m_joinable(other.m_joinable) {
        other.m_joinable = false;
    }

    PThread& operator=(PThread&& other) noexcept {
        if (this != &other) {
            if (m_joinable) {
                std::fputs("trust::PThread: move-assigned while joinable (call join() or detach())\n", stderr);
                std::terminate();
            }
            m_handle = other.m_handle;
            m_state = std::move(other.m_state);
            m_joinable = other.m_joinable;
            other.m_joinable = false;
        }
        return *this;
    }

    /// Запустить задачу (launcher — член класса: generic-вывод аргументов выполнен фабрикой).
    static PThread spawn(ThreadJob job) { return spawn(std::move(job), ThreadAttributes{}); }

    static PThread spawn(ThreadJob job, ThreadAttributes attrs);

    [[nodiscard]] bool joinable() const noexcept { return m_joinable; }

    /// Дождаться потока и доставить сохранённую ошибку тела (или ошибку обработчика).
    void join() {
        if (!m_joinable) {
            throw trust::OutcomeMinus("trust::PThread::join: thread is not joinable");
        }
        const int rc = ::pthread_join(m_handle, nullptr);
        if (rc != 0) {
            throw trust::OutcomeMinus("trust::PThread::join: pthread_join failed");
        }
        m_joinable = false;
        std::shared_ptr<thread_detail::LaunchState> state = std::move(m_state);
        if (state) {
            state->deliver();
        }
    }

    /// Отпустить поток без ожидания. Только для guarded-задачи: иначе ошибка тела была бы потеряна.
    void detach() {
        if (!m_joinable) {
            throw trust::OutcomeMinus("trust::PThread::detach: thread is not joinable");
        }
        if (!m_state || !m_state->allowsDetach()) {
            throw trust::OutcomeMinus("trust::PThread::detach: detaching an unguarded job would lose the body error; use a guarded job");
        }
        m_state->detached.store(true);
        const int rc = ::pthread_detach(m_handle);
        if (rc != 0) {
            throw trust::OutcomeMinus("trust::PThread::detach: pthread_detach failed");
        }
        m_joinable = false;
        // Поток мог завершиться и сохранить ошибку ДО установки флага `detached` (гонка с `run()`):
        // точки join() нет, доставить ошибку нельзя — явный terminate вместо тихой потери.
        if (m_state->hasError()) {
            std::fputs("trust::PThread: detach() after the body error was captured (no join() to deliver it)\n", stderr);
            std::terminate();
        }
        m_state.reset(); // состояние удерживает запущенный поток
    }

    [[nodiscard]] pthread_t native_handle() const noexcept { return m_handle; }

  private:
    PThread(pthread_t handle, std::shared_ptr<thread_detail::LaunchState> state, bool joinable) noexcept
    : m_handle(handle)
    , m_state(std::move(state))
    , m_joinable(joinable) {}

    pthread_t m_handle{};
    std::shared_ptr<thread_detail::LaunchState> m_state;
    bool m_joinable{false};
};

inline PThread PThread::spawn(ThreadJob job, ThreadAttributes attrs) {
    if (!job.m_body) {
        throw trust::OutcomeMinus("trust::PThread::spawn: thread job is empty");
    }
    if (!attrs.m_impl) {
        throw trust::OutcomeMinus("trust::PThread::spawn: attributes object is moved-from");
    }
    auto state = std::make_shared<thread_detail::LaunchState>();
    state->body = std::move(job.m_body);
    state->handler = std::move(job.m_handler);
    state->name = attrs.m_impl->name;
    state->detached.store(attrs.m_impl->detached);

    if (attrs.m_impl->detached) {
        if (!state->handler) {
            throw trust::OutcomeMinus("trust::PThread::spawn: a detached launch requires a guarded job (otherwise the body error would be lost)");
        }
        const int rc = ::pthread_attr_setdetachstate(&attrs.m_impl->attr, PTHREAD_CREATE_DETACHED);
        if (rc != 0) {
            throw trust::OutcomeMinus("trust::PThread::spawn: pthread_attr_setdetachstate failed");
        }
    }

    auto* holder = new std::shared_ptr<thread_detail::LaunchState>(state);
    pthread_t handle{};
    const int rc = ::pthread_create(&handle, &attrs.m_impl->attr, &thread_detail::threadEntry, holder);
    if (rc != 0) {
        delete holder;
        throw trust::OutcomeMinus("trust::PThread::spawn: pthread_create failed");
    }
    return PThread(handle, std::move(state), !attrs.m_impl->detached);
}

} // namespace trust
