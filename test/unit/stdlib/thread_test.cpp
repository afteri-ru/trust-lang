// Test file: trust::PThread / trust::ThreadJob / trust::ThreadAttributes - POSIX pthreads.
// A thread job is assembled by the static member templates (`ThreadJob::create` /
// `ThreadJob::createGuarded`) and started by `PThread::spawn(job[, attrs])`. A body exception is
// captured in the thread and delivered at the join point (never terminate).
#include "stdlib/core/thread.hpp"
#include "stdlib/core/trusted-cpp-sync.hpp"

#include <atomic>
#include <cstdint>
#include <chrono>
#include <pthread.h>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

namespace {

std::atomic<int> g_counter{0};
std::atomic<int> g_errorHandlerCalls{0};
std::atomic<std::size_t> g_observedStackSize{0};
std::string g_observedName;

void bumpBy(int by) {
    g_counter.fetch_add(by, std::memory_order_relaxed);
}

void recordPair(int a, int b, int* out) {
    *out = a * 100 + b;
}

void throwRuntimeError() {
    throw std::runtime_error("body failed");
}

void throwNonStdError() {
    throw 42; // не std::exception: перебрасывается в join() как есть
}

void countError() {
    g_errorHandlerCalls.fetch_add(1, std::memory_order_relaxed);
}

void throwingHandler() {
    throw std::runtime_error("handler failed");
}

std::atomic<int> g_signalledHandlerRan{0};

void throwingBodyOnSignal() {
    throw std::runtime_error("body failed");
}

void throwingHandlerOnSignal() {
    g_signalledHandlerRan.store(1, std::memory_order_relaxed);
    throw std::runtime_error("handler failed");
}

void succeed() {
}

void recordStackSize() {
    pthread_attr_t attr;
    ASSERT_EQ(::pthread_getattr_np(::pthread_self(), &attr), 0);
    void* addr = nullptr;
    std::size_t size = 0;
    ASSERT_EQ(::pthread_attr_getstack(&attr, &addr, &size), 0);
    ::pthread_attr_destroy(&attr);
    g_observedStackSize.store(size, std::memory_order_relaxed);
}

void recordName() {
    char buffer[32] = {};
    ::pthread_getname_np(::pthread_self(), buffer, sizeof(buffer));
    g_observedName = buffer;
}

void waitFor(const std::atomic<int>& value) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (value.load() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::yield();
    }
}

} // namespace

TEST(PThreadJobTest, SpawnTypedFunctionAndJoin) {
    g_counter.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&bumpBy, 3));
    EXPECT_TRUE(thread.joinable());
    thread.join();
    EXPECT_FALSE(thread.joinable());
    EXPECT_EQ(g_counter.load(), 3);
}

TEST(PThreadJobTest, AcceptsLambdaBody) {
    g_counter.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create([](int by) { g_counter.fetch_add(by, std::memory_order_relaxed); }, 7));
    thread.join();
    EXPECT_EQ(g_counter.load(), 7);
}

TEST(PThreadJobTest, TypedArgumentsArePassedInOrder) {
    int out = -1;
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&recordPair, 4, 2, &out));
    thread.join();
    EXPECT_EQ(out, 402);
}

TEST(PThreadJobTest, SharedHandleKeepsObjectAlive) {
    trust::PThread thread;
    {
        trust::AccessShared<int, trust::AccessMutex> value = trust::AccessShared<int, trust::AccessMutex>::from_value(0);
        thread = trust::PThread::spawn(trust::ThreadJob::create([](trust::AccessShared<int, trust::AccessMutex> v) { *v.lock() = 9; }, value));
        // value выходит из области видимости до join: копия handle в задаче удерживает объект.
    }
    thread.join();
}

TEST(PThreadJobTest, BodyExceptionIsRethrownAtJoin) {
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&throwRuntimeError));
    EXPECT_THROW(thread.join(), std::runtime_error);
}

TEST(PThreadJobTest, NonStdExceptionIsRethrownAtJoin) {
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&throwNonStdError));
    EXPECT_THROW(thread.join(), int);
}

TEST(PThreadJobTest, GuardedHandlerCalledOnBodyException) {
    g_errorHandlerCalls.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&throwRuntimeError, &countError));
    thread.join();
    EXPECT_EQ(g_errorHandlerCalls.load(), 1);
}

TEST(PThreadJobTest, GuardedHandlerCalledOnNonStdException) {
    g_errorHandlerCalls.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&throwNonStdError, &countError));
    thread.join();
    EXPECT_EQ(g_errorHandlerCalls.load(), 1);
}

TEST(PThreadJobTest, GuardedHandlerNotCalledOnSuccess) {
    g_errorHandlerCalls.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&succeed, &countError));
    thread.join();
    EXPECT_EQ(g_errorHandlerCalls.load(), 0);
}

TEST(PThreadJobTest, GuardedAcceptsLambdaHandler) {
    g_errorHandlerCalls.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&throwRuntimeError, [] { countError(); }));
    thread.join();
    EXPECT_EQ(g_errorHandlerCalls.load(), 1);
}

TEST(PThreadJobTest, ThrowingHandlerIsDeliveredAtJoin) {
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&throwRuntimeError, &throwingHandler));
    EXPECT_THROW(thread.join(), std::runtime_error);
}

TEST(PThreadHandleTest, DetachUnguardedJobThrows) {
    g_counter.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&bumpBy, 5));
    EXPECT_THROW(thread.detach(), std::runtime_error);
    thread.join();
    EXPECT_EQ(g_counter.load(), 5);
}

TEST(PThreadHandleTest, DetachGuardedJobLeavesThreadUnjoinable) {
    g_counter.store(0);
    g_errorHandlerCalls.store(0);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&bumpBy, &countError, 5));
    thread.detach();
    EXPECT_FALSE(thread.joinable());
    waitFor(g_counter);
    EXPECT_EQ(g_counter.load(), 5);
}

TEST(PThreadHandleTest, JoinOnNonJoinableThrows) {
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&bumpBy, 1));
    thread.join();
    EXPECT_THROW(thread.join(), std::runtime_error);
    EXPECT_THROW(thread.detach(), std::runtime_error);
}

TEST(PThreadHandleTest, MoveTransfersOwnership) {
    g_counter.store(0);
    trust::PThread first = trust::PThread::spawn(trust::ThreadJob::create(&bumpBy, 2));
    trust::PThread second = std::move(first);
    EXPECT_FALSE(first.joinable());
    EXPECT_TRUE(second.joinable());
    second.join();
    EXPECT_EQ(g_counter.load(), 2);
}

TEST(PThreadHandleTest, DestroyingJoinableThreadTerminates) {
    EXPECT_DEATH(
        {
            trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&succeed));
            (void)thread;
        },
        "destroyed while joinable");
}

TEST(PThreadHandleTest, MoveAssignToJoinableThreadTerminates) {
    EXPECT_DEATH(
        {
            trust::PThread first = trust::PThread::spawn(trust::ThreadJob::create(&succeed));
            trust::PThread second = trust::PThread::spawn(trust::ThreadJob::create(&succeed));
            first = std::move(second);
        },
        "move-assigned while joinable");
}

TEST(PThreadHandleTest, EmptyJobIsRejected) {
    EXPECT_THROW(trust::PThread::spawn(trust::ThreadJob{}), std::runtime_error);
}

TEST(PThreadAttributesTest, InvalidStackSizeIsRejected) {
    trust::ThreadAttributes attrs;
    EXPECT_THROW(attrs.stackSize(1), std::runtime_error);
}

TEST(PThreadAttributesTest, InvalidNameIsRejected) {
    trust::ThreadAttributes attrs;
    EXPECT_THROW(attrs.name(""), std::runtime_error);
    EXPECT_THROW(attrs.name("0123456789abcdef"), std::runtime_error);
}

TEST(PThreadAttributesTest, StackSizeIsApplied) {
    g_observedStackSize.store(0);
    constexpr std::uint64_t kStackSize = 2 * 1024 * 1024;
    trust::ThreadAttributes attrs;
    attrs.stackSize(kStackSize);
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&recordStackSize), attrs);
    thread.join();
    EXPECT_GE(g_observedStackSize.load(), kStackSize);
}

TEST(PThreadAttributesTest, NameIsApplied) {
    g_observedName.clear();
    trust::ThreadAttributes attrs;
    attrs.name("trust-worker");
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::create(&recordName), attrs);
    thread.join();
    EXPECT_EQ(g_observedName, "trust-worker");
}

TEST(PThreadAttributesTest, DetachedAttrRequiresGuardedJob) {
    trust::ThreadAttributes attrs;
    attrs.detached();
    EXPECT_THROW(trust::PThread::spawn(trust::ThreadJob::create(&succeed), attrs), std::runtime_error);
}

// Moved-from `ThreadAttributes` — невалидное состояние публичного API: явная ошибка, не UB.
TEST(PThreadAttributesTest, MovedFromAttributesIsRejected) {
    trust::ThreadAttributes attrs;
    trust::ThreadAttributes moved(std::move(attrs));
    (void)moved;
    EXPECT_THROW(attrs.stackSize(2 * 1024 * 1024), std::runtime_error);
    EXPECT_THROW(attrs.name("worker"), std::runtime_error);
    EXPECT_THROW(attrs.detached(), std::runtime_error);
    EXPECT_THROW(trust::PThread::spawn(trust::ThreadJob::create(&succeed), attrs), std::runtime_error);
}

TEST(PThreadAttributesTest, DetachedGuardedJobStarts) {
    g_counter.store(0);
    trust::ThreadAttributes attrs;
    attrs.detached();
    trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&bumpBy, &countError, 4), attrs);
    EXPECT_FALSE(thread.joinable());
    waitFor(g_counter);
    EXPECT_EQ(g_counter.load(), 4);
}

TEST(PThreadHandleTest, DetachedHandlerFailureTerminates) {
    EXPECT_DEATH(
        {
            trust::thread_detail::LaunchState state;
            state.body = [] { throw std::runtime_error("body failed"); };
            state.handler = [] { throw std::runtime_error("handler failed"); };
            state.detached.store(true);
            state.run();
        },
        "error handler failed in a detached thread");
}

// Ошибка тела+обработчика уже сохранена ДО detach (гонка с run()): точка join() отсутствует,
// поэтому detach() обязан завершить процесс ЯВНО, а не потерять ошибку тихо.
TEST(PThreadHandleTest, DetachAfterCapturedErrorTerminates) {
    g_signalledHandlerRan.store(0);
    EXPECT_DEATH(
        {
            trust::PThread thread = trust::PThread::spawn(trust::ThreadJob::createGuarded(&throwingBodyOnSignal, &throwingHandlerOnSignal));
            waitFor(g_signalledHandlerRan);
            // Дать потоку сохранить ошибку и завершиться до detach().
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            thread.detach();
        },
        "detach\\(\\) after the body error was captured");
}
