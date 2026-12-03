#include "runtime/torch/tensor.hpp"
#include "stdlib/core/tensor.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <vector>

using namespace trust;

TEST(TensorValueTest, CreateDtypeShape) {
    Tensor<float> t({2, 3}, {1.0F, 2.0F, 3.0F, 4.0F, 5.0F, 6.0F});
    EXPECT_EQ(t.dtype(), TRUST_TENSOR_DTYPE_FLOAT32);
    EXPECT_EQ(t.rank(), 2);
    EXPECT_EQ(t.numel(), 6);
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2, 3}));
}

TEST(TensorValueTest, ZeroInitialized) {
    Tensor<int32_t> t({2, 2});
    EXPECT_EQ(t.numel(), 4);
    EXPECT_EQ(t(0, 0), 0);
    EXPECT_EQ(t(1, 1), 0);
}

TEST(TensorValueTest, ElementAccessAndWrite) {
    Tensor<float> t({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    EXPECT_FLOAT_EQ(t[0], 1.0F);
    EXPECT_FLOAT_EQ(t(1, 0), 3.0F);
    t[1] = 20.0F;
    t(1, 1) = 40.0F;
    EXPECT_FLOAT_EQ(t(0, 1), 20.0F);
    EXPECT_FLOAT_EQ(t(1, 1), 40.0F);
}

// A flat single-index write on a NON-CONTIGUOUS rank>=2 tensor must write THROUGH, not into a
// temporary copy. `t[3]` = flat row-major offset on a row/col view (a transposed tensor is a
// non-contiguous view sharing storage with the base): the write must be visible in the base.
TEST(TensorValueTest, FlatWriteThroughNonContiguousView) {
    auto base = torch::arange(6).reshape({2, 3}); // [[0,1,2],[3,4,5]] (contiguous)
    auto view = base.t();                         // [[0,3],[1,4],[2,5]] (NON-contiguous view)
    TorchTensor tt(view);
    Tensor<int64_t> t(tt.as_var_handle());
    t[3] = 99; // flat index 3 -> row 1, col 1
    EXPECT_EQ(view[1][1].item<int64_t>(), 99);
}

TEST(TensorValueTest, NegativeIndex) {
    Tensor<int64_t> t({2, 3}, {1, 2, 3, 4, 5, 6});
    EXPECT_EQ(t(0, -1), 3);
    EXPECT_EQ(t(-1, 0), 4);
    EXPECT_THROW(
        {
            const auto value = static_cast<int64_t>(t(0, 3));
            (void)value;
        },
        std::runtime_error);
}

TEST(TensorValueTest, Arithmetic) {
    Tensor<float> a({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    Tensor<float> b({2, 2}, {10.0F, 20.0F, 30.0F, 40.0F});

    const Tensor<float> sum = a + b;
    EXPECT_FLOAT_EQ(sum(0, 0), 11.0F);
    EXPECT_FLOAT_EQ(sum(1, 1), 44.0F);

    const Tensor<float> scaled = a * 2.0F;
    EXPECT_FLOAT_EQ(scaled(1, 0), 6.0F);

    const Tensor<float> reversed = 10.0F - a;
    EXPECT_FLOAT_EQ(reversed(0, 0), 9.0F);
}

TEST(TensorValueTest, MatmulSumReshape) {
    Tensor<float> a({2, 3}, {1, 2, 3, 4, 5, 6});
    Tensor<float> b({3, 2}, {1, 2, 3, 4, 5, 6});

    const Tensor<float> m = a.matmul(b);
    EXPECT_EQ(m.shape(), (std::vector<int64_t>{2, 2}));
    EXPECT_FLOAT_EQ(m(0, 0), 22.0F);
    EXPECT_FLOAT_EQ(m(1, 1), 64.0F);

    const Tensor<float> s = a.sum();
    EXPECT_EQ(s.numel(), 1);
    EXPECT_FLOAT_EQ(s.item(), 21.0F);

    const Tensor<float> r = a.reshape({3, 2});
    EXPECT_EQ(r.shape(), (std::vector<int64_t>{3, 2}));
    EXPECT_FLOAT_EQ(r(2, 1), 6.0F);
}

// -- Comparisons / logical operations yield element-wise Bool tensors (broadcast-compatible) --

TEST(TensorValueTest, ComparisonsElementwise) {
    Tensor<float> a({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    Tensor<float> b({2, 2}, {4.0F, 3.0F, 2.0F, 1.0F});

    const Tensor<bool> lt = a < b;
    EXPECT_EQ(static_cast<bool>(lt(0, 0)), true);
    EXPECT_EQ(static_cast<bool>(lt(1, 1)), false);

    const Tensor<bool> eq = a == b;
    EXPECT_EQ(static_cast<bool>(eq(0, 0)), false);
    EXPECT_EQ(static_cast<bool>(eq(1, 1)), false);

    const Tensor<bool> gt = a > 2.0F;
    EXPECT_EQ(static_cast<bool>(gt(0, 0)), false);
    EXPECT_EQ(static_cast<bool>(gt(1, 0)), true);
}

TEST(TensorValueTest, LogicalElementwise) {
    Tensor<float> a({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    Tensor<float> b({2, 2}, {4.0F, 3.0F, 2.0F, 1.0F});
    const Tensor<bool> p = a > 1.0F;
    const Tensor<bool> q = b < 3.0F;
    const Tensor<bool> r = p && q;
    EXPECT_EQ(static_cast<bool>(r(0, 0)), false);
    EXPECT_EQ(static_cast<bool>(r(1, 0)), true);
}

TEST(TensorValueTest, UnaryAndShapeTransforms) {
    Tensor<int32_t> a({2, 2}, {1, -2, 3, -4});
    const Tensor<int32_t> n = a.neg();
    EXPECT_EQ(static_cast<int32_t>(n(0, 1)), 2);
    const Tensor<int32_t> ab = a.abs();
    EXPECT_EQ(static_cast<int32_t>(ab(1, 1)), 4);
    const Tensor<int32_t> mx = a.max();
    EXPECT_EQ(static_cast<int32_t>(mx[0]), 3);

    Tensor<int32_t> p({2, 2}, {1, 2, 3, 4});
    const Tensor<int32_t> t = p.transpose();
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2, 2}));
    EXPECT_EQ(static_cast<int32_t>(t(0, 1)), 3);
    const Tensor<int32_t> f = p.flatten();
    EXPECT_EQ(f.shape(), (std::vector<int64_t>{4}));
    const Tensor<int32_t> u = p.unsqueeze(0);
    EXPECT_EQ(u.shape(), (std::vector<int64_t>{1, 2, 2}));
}

TEST(TorchTensorTest, RoundTrip) {
    auto native = torch::ones({2, 3});
    TorchTensor tt(native);
    EXPECT_EQ(tt.native().sizes().vec(), (std::vector<int64_t>{2, 3}));

    TensorHandle handle = tt.as_var_handle();
    EXPECT_TRUE(static_cast<bool>(handle));

    TorchTensor back(handle);
    EXPECT_TRUE(torch::all(back.native() == 1).item<bool>());
}

// -- Tensor initialization from a string: a string is a sequence of symbols (their codes) --

TEST(TensorInitTest, FromStringSymbols) {
    Tensor<int32_t> t = Tensor<int32_t>::fromString("AB");
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2}));
    EXPECT_EQ(t(0), 65);
    EXPECT_EQ(t(1), 66);
}

TEST(TensorInitTest, FromEmptyString) {
    Tensor<int32_t> t = Tensor<int32_t>::fromString("");
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{0}));
    EXPECT_EQ(t.numel(), 0);
}

// -- Character families as tensor elements: byte string -> byte codes, wide -> code units --

TEST(TensorInitTest, FromByteStringCodes) {
    Tensor<char> t = Tensor<char>::fromString("AB");
    EXPECT_EQ(t.dtype(), TRUST_TENSOR_DTYPE_INT8);
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2}));
    EXPECT_EQ(static_cast<int>(t(0)), 65);
    EXPECT_EQ(static_cast<int>(t(1)), 66);
    EXPECT_EQ(tensorToString(t), "tensor(shape=[2], data=[65, 66])");
}

TEST(TensorInitTest, FromWideStringCodes) {
    Tensor<char32_t> t = Tensor<char32_t>::fromString(U"AB");
    EXPECT_EQ(t.dtype(), TRUST_TENSOR_DTYPE_INT32);
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2}));
    EXPECT_EQ(t(0), 65);
    EXPECT_EQ(t(1), 66);
}

// -- Tensor initialization from a heterogeneous Dict (nested dicts give the shape) --

TEST(TensorInitTest, FromDictFlat) {
    Dict d;
    d.push_back("", Any(int64_t(1)));
    d.push_back("", Any(int64_t(2)));
    d.push_back("", Any(int64_t(3)));
    Tensor<float> t = Tensor<float>::fromDict(d);
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{3}));
    EXPECT_FLOAT_EQ(t(1), 2.0F);
}

TEST(TensorInitTest, FromDictNested) {
    Dict row1;
    row1.push_back("", Any(int64_t(1)));
    row1.push_back("", Any(int64_t(2)));
    Dict row2;
    row2.push_back("", Any(int64_t(3)));
    row2.push_back("", Any(int64_t(4)));
    Dict outer;
    outer.push_back("", Any(row1));
    outer.push_back("", Any(row2));
    Tensor<float> t = Tensor<float>::fromDict(outer);
    EXPECT_EQ(t.shape(), (std::vector<int64_t>{2, 2}));
    EXPECT_FLOAT_EQ(t(1, 1), 4.0F);
    EXPECT_FLOAT_EQ(t(0, 1), 2.0F);
}

TEST(TensorInitTest, FromDictMixedThrows) {
    Dict d;
    d.push_back("", Any(int64_t(1)));
    Dict nested;
    nested.push_back("", Any(int64_t(2)));
    d.push_back("", Any(nested));
    EXPECT_THROW(
        {
            Tensor<float> t = Tensor<float>::fromDict(d);
            (void)t;
        },
        std::runtime_error);
}

// -- Reverse declared conversions: tensor -> string (rank-1 codes) and tensor -> nested dict --

TEST(TensorReverseTest, ToBasicStringRank1) {
    Tensor<int32_t> t({3}, {72, 105, 33});
    EXPECT_EQ(tensorToBasicString<char>(t), std::string("Hi!"));
}

TEST(TensorReverseTest, ToBasicStringRequiresRank1) {
    Tensor<float> t({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    EXPECT_THROW(
        {
            const std::string s = tensorToBasicString<char>(t);
            (void)s;
        },
        std::runtime_error);
}

TEST(TensorReverseTest, ToDictNestedShape) {
    Tensor<float> t({2, 2}, {1.0F, 2.0F, 3.0F, 4.0F});
    const Dict d = tensorToDict(t);
    ASSERT_EQ(d.size(), 2U);
    const Tensor<float> back = Tensor<float>::fromDict(d);
    EXPECT_EQ(back.shape(), (std::vector<int64_t>{2, 2}));
    EXPECT_FLOAT_EQ(back(0, 1), 2.0F);
    EXPECT_FLOAT_EQ(back(1, 1), 4.0F);
}

// -- Device request: a malformed TRUST_TENSOR_DEVICE is an error, never a silently defaulted index --
TEST(TensorDeviceRequestTest, MalformedDeviceIsRejected) {
    const char* previous = std::getenv("TRUST_TENSOR_DEVICE");
    ::setenv("TRUST_TENSOR_DEVICE", "cuda:notanindex", 1);
    EXPECT_EQ(trust_tensor_create(TRUST_TENSOR_DTYPE_FLOAT32, nullptr, 0, nullptr, 0), nullptr);
    EXPECT_STRNE(trust_tensor_last_error(), "");
    ::setenv("TRUST_TENSOR_DEVICE", "bogus", 1);
    EXPECT_EQ(trust_tensor_create(TRUST_TENSOR_DTYPE_FLOAT32, nullptr, 0, nullptr, 0), nullptr);
    EXPECT_STRNE(trust_tensor_last_error(), "");
    if (previous != nullptr) {
        ::setenv("TRUST_TENSOR_DEVICE", previous, 1);
    } else {
        ::unsetenv("TRUST_TENSOR_DEVICE");
    }
}
