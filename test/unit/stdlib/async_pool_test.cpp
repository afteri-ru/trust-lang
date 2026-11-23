// Test file: trust::AsyncPool - schedule() awaitable on a fixed-size pool.
#include "stdlib/core/async/task.hpp"
#include "stdlib/core/async/thread_pool.hpp"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

#include <gtest/gtest.h>

using trust::AsyncPool;
using trust::sync_wait;
using trust::Task;

namespace {

Task<std::thread::id> resumeOnPool(AsyncPool& pool) {
    co_await pool.schedule();
    co_return std::this_thread::get_id();
}

Task<void> countOnPool(AsyncPool& pool, std::atomic<int>& counter, int iterations) {
    for (int i = 0; i < iterations; ++i) {
        co_await pool.schedule();
        counter.fetch_add(1, std::memory_order_relaxed);
    }
}

Task<bool> currentIs(AsyncPool& pool) {
    co_await pool.schedule();
    co_return AsyncPool::current() == &pool;
}

/// Отмечает, сколько задач исполнялось одновременно (maxInside = 2 доказывает реальный параллелизм).
Task<void> overlap(std::atomic<int>& inside, std::atomic<int>& maxInside) {
    inside.fetch_add(1);
    int value = inside.load();
    int seen = maxInside.load();
    while (value > seen && !maxInside.compare_exchange_weak(seen, value)) {
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    inside.fetch_sub(1);
    co_return;
}

/// Завершается через `ms` и только затем инкрементирует `done` (для проверки структурного ожидания).
Task<int> markAfter(std::atomic<int>& done, int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    done.fetch_add(1);
    co_return ms;
}

Task<int> throwing() {
    throw std::runtime_error("boom");
    co_return 0;
}

Task<void> allConcurrent(AsyncPool& pool, std::atomic<int>& inside, std::atomic<int>& maxInside) {
    co_await pool.when_all(overlap(inside, maxInside), overlap(inside, maxInside));
}

Task<void> anyBothAwaited(AsyncPool& pool, std::atomic<int>& done) {
    co_await pool.when_any(markAfter(done, 20), markAfter(done, 120));
}

Task<void> allWithError(AsyncPool& pool, std::atomic<int>& done) {
    co_await pool.when_all(throwing(), markAfter(done, 40));
}

Task<void> anyAllFail(AsyncPool& pool) {
    co_await pool.when_any(throwing(), throwing());
}

} // namespace

TEST(AsyncPoolTest, ResumesOnWorkerThread) {
    AsyncPool pool(2);
    const std::thread::id caller = std::this_thread::get_id();
    const std::thread::id worker = sync_wait(resumeOnPool(pool));
    EXPECT_NE(worker, caller);
}

TEST(AsyncPoolTest, ExecutesManyTasks) {
    AsyncPool pool(4);
    std::atomic<int> counter{0};
    sync_wait(countOnPool(pool, counter, 100));
    EXPECT_EQ(counter.load(), 100);
}

TEST(AsyncPoolTest, ReportsThreadCount) {
    AsyncPool pool(3);
    EXPECT_EQ(pool.threadCount(), 3u);
}

TEST(AsyncPoolTest, RejectsZeroThreads) {
    EXPECT_THROW(AsyncPool(0), trust::OutcomeMinus);
}

TEST(AsyncPoolTest, CurrentInsideWorker) {
    AsyncPool pool(1);
    EXPECT_TRUE(sync_wait(currentIs(pool)));
    EXPECT_EQ(AsyncPool::current(), nullptr);
}

TEST(AsyncPoolTest, WhenAllRunsTasksConcurrently) {
    AsyncPool pool(2);
    std::atomic<int> inside{0};
    std::atomic<int> maxInside{0};
    sync_wait(allConcurrent(pool, inside, maxInside));
    EXPECT_GE(maxInside.load(), 2); // обе задачи исполнялись одновременно -> реальный параллелизм
    EXPECT_EQ(inside.load(), 0);
}

TEST(AsyncPoolTest, WhenAllPropagatesErrorAfterAllComplete) {
    AsyncPool pool(2);
    std::atomic<int> done{0};
    EXPECT_THROW(sync_wait(allWithError(pool, done)), std::runtime_error);
    EXPECT_EQ(done.load(), 1); // «медленная» задача всё равно дождалась завершения (структурный join)
}

TEST(AsyncPoolTest, WhenAnyAwaitsLoserBeforeResuming) {
    AsyncPool pool(2);
    std::atomic<int> done{0};
    sync_wait(anyBothAwaited(pool, done));
    EXPECT_EQ(done.load(), 2); // проигравший отменён, но ДОЖДАЛ завершения (кадр не разрушается)
}

TEST(AsyncPoolTest, WhenAnyAllFailPropagatesError) {
    AsyncPool pool(2);
    EXPECT_THROW(sync_wait(anyAllFail(pool)), std::runtime_error);
}
