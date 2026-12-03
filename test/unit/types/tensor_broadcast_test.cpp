// test/unit/types/tensor_broadcast_test.cpp
// Юнит-тесты единого владельца правила broadcasting статических форм тензора
// (types/tensor_broadcast.hpp): совместимость и форма результата (NumPy/torch, выравнивание справа).

#include "types/tensor_broadcast.hpp"

#include "gtest/gtest.h"

namespace trust {
namespace {

TEST(TensorBroadcastTest, EqualShapes) {
    const TensorBroadcastShape r = broadcastTensorShapes({2, 3}, {2, 3});
    EXPECT_TRUE(r.compatible);
    EXPECT_EQ(r.shape, (std::vector<uint64_t>{2, 3}));
}

TEST(TensorBroadcastTest, ScalarToOne) {
    // Ось размера 1 растягивается до размера другой.
    const TensorBroadcastShape r = broadcastTensorShapes({1, 3}, {2, 3});
    EXPECT_TRUE(r.compatible);
    EXPECT_EQ(r.shape, (std::vector<uint64_t>{2, 3}));
}

TEST(TensorBroadcastTest, RankPromotionRightAligned) {
    // [3] выравнивается справа к [2,3] -> [2,3].
    const TensorBroadcastShape r = broadcastTensorShapes({3}, {2, 3});
    EXPECT_TRUE(r.compatible);
    EXPECT_EQ(r.shape, (std::vector<uint64_t>{2, 3}));
}

TEST(TensorBroadcastTest, IncompatibleShapes) {
    const TensorBroadcastShape r = broadcastTensorShapes({2, 3}, {4, 3});
    EXPECT_FALSE(r.compatible);
    EXPECT_TRUE(r.shape.empty());
}

TEST(TensorBroadcastTest, DynamicShapeStaysUnknown) {
    // Пустая форма — ранг неизвестен/динамический: статически не выводится, несовместимость не
    // опровергается (runtime проверяет фактическую форму).
    const TensorBroadcastShape r = broadcastTensorShapes({}, {2, 3});
    EXPECT_TRUE(r.compatible);
    EXPECT_TRUE(r.shape.empty());
}

} // namespace
} // namespace trust