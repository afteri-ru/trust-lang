// Test file: trust::IteratorCore<T, Cap, Dir> - single type-erased cursor template (range-ctor only).
#include "stdlib/core/iterator.hpp"

#include <concepts>
#include <cstdint>
#include <forward_list>
#include <list>
#include <map>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

namespace {

using ForwardIter = trust::IteratorCore<int, trust::ForwardCapTag, trust::ForwardDirTag>;
using BidirectionalIter = trust::IteratorCore<int, trust::BidirectionalCapTag, trust::ForwardDirTag>;
using RandomAccessIter = trust::IteratorCore<int, trust::RandomAccessCapTag, trust::ForwardDirTag>;
using ReverseRandomAccessIter = trust::IteratorCore<int, trust::RandomAccessCapTag, trust::ReverseDirTag>;

TEST(IteratorTest, FromContainer) {
    std::vector<int> values{1, 2, 3};
    RandomAccessIter it{values};
    EXPECT_EQ(*it, 1);
    EXPECT_EQ(*it++, 1);
    EXPECT_EQ(*it, 2);
    EXPECT_EQ(*++it, 3);
    EXPECT_TRUE(static_cast<bool>(it));
    ++it;
    EXPECT_FALSE(static_cast<bool>(it));
}

TEST(IteratorTest, CopyIsIndependent) {
    std::vector<int> values{1, 2, 3};
    RandomAccessIter it{values};
    RandomAccessIter copy = it;
    ++copy;
    EXPECT_EQ(*it, 1);
    EXPECT_EQ(*copy, 2);
}

TEST(IteratorTest, ReverseFromSameObject) {
    std::vector<int> values{1, 2, 3};
    ReverseRandomAccessIter it{values};
    int sum = 0;
    while (it) {
        sum += *it;
        ++it;
    }
    EXPECT_EQ(sum, 6); // 3 + 2 + 1
}

TEST(IteratorTest, DecrementBidirectional) {
    std::list<int> values{1, 2, 3};
    BidirectionalIter it{values};
    ++it;
    ++it;
    EXPECT_EQ(*it, 3);
    EXPECT_EQ(*it--, 3);
    EXPECT_EQ(*it, 2);
    EXPECT_EQ(*--it, 1);
}

TEST(IteratorTest, DecrementForwardOnlyThrows) {
    std::forward_list<int> values{1, 2};
    ForwardIter it{values};
    EXPECT_THROW(--it, std::runtime_error);
}

TEST(IteratorTest, OffsetAtAndAdvance) {
    std::vector<int> values{10, 20, 30};
    RandomAccessIter it{values};
    EXPECT_EQ(it.at(2), 30);
    it.advance(1);
    EXPECT_EQ(*it, 20);
    it.advance(-1);
    EXPECT_EQ(*it, 10);
    EXPECT_THROW(it.at(5), std::runtime_error); // past end: no silent clamp
}

TEST(IteratorTest, EmptyIteratorThrows) {
    RandomAccessIter it;
    EXPECT_FALSE(static_cast<bool>(it));
    EXPECT_THROW(*it, std::runtime_error);
    EXPECT_THROW(++it, std::runtime_error);
    EXPECT_THROW(--it, std::runtime_error);
}

TEST(IteratorTest, ExhaustedThrows) {
    std::vector<int> values{1};
    RandomAccessIter it{values};
    EXPECT_EQ(*it, 1);
    ++it;
    EXPECT_FALSE(static_cast<bool>(it));
    EXPECT_THROW(*it, std::runtime_error);
    EXPECT_THROW(++it, std::runtime_error);
}

TEST(IteratorTest, MapValuesRangeCtor) {
    std::map<std::string, int> values{{"a", 1}, {"b", 2}};
    trust::IteratorCore<std::pair<const std::string, int>, trust::BidirectionalCapTag, trust::ForwardDirTag> it{values};
    int sum = 0;
    while (it) {
        sum += (*it).second;
        ++it;
    }
    EXPECT_EQ(sum, 3);
}

TEST(IteratorTest, RejectsTemporaryContainer) {
    static_assert(!std::constructible_from<RandomAccessIter, std::vector<int>>);
    static_assert(std::constructible_from<RandomAccessIter, std::vector<int>&>);
}

} // namespace
