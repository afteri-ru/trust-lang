// Test file: trust::SyncGenerator - lazy coroutine generator.
#include "stdlib/core/async/generator.hpp"
#include "stdlib/core/builtin/range.hpp"

#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

using trust::lazyRange;
using trust::SyncGenerator;

namespace {

SyncGenerator<int> makeInts() {
    co_yield 1;
    co_yield 2;
    co_yield 3;
}

SyncGenerator<int> makeEmpty() {
    co_return;
}

SyncGenerator<int> makeThrowing() {
    co_yield 1;
    throw std::runtime_error("boom");
}

TEST(SyncGeneratorTest, YieldsSequence) {
    int sum = 0;
    for (int value : makeInts()) {
        sum += value;
    }
    EXPECT_EQ(sum, 6);
}

TEST(SyncGeneratorTest, EmptyGenerator) {
    int count = 0;
    for (int value : makeEmpty()) {
        (void)value;
        ++count;
    }
    EXPECT_EQ(count, 0);
}

TEST(SyncGeneratorTest, IsSinglePassMoveOnly) {
    static_assert(!std::is_copy_constructible_v<SyncGenerator<int>>);
    static_assert(!std::is_copy_assignable_v<SyncGenerator<int>>);
    static_assert(std::is_move_constructible_v<SyncGenerator<int>>);
    static_assert(std::is_move_assignable_v<SyncGenerator<int>>);
}

TEST(SyncGeneratorTest, MoveTransfersOwnership) {
    SyncGenerator<int> source = makeInts();
    SyncGenerator<int> moved = std::move(source);
    int sum = 0;
    for (int value : moved) {
        sum += value;
    }
    EXPECT_EQ(sum, 6);
}

TEST(SyncGeneratorTest, PropagatesException) {
    EXPECT_THROW(
        {
            for (int value : makeThrowing()) {
                (void)value;
            }
        },
        std::runtime_error);
}

TEST(SyncGeneratorTest, RejectsSecondBegin) {
    SyncGenerator<int> generator = makeInts();
    auto first = generator.begin();
    ASSERT_NE(first, std::default_sentinel);
    EXPECT_THROW(generator.begin(), trust::OutcomeMinus);
}

TEST(SyncGeneratorTest, RejectsDereferenceAfterEnd) {
    SyncGenerator<int> generator = makeEmpty();
    auto it = generator.begin();
    EXPECT_EQ(it, std::default_sentinel);
    EXPECT_THROW(*it, trust::OutcomeMinus);
}

TEST(SyncGeneratorTest, RejectsIncrementPastEnd) {
    SyncGenerator<int> generator = makeEmpty();
    auto it = generator.begin();
    EXPECT_THROW(++it, trust::OutcomeMinus);
}

TEST(SyncGeneratorTest, LazyRangeOverVector) {
    std::vector<int> values{4, 5, 6};
    int sum = 0;
    auto generator = lazyRange(values);
    for (int value : generator) {
        sum += value;
    }
    EXPECT_EQ(sum, 15);
}

// Контракт D3: потребление синхронного генератора — вложенный input-итератор (`begin/++`),
// продюсер возобновляется инлайн на потоке потребителя; асинхронного шага (`next()`) нет.
TEST(SyncGeneratorTest, IteratorIsSynchronousInputIterator) {
    static_assert(std::is_same_v<decltype(std::declval<SyncGenerator<int>&>().begin()), SyncGenerator<int>::iterator>);
    static_assert(std::is_same_v<typename SyncGenerator<int>::iterator::iterator_concept, std::input_iterator_tag>);
}

TEST(SyncGeneratorTest, LazyRangeOverTrustRange) {
    const trust::Range<std::int64_t> range(1, 5); // [1,5) half-open → 1..4
    int sum = 0;
    auto generator = lazyRange(range);
    for (std::int64_t value : generator) {
        sum += static_cast<int>(value);
    }
    EXPECT_EQ(sum, 10); // 1 + 2 + 3 + 4
}

} // namespace
