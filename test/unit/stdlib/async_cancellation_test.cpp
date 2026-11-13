// Test file: cooperative cancellation of the trust async layer (Task/ThreadPool/AsyncMutex).
// Инварианты: отмена видна ожидающему как OperationCancelled; отменённая задача НЕ стартует;
// отменённый ожидающий мьютекса не получает владение (блокировка не теряется).
#include "stdlib/core/async/cancellation.hpp"
#include "stdlib/core/async/mutex.hpp"
#include "stdlib/core/async/task.hpp"
#include "stdlib/core/async/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <type_traits>

#include <gtest/gtest.h>

using trust::AsyncMutex;
using trust::CancelState;
using trust::CancelStatePtr;
using trust::OperationCancelled;
using trust::sync_wait;
using trust::Task;
using trust::ThreadPool;

namespace {

Task<int> simpleAnswer(std::atomic<bool>& started) {
    started.store(true);
    co_return 42;
}

Task<int> nestedChild(std::atomic<bool>& childStarted) {
    childStarted.store(true);
    co_return 1;
}

Task<int> nestedParent(CancelStatePtr state, std::atomic<bool>& childStarted) {
    // Отмена запрашивается ИЗ тела родителя: дочерняя задача наследует то же состояние.
    state->requestStop();
    co_return co_await nestedChild(childStarted);
}

Task<int> poolBody(ThreadPool& pool, CancelStatePtr state, std::atomic<bool>& continued) {
    state->requestStop();
    co_await pool.schedule();
    continued.store(true); // отменённая работа не исполняется
    co_return 7;
}

Task<int> mutexWaiter(AsyncMutex& mutex, std::atomic<bool>& entered) {
    entered.store(true);
    co_await mutex.lock();
    co_return 1;
}

TEST(AsyncCancellationTest, ErrorTypeIsStdException) {
    static_assert(std::is_base_of_v<std::runtime_error, OperationCancelled>);
}

TEST(AsyncCancellationTest, StoppedRootDoesNotStartBody) {
    auto state = std::make_shared<CancelState>();
    state->requestStop();
    std::atomic<bool> started{false};

    EXPECT_THROW(sync_wait(simpleAnswer(started), state), OperationCancelled);
    EXPECT_FALSE(started.load()) << "cancelled task body must not start";
}

TEST(AsyncCancellationTest, NestedTaskSeesParentCancellation) {
    auto state = std::make_shared<CancelState>();
    std::atomic<bool> childStarted{false};

    EXPECT_THROW(sync_wait(nestedParent(state, childStarted), state), OperationCancelled);
    EXPECT_FALSE(childStarted.load()) << "cancelled child task must not start";
}

TEST(AsyncCancellationTest, PoolWorkIsNotExecutedAfterCancellation) {
    ThreadPool pool(1);
    auto state = std::make_shared<CancelState>();
    std::atomic<bool> continued{false};

    EXPECT_THROW(sync_wait(poolBody(pool, state, continued), state), OperationCancelled);
    EXPECT_FALSE(continued.load()) << "cancelled work must not run on a pool worker";
}

/// Ожидание мьютекса из отдельного потока: телу нужны только указатели/атомики теста.
struct MutexWaiterProbe {
    AsyncMutex* mutex;
    std::atomic<bool>* entered;
    std::atomic<bool>* cancelled;
    trust::CancelStatePtr state;

    void operator()() const {
        try {
            (void)sync_wait(mutexWaiter(*mutex, *entered), state);
        } catch (const OperationCancelled&) {
            cancelled->store(true);
        }
    }
};

TEST(AsyncCancellationTest, CancelledMutexWaiterDoesNotTakeOwnership) {
    AsyncMutex mutex;
    ASSERT_TRUE(mutex.try_lock()); // владелец — тестовый поток
    auto state = std::make_shared<CancelState>();
    std::atomic<bool> entered{false};
    std::atomic<bool> cancelled{false};

    std::thread waiter{MutexWaiterProbe{&mutex, &entered, &cancelled, state}};
    while (!entered.load()) {
        std::this_thread::yield();
    }
    // Отмена может прийти и до постановки в FIFO — результат ожидания тот же (OperationCancelled).
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    state->requestStop();
    mutex.unlock(); // владение отменённому не передаётся
    waiter.join();

    EXPECT_TRUE(cancelled.load()) << "cancelled waiter must observe OperationCancelled";
    ASSERT_TRUE(mutex.try_lock()) << "mutex ownership must not be lost by a cancelled waiter";
    mutex.unlock();
}

} // namespace