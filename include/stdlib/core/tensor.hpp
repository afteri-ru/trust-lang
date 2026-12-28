// stdlib/core/tensor.hpp - stable, self-contained tensor value type for the Trust runtime.
// Delivered by the standard library package `share/trust/stdlib.trust` as `include/stdlib/tensor.hpp`
// (module `tensor` of stdlib, loaded by `\std();`). The header intentionally exposes NO libtorch
// types: the tensor provider is an implementation detail of the always-built tensor runtime loader
// `libtrust_tensor.so` (see tensor_provider.hpp). The stdlib package declares the `trust_tensor` link
// artifact; the loader loads the libtorch-linked provider plugins at runtime.
// `trust::Tensor<Elem>` is the C++ representation of the Core TrustLang type `:Tensor`:
// the provider handle owns the storage, the element type is part of the Trust type system
// (dtype/shape checks are compile-time), and copy is cheap (shared handle).

#pragma once

#include "tensor_runtime.hpp"
// Provider-level interop: Dict -> Tensor conversion is expressed as a converting constructor
// (`trust::Tensor<float> m = dict;`, emitted by the compiler). Only the Dict/Any carrier is
// needed; element extraction uses the Any accessors from trust/any.hpp (pulled by dict.hpp).
#include "builtin/dict.hpp"
#include "builtin/range.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#if __cplusplus >= 202002L
#include <format>
#endif
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace trust {

namespace detail {

[[noreturn]] inline void tensor_fail(const char* what) {
    throw std::runtime_error(std::string("tensor: ") + what);
}

/// Отказ C ABI: текст причины берётся из последней ошибки коннектора (device неустановлен, dtype и
/// т.п.), иначе — `fallback`.
[[noreturn]] inline void tensor_provider_fail(const char* fallback) {
    const char* reason = trust_tensor_last_error();
    tensor_fail(reason != nullptr && *reason != '\0' ? reason : fallback);
}

inline int64_t tensor_numel(const std::vector<int64_t>& dims) {
    int64_t n = 1;
    for (const int64_t d : dims) {
        if (d < 0) {
            tensor_fail("negative dimension");
        }
        n *= d;
    }
    return n;
}

template <typename T>
struct TensorDtypeOf {
    static constexpr bool supported = false;
    static constexpr int32_t value = -1;
};
template <>
struct TensorDtypeOf<bool> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_BOOL;
};
template <>
struct TensorDtypeOf<int8_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT8;
};
template <>
struct TensorDtypeOf<int16_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT16;
};
template <>
struct TensorDtypeOf<int32_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT32;
};
template <>
struct TensorDtypeOf<int64_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT64;
};
template <>
struct TensorDtypeOf<float> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_FLOAT32;
};
template <>
struct TensorDtypeOf<double> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_FLOAT64;
};
// Символьные семейства как элемент тензора: код символа хранится в знаковом целом
// соответствующей ширины (для байтового символа — байт, для wide/32 — кодовая позиция).
// `:Char`->int8, `:Char8`->int8, `:Char16`->int16, `:Char32`/`:WChar`->int32.
template <>
struct TensorDtypeOf<char> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT8;
};
template <>
struct TensorDtypeOf<char8_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT8;
};
template <>
struct TensorDtypeOf<char16_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT16;
};
template <>
struct TensorDtypeOf<char32_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = TRUST_TENSOR_DTYPE_INT32;
};
template <>
struct TensorDtypeOf<wchar_t> {
    static constexpr bool supported = true;
    static constexpr int32_t value = (sizeof(wchar_t) == 2) ? TRUST_TENSOR_DTYPE_INT16 : TRUST_TENSOR_DTYPE_INT32;
};

template <typename T>
inline constexpr int32_t tensor_dtype_v = TensorDtypeOf<std::remove_cv_t<T>>::value;

/// Shape + row-major data produced by the string / Dict initializers before a provider handle exists.
template <typename Elem>
struct TensorShapeData {
    std::vector<int64_t> shape;
    std::vector<Elem> data;
};

/// Converts one Dict element (Any) to the tensor element type. Kind is decoded from the Any tag;
/// an out-of-range integer or a non-numeric value is an error (no silent fallback).
template <typename Elem>
Elem dictElementTo(const ::trust::Any& value) {
    if constexpr (std::is_same_v<Elem, bool>) {
        return ::trust::detail::typedToInt64(value) != 0;
    } else if constexpr (std::is_floating_point_v<Elem>) {
        return static_cast<Elem>(::trust::detail::typedToDouble(value));
    } else {
        const int64_t raw = ::trust::detail::typedToInt64(value);
        if (raw < static_cast<int64_t>(std::numeric_limits<Elem>::min()) || raw > static_cast<int64_t>(std::numeric_limits<Elem>::max())) {
            tensor_fail("tensor from dict: element is out of range for the element type");
        }
        return static_cast<Elem>(raw);
    }
}

/// True when an Any value carries a nested ::trust::Dict (stored in the Any std::any branch).
inline bool holdsDict(const ::trust::Any& value) {
    const std::any* payload = std::get_if<std::any>(&value.storage);
    return payload != nullptr && payload->type() == typeid(::trust::Dict);
}

/// Flattens a heterogeneous Dict into (shape, row-major data): nested dicts give the shape,
/// leaf values are converted to Elem, names are ignored and element order is preserved.
template <typename Elem>
void flattenDictTensor(const ::trust::Dict& dict, std::vector<Elem>& out, std::vector<int64_t>& shape) {
    bool sawDict = false;
    bool sawLeaf = false;
    for (const auto& item : dict) {
        if (holdsDict(item.second)) {
            sawDict = true;
        } else {
            sawLeaf = true;
        }
    }
    if (sawDict && sawLeaf) {
        tensor_fail("tensor from dict: mixes nested dicts and scalar values");
    }
    if (!sawDict) {
        for (const auto& item : dict) {
            out.push_back(dictElementTo<Elem>(item.second));
        }
        shape.push_back(static_cast<int64_t>(dict.size()));
        return;
    }
    std::optional<std::vector<int64_t>> nestedShape;
    for (const auto& item : dict) {
        std::vector<int64_t> child;
        flattenDictTensor<Elem>(item.second.getAs<::trust::Dict>(), out, child);
        if (!nestedShape) {
            nestedShape = child;
        } else if (*nestedShape != child) {
            tensor_fail("tensor from dict: nested dicts are not rectangular");
        }
    }
    shape.push_back(static_cast<int64_t>(dict.size()));
    if (nestedShape) {
        shape.insert(shape.end(), nestedShape->begin(), nestedShape->end());
    }
}

template <typename Elem>
TensorShapeData<Elem> tensorFromDict(const ::trust::Dict& dict) {
    TensorShapeData<Elem> result;
    flattenDictTensor<Elem>(dict, result.data, result.shape);
    return result;
}

/// Symbols of a string as tensor elements (row-major): each element is the code of one character.
/// A string is just a sequence of symbols, so `:Tensor(str)` is the rank-1 tensor of its codes;
/// the compiler reshapes it to the declared dimensions when the target shape is static.
/// Byte strings (`char`/`char8_t`) yield their byte value (via unsigned to avoid sign wrap);
/// wider strings yield the code unit value (code point for 32-bit/wchar_t).
template <typename Elem, typename CharT>
TensorShapeData<Elem> tensorFromStringSymbols(std::basic_string_view<CharT> text) {
    TensorShapeData<Elem> result;
    result.data.reserve(text.size());
    for (const CharT symbol : text) {
        if constexpr (sizeof(CharT) == 1) {
            result.data.push_back(static_cast<Elem>(static_cast<unsigned char>(symbol)));
        } else {
            result.data.push_back(static_cast<Elem>(symbol));
        }
    }
    result.shape.push_back(static_cast<int64_t>(result.data.size()));
    return result;
}

} // namespace detail

/**
 * @brief Type-erased owner of a provider tensor.
 *
 * dtype/rank/shape are queried from the provider; `Tensor<Elem>` supplies the compile-time
 * element type.
 */
class TensorHandle {
  public:
    TensorHandle() = default;

    explicit TensorHandle(TrustTensorHandle handle)
    : m_storage(handle, &TensorHandle::destroy) {}

    [[nodiscard]] TrustTensorHandle get() const noexcept { return m_storage.get(); }
    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(m_storage); }

    [[nodiscard]] int32_t dtype() const {
        if (!m_storage) {
            detail::tensor_fail("dtype of an empty handle");
        }
        return trust_tensor_dtype(m_storage.get());
    }

    [[nodiscard]] int64_t rank() const {
        if (!m_storage) {
            detail::tensor_fail("rank of an empty handle");
        }
        return trust_tensor_rank(m_storage.get());
    }

    [[nodiscard]] int64_t numel() const {
        if (!m_storage) {
            detail::tensor_fail("numel of an empty handle");
        }
        return trust_tensor_numel(m_storage.get());
    }

    [[nodiscard]] std::vector<int64_t> shape() const {
        if (!m_storage) {
            detail::tensor_fail("shape of an empty handle");
        }
        const int64_t r = trust_tensor_rank(m_storage.get());
        std::vector<int64_t> out(static_cast<size_t>(r));
        if (r > 0 && trust_tensor_shape(m_storage.get(), out.data()) != 0) {
            detail::tensor_fail("provider failed to read the shape");
        }
        return out;
    }

    void reset() noexcept { m_storage.reset(); }

    friend void swap(TensorHandle& a, TensorHandle& b) noexcept { a.m_storage.swap(b.m_storage); }

  private:
    static void destroy(TrustTensorOpaque* p) noexcept {
        if (p != nullptr) {
            trust_tensor_destroy(p);
        }
    }

    std::shared_ptr<TrustTensorOpaque> m_storage;
};

/**
 * @brief Reference to one element of a tensor (read/write proxy).
 *
 * Required because the element lives inside the plugin and C++ needs a reference-like
 * object for `t[i] = value` / `value = t[i]`.
 */
template <typename Elem>
class TensorElementRef {
  public:
    TensorElementRef(TensorHandle handle, std::vector<int64_t> indices)
    : m_handle(std::move(handle))
    , m_indices(std::move(indices)) {}

    operator Elem() const { // NOLINT(google-explicit-constructor): element read
        Elem value{};
        if (trust_tensor_get(m_handle.get(), m_indices.data(), static_cast<int64_t>(m_indices.size()), &value) != 0) {
            detail::tensor_fail("index out of range");
        }
        return value;
    }

    TensorElementRef& operator=(Elem value) {
        if (trust_tensor_set(m_handle.get(), m_indices.data(), static_cast<int64_t>(m_indices.size()), &value) != 0) {
            detail::tensor_fail("index out of range");
        }
        return *this;
    }

    TensorElementRef& operator=(const TensorElementRef& other) { return *this = static_cast<Elem>(other); }

  private:
    TensorHandle m_handle;
    std::vector<int64_t> m_indices;
};

/**
 * @brief Dense tensor value with a compile-time element type.
 *
 * Shape is a runtime property (checked by the compiler when it is statically known).
 * Copies share the provider storage, matching tensor value semantics.
 */
template <typename Elem>
class Tensor {
    static_assert(detail::TensorDtypeOf<Elem>::supported, "trust::Tensor<Elem>: unsupported element type");

  public:
    using value_type = Elem;

    Tensor() = default;

    explicit Tensor(TensorHandle handle)
    : m_handle(std::move(handle)) {
        if (!m_handle) {
            detail::tensor_fail("null handle");
        }
        if (m_handle.dtype() != detail::tensor_dtype_v<Elem>) {
            detail::tensor_fail("handle dtype does not match the element type");
        }
    }

    /// Creates a tensor from a shape and row-major data (`product(shape) == data.size()`).
    Tensor(std::initializer_list<int64_t> shape, std::initializer_list<Elem> data)
    : Tensor(make_handle(shape, data.begin(), static_cast<int64_t>(data.size()))) {}

    Tensor(std::initializer_list<int64_t> shape, const std::vector<Elem>& data)
    : Tensor(make_handle(shape, data.data(), static_cast<int64_t>(data.size()))) {}

    /// Zero-initialized tensor of the given shape.
    explicit Tensor(std::initializer_list<int64_t> shape)
    : Tensor(make_handle(shape, nullptr, 0)) {}

    /// Language-level conversions declared for a tensor target: `fromString` (a string is a sequence
    /// of symbols, so the tensor is their codes) and `fromDict` (nested dicts give the shape, leaf
    /// values convert to Elem). The compiler validates these conversions and emits the matching
    /// named call; malformed or out-of-range input is an error (no silent fallback).
    static Tensor fromString(std::string_view text) { return Tensor(make_handle_from_string(text)); }
    static Tensor fromString(std::wstring_view text) { return Tensor(make_handle_from_string(text)); }
    static Tensor fromString(std::u8string_view text) { return Tensor(make_handle_from_string(text)); }
    static Tensor fromString(std::u16string_view text) { return Tensor(make_handle_from_string(text)); }
    static Tensor fromString(std::u32string_view text) { return Tensor(make_handle_from_string(text)); }
    static Tensor fromDict(const ::trust::Dict& dict) { return Tensor(make_handle_from_dict(dict)); }

    /// A range yields a rank-1 tensor of its elements (like `arange`); for a static target shape
    /// the compiler emits `.reshape(...)`. Range element type S may differ from Elem (narrowing to
    /// the declared dtype is explicit in the target type). Malformed input is an error.
    template <typename S>
    static Tensor fromRange(const trust::Range<S>& r) {
        detail::TensorShapeData<Elem> parsed;
        const std::size_t n = r.count();
        parsed.data.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            if constexpr (std::is_arithmetic_v<S>) {
                parsed.data.push_back(static_cast<Elem>(r.at(i)));
            } else {
                static_assert(std::is_same_v<S, Rational> || std::is_same_v<S, BigInteger>, "trust::Tensor::fromRange: unsupported range element type");
                parsed.data.push_back(static_cast<Elem>(r.at(i).GetAsNumber()));
            }
        }
        parsed.shape.push_back(static_cast<int64_t>(parsed.data.size()));
        return Tensor(make_handle_data(parsed.shape, parsed.data));
    }

    [[nodiscard]] bool valid() const noexcept { return static_cast<bool>(m_handle); }
    [[nodiscard]] explicit operator bool() const noexcept { return valid(); }
    [[nodiscard]] bool empty() const { return numel() == 0; }

    [[nodiscard]] int32_t dtype() const { return m_handle.dtype(); }
    [[nodiscard]] int64_t rank() const { return m_handle.rank(); }
    [[nodiscard]] int64_t size() const { return m_handle.numel(); }
    [[nodiscard]] int64_t numel() const { return m_handle.numel(); }
    [[nodiscard]] std::vector<int64_t> shape() const { return m_handle.shape(); }
    [[nodiscard]] const TensorHandle& handle() const noexcept { return m_handle; }

    /// Single-index element access (rank-1 tensors; flat order for other ranks).
    TensorElementRef<Elem> operator[](int64_t index) { return TensorElementRef<Elem>(m_handle, {index}); }
    [[nodiscard]] Elem operator[](int64_t index) const { return TensorElementRef<Elem>(m_handle, {index}); }

    /// Multi-index element access `t(i, j, ...)`; negative indices are supported.
    template <typename... Idx, std::enable_if_t<(sizeof...(Idx) > 0 && (std::is_integral_v<std::remove_cv_t<std::remove_reference_t<Idx>>> && ...)), int> = 0>
    TensorElementRef<Elem> operator()(Idx... idx) {
        return TensorElementRef<Elem>(m_handle, {static_cast<int64_t>(idx)...});
    }

    /// Bounds-checked alias of operator() (used by the Trust method `at`).
    template <typename... Idx, std::enable_if_t<(sizeof...(Idx) > 0 && (std::is_integral_v<std::remove_cv_t<std::remove_reference_t<Idx>>> && ...)), int> = 0>
    TensorElementRef<Elem> at(Idx... idx) {
        return TensorElementRef<Elem>(m_handle, {static_cast<int64_t>(idx)...});
    }

    template <typename... Idx, std::enable_if_t<(sizeof...(Idx) > 0 && (std::is_integral_v<std::remove_cv_t<std::remove_reference_t<Idx>>> && ...)), int> = 0>
    [[nodiscard]] Elem at(Idx... idx) const {
        return TensorElementRef<Elem>(m_handle, {static_cast<int64_t>(idx)...});
    }

    template <typename... Idx, std::enable_if_t<(sizeof...(Idx) > 0 && (std::is_integral_v<std::remove_cv_t<std::remove_reference_t<Idx>>> && ...)), int> = 0>
    [[nodiscard]] Elem operator()(Idx... idx) const {
        return TensorElementRef<Elem>(m_handle, {static_cast<int64_t>(idx)...});
    }

    /// The only element of a 1-element tensor.
    [[nodiscard]] Elem item() const {
        if (numel() != 1) {
            detail::tensor_fail("item() requires exactly one element");
        }
        return static_cast<Elem>(TensorElementRef<Elem>(m_handle, {0}));
    }

    [[nodiscard]] Tensor sum() const {
        const TrustTensorHandle h = trust_tensor_sum(m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("sum failed");
        }
        return Tensor(TensorHandle(h));
    }

    // Element-wise unary operations (same dtype/shape).
    [[nodiscard]] Tensor neg() const { return unary(trust_tensor_neg); }
    [[nodiscard]] Tensor abs() const { return unary(trust_tensor_abs); }
    [[nodiscard]] Tensor exp() const { return unary(trust_tensor_exp); }
    [[nodiscard]] Tensor log() const { return unary(trust_tensor_log); }
    [[nodiscard]] Tensor sqrt() const { return unary(trust_tensor_sqrt); }

    // Full reductions to a 0-dim tensor of the same dtype.
    [[nodiscard]] Tensor max() const { return unary(trust_tensor_max); }
    [[nodiscard]] Tensor min() const { return unary(trust_tensor_min); }
    [[nodiscard]] Tensor mean() const { return unary(trust_tensor_mean); }

    // Shape transforms (same dtype).
    [[nodiscard]] Tensor transpose() const { return unary(trust_tensor_transpose); }
    [[nodiscard]] Tensor flatten() const { return unary(trust_tensor_flatten); }
    [[nodiscard]] Tensor squeeze() const { return unary(trust_tensor_squeeze); }
    [[nodiscard]] Tensor unsqueeze(int64_t axis) const {
        if (!m_handle) {
            detail::tensor_fail("unsqueeze on an empty tensor");
        }
        const TrustTensorHandle h = trust_tensor_unsqueeze(m_handle.get(), axis);
        if (h == nullptr) {
            detail::tensor_fail("unsqueeze failed");
        }
        return Tensor(TensorHandle(h));
    }

    // Storage layout conversion dense <-> sparse (COO). The element type and shape are unchanged;
    // the TrustLang type identity (dense vs sparse variant) is tracked by the compiler.
    [[nodiscard]] Tensor toSparse() const { return unary(trust_tensor_to_sparse); }
    [[nodiscard]] Tensor toDense() const { return unary(trust_tensor_to_dense); }

    /// Drops `axis` (basic-indexing step) at `index`; used by extended index expressions.
    [[nodiscard]] Tensor select(int64_t axis, int64_t index) const {
        if (!m_handle) {
            detail::tensor_fail("select on an empty tensor");
        }
        const TrustTensorHandle h = trust_tensor_select(m_handle.get(), axis, index);
        if (h == nullptr) {
            detail::tensor_fail("select failed");
        }
        return Tensor(TensorHandle(h));
    }

    [[nodiscard]] Tensor reshape(std::initializer_list<int64_t> shape) const {
        std::vector<int64_t> dims(shape);
        return reshape_impl(dims.data(), static_cast<int64_t>(dims.size()));
    }

    /// Variadic form used by generated code: `t.reshape(2, 3)`.
    template <typename... Dims,
              std::enable_if_t<(sizeof...(Dims) > 0 && (std::is_integral_v<std::remove_cv_t<std::remove_reference_t<Dims>>> && ...)), int> = 0>
    [[nodiscard]] Tensor reshape(Dims... dims) const {
        const std::array<int64_t, sizeof...(Dims)> shape{static_cast<int64_t>(dims)...};
        return reshape_impl(shape.data(), static_cast<int64_t>(shape.size()));
    }

    [[nodiscard]] Tensor matmul(const Tensor& other) const {
        const TrustTensorHandle h = trust_tensor_matmul(m_handle.get(), other.m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("matmul failed");
        }
        return Tensor(TensorHandle(h));
    }

    /// 1-D half-open slice `[start, stop)` (used by `t[a..b..step]`).
    [[nodiscard]] Tensor slice(int64_t start, int64_t stop, int64_t step = 1) const {
        const TrustTensorHandle h = trust_tensor_slice(m_handle.get(), start, stop, step);
        if (h == nullptr) {
            detail::tensor_fail("slice failed");
        }
        return Tensor(TensorHandle(h));
    }

    [[nodiscard]] Tensor operator+(const Tensor& other) const { return binary(other, trust_tensor_add); }
    [[nodiscard]] Tensor operator-(const Tensor& other) const { return binary(other, trust_tensor_sub); }
    [[nodiscard]] Tensor operator*(const Tensor& other) const { return binary(other, trust_tensor_mul); }
    [[nodiscard]] Tensor operator/(const Tensor& other) const { return binary(other, trust_tensor_div); }

    [[nodiscard]] Tensor operator+(Elem value) const { return scalar(value, trust_tensor_add_scalar); }
    [[nodiscard]] Tensor operator-(Elem value) const { return scalar(value, trust_tensor_sub_scalar); }
    [[nodiscard]] Tensor operator*(Elem value) const { return scalar(value, trust_tensor_mul_scalar); }
    [[nodiscard]] Tensor operator/(Elem value) const { return scalar(value, trust_tensor_div_scalar); }

    friend Tensor operator+(Elem value, const Tensor& t) { return t + value; }
    friend Tensor operator-(Elem value, const Tensor& t) { return t.scalar_reversed(value, trust_tensor_sub); }
    friend Tensor operator*(Elem value, const Tensor& t) { return t * value; }
    friend Tensor operator/(Elem value, const Tensor& t) { return t.scalar_reversed(value, trust_tensor_div); }

    // Element-wise comparisons: the result is a Bool tensor (no shortcut to a scalar Bool). Shapes are
    // broadcast-compatible (checked statically by the compiler when known; enforced by the provider at
    // runtime otherwise). `value op t` is expressed through the mirrored member operator.
    [[nodiscard]] Tensor<bool> operator==(const Tensor& other) const { return compare(other, trust_tensor_eq); }
    [[nodiscard]] Tensor<bool> operator!=(const Tensor& other) const { return compare(other, trust_tensor_ne); }
    [[nodiscard]] Tensor<bool> operator<(const Tensor& other) const { return compare(other, trust_tensor_lt); }
    [[nodiscard]] Tensor<bool> operator<=(const Tensor& other) const { return compare(other, trust_tensor_le); }
    [[nodiscard]] Tensor<bool> operator>(const Tensor& other) const { return compare(other, trust_tensor_gt); }
    [[nodiscard]] Tensor<bool> operator>=(const Tensor& other) const { return compare(other, trust_tensor_ge); }

    [[nodiscard]] Tensor<bool> operator==(Elem value) const { return compare_scalar(value, trust_tensor_eq_scalar); }
    [[nodiscard]] Tensor<bool> operator!=(Elem value) const { return compare_scalar(value, trust_tensor_ne_scalar); }
    [[nodiscard]] Tensor<bool> operator<(Elem value) const { return compare_scalar(value, trust_tensor_lt_scalar); }
    [[nodiscard]] Tensor<bool> operator<=(Elem value) const { return compare_scalar(value, trust_tensor_le_scalar); }
    [[nodiscard]] Tensor<bool> operator>(Elem value) const { return compare_scalar(value, trust_tensor_gt_scalar); }
    [[nodiscard]] Tensor<bool> operator>=(Elem value) const { return compare_scalar(value, trust_tensor_ge_scalar); }

    friend Tensor<bool> operator==(Elem value, const Tensor& t) { return t == value; }
    friend Tensor<bool> operator!=(Elem value, const Tensor& t) { return t != value; }
    friend Tensor<bool> operator<(Elem value, const Tensor& t) { return t > value; }
    friend Tensor<bool> operator<=(Elem value, const Tensor& t) { return t >= value; }
    friend Tensor<bool> operator>(Elem value, const Tensor& t) { return t < value; }
    friend Tensor<bool> operator>=(Elem value, const Tensor& t) { return t <= value; }

    // Element-wise logical operations (Bool tensors). Result is a Bool tensor.
    [[nodiscard]] Tensor<bool> operator&&(const Tensor& other) const { return logical(other, trust_tensor_logical_and); }
    [[nodiscard]] Tensor<bool> operator||(const Tensor& other) const { return logical(other, trust_tensor_logical_or); }

  private:
    using BinaryFn = TrustTensorHandle (*)(TrustTensorHandle, TrustTensorHandle);
    using ScalarFn = TrustTensorHandle (*)(TrustTensorHandle, const void*);
    using UnaryFn = TrustTensorHandle (*)(TrustTensorHandle);

    static TensorHandle make_handle(std::initializer_list<int64_t> shape, const Elem* data, int64_t count) {
        std::vector<int64_t> dims(shape);
        const int64_t expected = detail::tensor_numel(dims);
        if (count != 0 && count != expected) {
            detail::tensor_fail("initializer size does not match the shape");
        }
        const TrustTensorHandle h = trust_tensor_create(detail::tensor_dtype_v<Elem>, dims.data(), static_cast<int64_t>(dims.size()), data, expected);
        if (h == nullptr) {
            detail::tensor_provider_fail("provider failed to create a tensor");
        }
        return TensorHandle(h);
    }

    /// Builds a provider handle from a fully materialized shape + row-major data (string/Dict init).
    static TensorHandle make_handle_data(const std::vector<int64_t>& dims, const std::vector<Elem>& data) {
        const int64_t expected = detail::tensor_numel(dims);
        if (static_cast<int64_t>(data.size()) != expected) {
            detail::tensor_fail("initializer size does not match the shape");
        }
        const TrustTensorHandle h = trust_tensor_create(detail::tensor_dtype_v<Elem>, dims.data(), static_cast<int64_t>(dims.size()), data.data(), expected);
        if (h == nullptr) {
            detail::tensor_provider_fail("provider failed to create a tensor");
        }
        return TensorHandle(h);
    }

    template <typename CharT>
    static TensorHandle make_handle_from_string(std::basic_string_view<CharT> text) {
        const detail::TensorShapeData<Elem> parsed = detail::tensorFromStringSymbols<Elem>(text);
        return make_handle_data(parsed.shape, parsed.data);
    }

    static TensorHandle make_handle_from_dict(const ::trust::Dict& dict) {
        const detail::TensorShapeData<Elem> parsed = detail::tensorFromDict<Elem>(dict);
        return make_handle_data(parsed.shape, parsed.data);
    }

    Tensor reshape_impl(const int64_t* dims, int64_t rank) const {
        std::vector<int64_t> shape(dims, dims + rank);
        if (detail::tensor_numel(shape) != numel()) {
            detail::tensor_fail("reshape changes the number of elements");
        }
        const TrustTensorHandle h = trust_tensor_reshape(m_handle.get(), dims, rank);
        if (h == nullptr) {
            detail::tensor_fail("reshape failed");
        }
        return Tensor(TensorHandle(h));
    }

    Tensor binary(const Tensor& other, BinaryFn fn) const {
        if (!m_handle || !other.m_handle) {
            detail::tensor_fail("operation on an empty tensor");
        }
        if (m_handle.dtype() != other.m_handle.dtype()) {
            detail::tensor_fail("element types differ");
        }
        const TrustTensorHandle h = fn(m_handle.get(), other.m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("element-wise operation failed");
        }
        return Tensor(TensorHandle(h));
    }

    /// `value op t`: materialize `value` as a 1-element tensor and reuse the binary op.
    Tensor scalar_reversed(Elem value, BinaryFn fn) const {
        const Tensor tmp({1}, {value});
        const TrustTensorHandle h = fn(tmp.m_handle.get(), m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("scalar operation failed");
        }
        return Tensor(TensorHandle(h));
    }

    Tensor scalar(Elem value, ScalarFn fn) const {
        if (!m_handle) {
            detail::tensor_fail("operation on an empty tensor");
        }
        const TrustTensorHandle h = fn(m_handle.get(), &value);
        if (h == nullptr) {
            detail::tensor_fail("scalar operation failed");
        }
        return Tensor(TensorHandle(h));
    }

    /// Element-wise unary operation / shape transform; the result is the same element type.
    Tensor unary(UnaryFn fn) const {
        if (!m_handle) {
            detail::tensor_fail("operation on an empty tensor");
        }
        const TrustTensorHandle h = fn(m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("element-wise operation failed");
        }
        return Tensor(TensorHandle(h));
    }

    /// Element-wise comparison; the result is a Bool tensor (inputs share a dtype — compiler checked).
    Tensor<bool> compare(const Tensor& other, BinaryFn fn) const {
        if (!m_handle || !other.m_handle) {
            detail::tensor_fail("comparison on an empty tensor");
        }
        if (m_handle.dtype() != other.m_handle.dtype()) {
            detail::tensor_fail("element types differ");
        }
        const TrustTensorHandle h = fn(m_handle.get(), other.m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("element-wise comparison failed");
        }
        return Tensor<bool>(TensorHandle(h));
    }

    /// Element-wise comparison against a scalar; the result is a Bool tensor.
    Tensor<bool> compare_scalar(Elem value, ScalarFn fn) const {
        if (!m_handle) {
            detail::tensor_fail("comparison on an empty tensor");
        }
        const TrustTensorHandle h = fn(m_handle.get(), &value);
        if (h == nullptr) {
            detail::tensor_fail("scalar comparison failed");
        }
        return Tensor<bool>(TensorHandle(h));
    }

    /// Element-wise logical operation on Bool tensors; the result is a Bool tensor.
    Tensor<bool> logical(const Tensor& other, BinaryFn fn) const {
        static_assert(std::is_same_v<Elem, bool>, "logical operations require Bool tensor elements");
        if (!m_handle || !other.m_handle) {
            detail::tensor_fail("logical operation on an empty tensor");
        }
        const TrustTensorHandle h = fn(m_handle.get(), other.m_handle.get());
        if (h == nullptr) {
            detail::tensor_fail("element-wise logical operation failed");
        }
        return Tensor<bool>(TensorHandle(h));
    }

    TensorHandle m_handle;
};

namespace detail {

/// Значение элемента тензора как `Any` (носитель словаря): bool/float сохраняют свой вид, целые и
/// символьные коды — как int64 (код символа хранится в знаковом целом).
template <typename Elem>
::trust::Any tensorElementAny(const Elem& value) {
    if constexpr (std::is_same_v<Elem, bool>) {
        return ::trust::Any(value);
    } else if constexpr (std::is_floating_point_v<Elem>) {
        return ::trust::Any(static_cast<double>(value));
    } else {
        return ::trust::Any(static_cast<int64_t>(value));
    }
}

template <typename Elem>
void tensorDictLevel(const Tensor<Elem>& t, const std::vector<int64_t>& shape, std::size_t dim, int64_t& flat, ::trust::Dict& out) {
    const int64_t count = shape[dim];
    if (dim + 1 == shape.size()) {
        for (int64_t i = 0; i < count; ++i) {
            out.push_back("", tensorElementAny<Elem>(t[flat++]));
        }
        return;
    }
    for (int64_t i = 0; i < count; ++i) {
        ::trust::Dict child;
        tensorDictLevel(t, shape, dim + 1, flat, child);
        out.push_back("", ::trust::Any(child));
    }
}

} // namespace detail

/// Объявленная конверсия Tensor → строка: rank-1 тензор кодов символов в строку семейства `CharT`.
/// Каждый элемент трактуется как код одной кодовой единицы строки-цели; не rank-1 — ошибка.
template <typename CharT, typename Elem>
std::basic_string<CharT> tensorToBasicString(const Tensor<Elem>& t) {
    if (t.rank() != 1) {
        detail::tensor_fail("tensor to string requires a one-dimensional tensor");
    }
    std::basic_string<CharT> out;
    const int64_t n = t.numel();
    out.reserve(static_cast<std::size_t>(n));
    for (int64_t i = 0; i < n; ++i) {
        out.push_back(static_cast<CharT>(static_cast<long long>(t[i])));
    }
    return out;
}

/// Объявленная конверсия Tensor → Dict: форма тензора задаёт вложенность словарей (row-major),
/// листья — значения элементов. 0-мерный тензор даёт одноэлементный словарь.
template <typename Elem>
::trust::Dict tensorToDict(const Tensor<Elem>& t) {
    ::trust::Dict out;
    const std::vector<int64_t> shape = t.shape();
    if (shape.empty()) {
        out.push_back("", detail::tensorElementAny<Elem>(t[0]));
        return out;
    }
    int64_t flat = 0;
    detail::tensorDictLevel(t, shape, 0, flat, out);
    return out;
}

/**
 * @brief Human-readable rendering of a tensor: `tensor(shape=[d0, d1, …], data=[e0, e1, …])`.
 *
 * Row-major flat data plus the shape. Used by the std::formatter specialization below so a whole
 * tensor can be printed with @print / std::format.
 */
/// Элемент — символьное семейство: печатается КОД (а не сам символ), как в спецификации
/// (`[...]:Char` → числовые коды), иначе `char` выводился бы буквой.
template <typename Elem>
inline constexpr bool tensor_element_is_char_v = std::is_same_v<Elem, char> || std::is_same_v<Elem, char8_t> || std::is_same_v<Elem, char16_t> ||
                                                 std::is_same_v<Elem, char32_t> || std::is_same_v<Elem, wchar_t>;

template <typename Elem>
std::string tensorToString(const Tensor<Elem>& t) {
    std::string out = "tensor(shape=[";
    const std::vector<int64_t> shape = t.shape();
    for (std::size_t i = 0; i < shape.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += std::to_string(shape[i]);
    }
    out += "], data=[";
    const int64_t n = t.size();
    for (int64_t i = 0; i < n; ++i) {
        if (i != 0) {
            out += ", ";
        }
        if constexpr (tensor_element_is_char_v<Elem>) {
            out += std::to_string(static_cast<long long>(t[i]));
        } else {
            out += std::format("{}", t[i]);
        }
    }
    out += "])";
    return out;
}

} // namespace trust

// std::formatter specialization for trust::Tensor: console output of a whole tensor. Lives in the
// provider header (a formatter is not expressible in TrustLang), mirroring Dict/Range formatters.
// `std::format` — C++20.
#if __cplusplus >= 202002L
namespace std {

template <typename Elem>
struct formatter<::trust::Tensor<Elem>> : formatter<string> {
    template <typename FormatContext>
    auto format(const ::trust::Tensor<Elem>& t, FormatContext& ctx) const {
        return formatter<string>::format(::trust::tensorToString(t), ctx);
    }
};

} // namespace std
#endif // __cplusplus >= 202002L
