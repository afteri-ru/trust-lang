// src/runtime/thread_pool_engine.cpp
// stdexec-backed implementation of `trust::AsyncPool` (stdlib/async/thread_pool.hpp).
//
// The public header stays stdexec-free: this TU is compiled into the `trust-runtime` library that
// generated programs link, so the vendored std::execution headers never enter generated build
// directories (they stay a compiler-side implementation detail). The coroutine executor and the
// senders/receivers model therefore share ONE execution path (an `exec::static_thread_pool`),
// while the pthread primitives (`@stdlib/thread.hpp`) remain the low-level foundation.

#include "stdlib/core/async/thread_pool.hpp"

#include "stdlib/core/outcomes.hpp"

#include <exec/start_detached.hpp>
#include <exec/static_thread_pool.hpp>
#include <stdexec/execution.hpp>

#include <atomic>
#include <coroutine>
#include <cstdint>
#include <memory>
#include <thread>
#include <utility>

namespace trust {

namespace {

/// Пул, на воркере которого сейчас исполняется задача (для `AsyncPool::current()`).
thread_local AsyncPool* g_current_pool = nullptr;

} // namespace

struct AsyncPoolEngine {
    AsyncPoolEngine(AsyncPool* owner, std::uint32_t thread_count)
    : m_owner(owner)
    , m_pool(thread_count) {}

    /// Подставить возобновление корутины в очередь планировщика stdexec (fire-and-forget).
    void launch(std::coroutine_handle<> handle) {
        if (m_stopping.load(std::memory_order_acquire)) {
            throw trust::OutcomeMinus("trust::AsyncPool: cannot schedule work after shutdown");
        }
        // resume-функтор НЕ бросает: исключение из await_suspend уходит внутрь корутины (его
        // перехватывает promise), а fire-and-forget-операция нарушать контракт start_detached
        // (без set_error) не должна.
        auto resume = stdexec::schedule(m_pool.get_scheduler()) | stdexec::then([this, handle]() noexcept {
                          g_current_pool = m_owner;
                          handle.resume();
                      });
        exec::start_detached(std::move(resume));
    }

    AsyncPool* m_owner;
    exec::static_thread_pool m_pool;
    /// Взведён в деструкторе AsyncPool до остановки движка: планирование после shutdown — ошибка.
    std::atomic<bool> m_stopping{false};
};

std::size_t AsyncPool::defaultThreadCount() noexcept {
    const unsigned int kCount = std::thread::hardware_concurrency();
    return kCount == 0 ? 1 : static_cast<std::size_t>(kCount);
}

std::uint32_t AsyncPool::checkedThreadCount(std::size_t thread_count) {
    if (thread_count == 0) {
        throw trust::OutcomeMinus("trust::AsyncPool: thread count must be greater than zero");
    }
    return static_cast<std::uint32_t>(thread_count);
}

AsyncPool::AsyncPool(std::size_t thread_count)
: m_engine(std::make_unique<AsyncPoolEngine>(this, checkedThreadCount(thread_count)))
, m_thread_count(thread_count) {
}

AsyncPool::~AsyncPool() {
    if (m_engine) {
        m_engine->m_stopping.store(true, std::memory_order_release);
    }
    // Движок просит останов, дренирует очередь (возобновляет ожидающих) и соединяет воркеров.
}

void AsyncPool::launch(std::coroutine_handle<> handle) {
    m_engine->launch(handle);
}

AsyncPool* AsyncPool::current() noexcept {
    return g_current_pool;
}

} // namespace trust