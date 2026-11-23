// Test file: Range runtime type (universal arithmetic range, half-open `[start, stop)` semantics).
#include "stdlib/core/builtin/range.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using trust::Dict;
using trust::Range;
using trust::Rational;
using trust::BigInteger;

namespace {

// -- Целые ------------------------------------------------------------------

TEST(RangeTest, DefaultStepAscending) {
    const Range<std::int64_t> r(1, 10);
    EXPECT_EQ(r.start(), 1);
    EXPECT_EQ(r.stop(), 10);
    EXPECT_EQ(r.step(), 1);   // start <= stop → +1
    EXPECT_EQ(r.count(), 9u); // [1,10) → 1..9
    EXPECT_FALSE(r.empty());
    EXPECT_EQ(r.at(0), 1);
    EXPECT_EQ(r.at(8), 9);
    EXPECT_THROW(r.at(9), trust::OutcomeMinus);
}

TEST(RangeTest, DefaultStepOnlyAscending) {
    // Дефолтный шаг всегда +1: start>stop без явного шага даёт ПУСТОЙ диапазон (не реверс).
    const Range<std::int64_t> r(10, 1);
    EXPECT_EQ(r.step(), 1);
    EXPECT_EQ(r.count(), 0u);
    EXPECT_TRUE(r.empty());
}

TEST(RangeTest, ExplicitNegativeStepDescends) {
    const Range<std::int64_t> r(10, 1, -1); // [10,1) шаг -1 → 10..2
    EXPECT_EQ(r.step(), -1);
    EXPECT_EQ(r.count(), 9u);
    EXPECT_EQ(r.at(0), 10);
    EXPECT_EQ(r.at(8), 2);
}

TEST(RangeTest, ExplicitStep) {
    const Range<std::int64_t> r(1, 10, 3);
    EXPECT_EQ(r.step(), 3);
    EXPECT_EQ(r.count(), 3u); // [1,10) шаг 3 → 1,4,7 (10 исключён)
    EXPECT_EQ(r.at(0), 1);
    EXPECT_EQ(r.at(1), 4);
    EXPECT_EQ(r.at(2), 7);
    EXPECT_EQ(r[0], 1);
    EXPECT_EQ(r[2], 7);
}

TEST(RangeTest, ExplicitStepNotReachingStop) {
    const Range<std::int64_t> r(1, 10, 4);
    EXPECT_EQ(r.count(), 3u); // 1,5,9 (10 недостижимо)
    EXPECT_EQ(r.at(2), 9);
}

TEST(RangeTest, SingleAndEmpty) {
    const Range<std::int64_t> single(5, 5); // [5,5) пусто
    EXPECT_TRUE(single.empty());
    EXPECT_EQ(single.count(), 0u);
    const Range<std::int64_t> empty(1, 10, -1); // обратный шаг, но start < stop
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.count(), 0u);
}

TEST(RangeTest, ContainsIntegral) {
    const Range<std::int64_t> r(1, 10, 2); // 1,3,5,7,9
    EXPECT_TRUE(r.contains(1));
    EXPECT_TRUE(r.contains(7));
    EXPECT_FALSE(r.contains(2));  // нечётный шаг
    EXPECT_FALSE(r.contains(10)); // вне диапазона
    EXPECT_FALSE(r.contains(0));
}

TEST(RangeTest, StepZeroThrows) {
    EXPECT_THROW(Range<std::int64_t>(0, 10, 0), trust::OutcomeMinus);
}

TEST(RangeTest, LazyIteratorForward) {
    const Range<std::int64_t> r(1, 5); // [1,5) → 1..4
    std::vector<std::int64_t> got;
    for (auto it = r.begin(); it != r.end(); ++it) {
        got.push_back(*it);
    }
    const std::vector<std::int64_t> expected{1, 2, 3, 4};
    EXPECT_EQ(got, expected);
    // cbegin/cend и range-for.
    std::vector<std::int64_t> got2;
    for (auto it = r.cbegin(); it != r.cend(); ++it) {
        got2.push_back(*it);
    }
    EXPECT_EQ(got2, expected);
}

TEST(RangeTest, ReversedLazy) {
    const Range<std::int64_t> r(1, 5);
    const auto rev = r.reversed();
    EXPECT_EQ(rev.start(), 4);   // последний элемент [1,5)
    EXPECT_EQ(rev.stop(), 0);    // start - step
    EXPECT_EQ(rev.step(), -1);
    EXPECT_EQ(rev.count(), 4u);
    EXPECT_EQ(rev.at(0), 4);
    EXPECT_EQ(rev.at(3), 1);
}

TEST(RangeTest, MaterializeVector) {
    const Range<std::int64_t> r(0, 4, 2); // [0,4) шаг 2 → 0,2 (4 исключён)
    const auto v = r.toVector();
    const std::vector<std::int64_t> expected{0, 2};
    EXPECT_EQ(v, expected);
    EXPECT_EQ(r.toArray(), expected);
    EXPECT_EQ(r.toList(), expected);
}

TEST(RangeTest, ToDict) {
    const Range<std::int64_t> r(1, 3); // [1,3) → 1,2
    const Dict d = r.toDict();
    EXPECT_EQ(d.size(), 2u);
    EXPECT_EQ(d.at("0").getAs<std::int64_t>(), 1);
    EXPECT_EQ(d.at("1").getAs<std::int64_t>(), 2);
}

TEST(RangeTest, Equality) {
    const Range<std::int64_t> a(1, 10, 2);
    const Range<std::int64_t> b(1, 10, 2);
    const Range<std::int64_t> c(1, 10, 3);
    EXPECT_EQ(a, b);
    EXPECT_NE(a, c);
}

// -- Вещественные -----------------------------------------------------------

TEST(RangeTest, FloatDefaultAndStep) {
    const Range<double> r(0.0, 1.0, 0.01);
    EXPECT_DOUBLE_EQ(r.start(), 0.0);
    EXPECT_DOUBLE_EQ(r.stop(), 1.0);
    EXPECT_DOUBLE_EQ(r.step(), 0.01);
    EXPECT_EQ(r.count(), 100u); // [0,1) шаг 0.01 → 0..0.99
    EXPECT_DOUBLE_EQ(r.at(0), 0.0);
    EXPECT_DOUBLE_EQ(r.at(99), 0.99);
    const Range<double> asc(0.0, 1.0);
    EXPECT_DOUBLE_EQ(asc.step(), 1.0);
    EXPECT_EQ(asc.count(), 1u); // [0,1) → только 0.0
}

TEST(RangeTest, FloatContains) {
    const Range<double> r(0.0, 1.0, 0.25); // [0,1) → 0, .25, .5, .75
    EXPECT_TRUE(r.contains(0.0));
    EXPECT_TRUE(r.contains(0.5));
    EXPECT_FALSE(r.contains(1.0)); // stop исключён
    EXPECT_FALSE(r.contains(0.3));
}

// -- Рациональные -----------------------------------------------------------

TEST(RangeTest, RationalRange) {
    const Range<Rational> r(Rational(0), Rational(100));
    EXPECT_EQ(r.count(), 100u); // [0,100) → 0..99
    EXPECT_EQ(r.at(0).GetAsInteger(), 0);
    EXPECT_EQ(r.at(99).GetAsInteger(), 99);
    EXPECT_TRUE(r.contains(Rational(50)));
    EXPECT_FALSE(r.contains(Rational(101)));
    EXPECT_FALSE(r.contains(Rational(-1)));
}

TEST(RangeTest, RationalFractionalStep) {
    const Range<Rational> r(Rational(0), Rational(1), Rational("1\\3"));
    EXPECT_EQ(r.count(), 3u); // [0,1) → 0, 1/3, 2/3
    EXPECT_EQ(r.at(1).GetAsString(), "1\\3");
    EXPECT_TRUE(r.contains(Rational("2\\3")));
}


TEST(RangeTest, BigIntegerRange) {
    const Range<BigInteger> r(BigInteger(0), BigInteger(10)); // [0,10) -> 0..9
    EXPECT_EQ(r.count(), 10u);
    EXPECT_EQ(r.at(0).GetAsInteger(), 0);
    EXPECT_EQ(r.at(9).GetAsInteger(), 9);
    EXPECT_TRUE(r.contains(BigInteger(5)));
    EXPECT_FALSE(r.contains(BigInteger(10)));
}

} // namespace
