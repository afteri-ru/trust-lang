// src/runtime/providers/torch.cpp
// Provider plugin implementation over libtorch. Exposes the versioned plugin ABI table
// `trust_tensor_provider()` (see runtime/providers/tensor_provider.hpp); the runtime loader forwards the
// public front ABI (stdlib/core/tensor_runtime.hpp) to this table. The source is variant-
// agnostic (torch CPU/CUDA/ROCm share the C++ API); the torch variant is a BUILD parameter
// (which libtorch tree is linked), not a different source.
#include "runtime/providers/tensor_provider.hpp"

#include <torch/torch.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

struct TrustTensorOpaque {
    at::Tensor value;
};

namespace {

using trust::tensor::DeviceDesc;
using trust::tensor::DeviceKind;

// Last failure of the plugin C ABI (diagnostics; functions return nullptr/non-zero and the
// caller reads the reason via last_error()).
thread_local std::string g_last_error;

[[noreturn]] void fail(const char* what) {
    g_last_error = what;
    throw std::runtime_error(std::string("tensor: ") + what);
}

at::Tensor& tensor_of(TrustTensorHandle handle) {
    if (handle == nullptr) {
        fail("null tensor handle");
    }
    return handle->value;
}

const at::Tensor& tensor_of_const(TrustTensorHandle handle) {
    if (handle == nullptr) {
        fail("null tensor handle");
    }
    return handle->value;
}

at::ScalarType scalar_type(int32_t dtype) {
    switch (dtype) {
    case TRUST_TENSOR_DTYPE_BOOL:
        return at::kBool;
    case TRUST_TENSOR_DTYPE_INT8:
        return at::kChar;
    case TRUST_TENSOR_DTYPE_INT16:
        return at::kShort;
    case TRUST_TENSOR_DTYPE_INT32:
        return at::kInt;
    case TRUST_TENSOR_DTYPE_INT64:
        return at::kLong;
    case TRUST_TENSOR_DTYPE_FLOAT32:
        return at::kFloat;
    case TRUST_TENSOR_DTYPE_FLOAT64:
        return at::kDouble;
    default:
        fail("unknown dtype");
    }
}

int32_t dtype_of(at::ScalarType type) {
    switch (type) {
    case at::kBool:
        return TRUST_TENSOR_DTYPE_BOOL;
    case at::kChar:
        return TRUST_TENSOR_DTYPE_INT8;
    case at::kShort:
        return TRUST_TENSOR_DTYPE_INT16;
    case at::kInt:
        return TRUST_TENSOR_DTYPE_INT32;
    case at::kLong:
        return TRUST_TENSOR_DTYPE_INT64;
    case at::kFloat:
        return TRUST_TENSOR_DTYPE_FLOAT32;
    case at::kDouble:
        return TRUST_TENSOR_DTYPE_FLOAT64;
    default:
        fail("unsupported tensor dtype");
    }
}

// Maps the ALREADY-RESOLVED device descriptor to a concrete at::Device. The loader is the single
// owner of device resolution (`Auto` is resolved there from the chosen plugin's advertised
// devices), so the plugin never probes availability or falls back silently — a requested GPU that
// cannot be used is an error (the loader never sends an unresolved `Auto`).
at::Device resolve_device(DeviceDesc device) {
    switch (static_cast<DeviceKind>(device.kind)) {
    case DeviceKind::Cpu:
        return at::Device(at::kCPU);
    case DeviceKind::Cuda:
    case DeviceKind::Rocm: { // torch exposes ROCm through the same kCUDA device type
        const at::Device target(at::kCUDA, device.index);
        try {
            (void)at::empty({0}, at::TensorOptions().device(target));
        } catch (...) {
            fail("TRUST_TENSOR_DEVICE requests a GPU but it is unavailable (torch built without CUDA/ROCm?)");
        }
        return target;
    }
    case DeviceKind::Auto:
        break;
    }
    fail("unresolved device request (the loader must resolve Auto to a concrete device)");
}
/// 0-dim VIEW of one element (write-through for `set`). A single index on a non-1-D tensor means
/// the flat row-major offset: it is DECOMPOSED into a multi-index and walked with `select`, which
/// always returns a VIEW — even for a non-contiguous tensor. `reshape({-1})` would resolve to a
/// fresh COPY for a non-contiguous tensor and silently drop the write (no fallback: writes must
/// persist). Works on CPU and GPU alike: an element access is a single-element transfer.
at::Tensor element_view(const at::Tensor& t, const int64_t* indices, int64_t count) {
    const int64_t rank = static_cast<int64_t>(t.dim());
    std::vector<int64_t> coords;
    const int64_t* axes = indices;
    if (count == 1 && rank != 1) {
        int64_t idx = indices[0];
        const int64_t numel = t.numel();
        if (idx < 0) {
            idx += numel;
        }
        if (idx < 0 || idx >= numel) {
            fail("flat index out of range");
        }
        coords.resize(static_cast<std::size_t>(rank));
        for (int64_t axis = rank - 1; axis >= 0; --axis) {
            const int64_t dim = t.size(axis);
            coords[static_cast<std::size_t>(axis)] = idx % dim;
            idx /= dim;
        }
        axes = coords.data();
        count = rank;
    }
    if (count != rank) {
        fail("index count does not match tensor rank");
    }
    at::Tensor view = t;
    for (int64_t axis = 0; axis < rank; ++axis) {
        const int64_t dim = t.size(axis);
        int64_t idx = axes[axis];
        if (idx < 0) {
            idx += dim;
        }
        if (idx < 0 || idx >= dim) {
            fail("index out of range");
        }
        view = view.select(0, idx);
    }
    return view;
}

TrustTensorHandle wrap(at::Tensor value) {
    return new TrustTensorOpaque{std::move(value)};
}

template <typename Fn>
TrustTensorHandle binary_impl(TrustTensorHandle lhs, TrustTensorHandle rhs, Fn&& fn) {
    const at::Tensor& a = tensor_of_const(lhs);
    const at::Tensor& b = tensor_of_const(rhs);
    if (a.scalar_type() != b.scalar_type()) {
        fail("element types differ");
    }
    return wrap(fn(a, b));
}

at::Scalar scalar_from(const void* value, int32_t dtype) {
    switch (dtype) {
    case TRUST_TENSOR_DTYPE_BOOL:
        return at::Scalar(*static_cast<const bool*>(value));
    case TRUST_TENSOR_DTYPE_INT8:
        return at::Scalar(static_cast<int64_t>(*static_cast<const int8_t*>(value)));
    case TRUST_TENSOR_DTYPE_INT16:
        return at::Scalar(static_cast<int64_t>(*static_cast<const int16_t*>(value)));
    case TRUST_TENSOR_DTYPE_INT32:
        return at::Scalar(static_cast<int64_t>(*static_cast<const int32_t*>(value)));
    case TRUST_TENSOR_DTYPE_INT64:
        return at::Scalar(*static_cast<const int64_t*>(value));
    case TRUST_TENSOR_DTYPE_FLOAT32:
        return at::Scalar(*static_cast<const float*>(value));
    case TRUST_TENSOR_DTYPE_FLOAT64:
        return at::Scalar(*static_cast<const double*>(value));
    default:
        fail("unknown scalar dtype");
    }
}

template <typename Fn>
TrustTensorHandle scalar_impl(TrustTensorHandle lhs, const void* value, Fn&& fn) {
    const at::Tensor& a = tensor_of_const(lhs);
    const int32_t dtype = dtype_of(a.scalar_type());
    return wrap(fn(a, scalar_from(value, dtype)));
}

template <typename Fn>
TrustTensorHandle unary_impl(TrustTensorHandle handle, Fn&& fn) {
    try {
        return wrap(fn(tensor_of_const(handle)));
    } catch (...) {
        return nullptr;
    }
}

} // namespace
// Re-open the SAME anonymous namespace (one per TU) for the table functions.
namespace {

TrustTensorHandle create(int32_t dtype, const int64_t* dims, int64_t rank, const void* data, int64_t count, DeviceDesc device) {
    try {
        std::vector<int64_t> sizes(dims, dims + rank);
        const at::Device target = resolve_device(device);
        at::Tensor t = at::empty(sizes, at::TensorOptions().dtype(scalar_type(dtype)).device(target));
        if (data == nullptr) {
            t.zero_();
        } else if (count > 0) {
            if (count != t.numel()) {
                fail("data size does not match the shape");
            }
            if (target.is_cpu()) {
                std::memcpy(t.data_ptr(), data, static_cast<size_t>(t.nbytes()));
            } else {
                at::Tensor host = at::from_blob(const_cast<void*>(data), sizes, at::TensorOptions().dtype(scalar_type(dtype)));
                t.copy_(host);
            }
        }
        return wrap(std::move(t));
    } catch (...) {
        return nullptr;
    }
}

void destroy(TrustTensorHandle handle) {
    delete handle;
}

const char* last_error() {
    return g_last_error.c_str();
}

int32_t dtype_fn(TrustTensorHandle handle) {
    try {
        return dtype_of(tensor_of_const(handle).scalar_type());
    } catch (...) {
        return -1;
    }
}

int64_t rank_fn(TrustTensorHandle handle) {
    try {
        return static_cast<int64_t>(tensor_of_const(handle).dim());
    } catch (...) {
        return -1;
    }
}

int64_t numel_fn(TrustTensorHandle handle) {
    try {
        return tensor_of_const(handle).numel();
    } catch (...) {
        return -1;
    }
}

int shape_fn(TrustTensorHandle handle, int64_t* out) {
    try {
        const at::Tensor& t = tensor_of_const(handle);
        for (int64_t i = 0; i < static_cast<int64_t>(t.dim()); ++i) {
            out[i] = t.size(i);
        }
        return 0;
    } catch (...) {
        return 1;
    }
}

int get_fn(TrustTensorHandle handle, const int64_t* indices, int64_t count, void* out) {
    try {
        const at::Tensor& raw = tensor_of_const(handle);
        // Sparse (non-strided) storage: an element READ is materialized densely first.
        const at::Tensor dense = (raw.layout() == at::kStrided) ? raw : raw.to_dense();
        const size_t bytes = static_cast<size_t>(dense.element_size());
        const at::Tensor elem = element_view(dense, indices, count).to(at::kCPU).contiguous();
        std::memcpy(out, elem.const_data_ptr(), bytes);
        return 0;
    } catch (...) {
        return 1;
    }
}

int set_fn(TrustTensorHandle handle, const int64_t* indices, int64_t count, const void* value) {
    try {
        at::Tensor& t = tensor_of(handle);
        const size_t bytes = static_cast<size_t>(t.element_size());
        at::Tensor host = at::empty({}, t.options().device(at::kCPU)).contiguous();
        std::memcpy(host.data_ptr(), value, bytes);
        element_view(t, indices, count).copy_(host);
        return 0;
    } catch (...) {
        return 1;
    }
}
TrustTensorHandle add_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::add(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle sub_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::sub(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle mul_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::mul(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle div_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) {
            const at::ScalarType dtype = a.scalar_type();
            at::Tensor result = at::div(a, b);
            // Integer `/` in TrustLang keeps the tensor dtype (torch would promote to float).
            if (dtype != at::kFloat && dtype != at::kDouble && dtype != at::kHalf && dtype != at::kBFloat16) {
                result = result.to(dtype);
            }
            return result;
        });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle add_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::add(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle sub_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::sub(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle mul_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::mul(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle div_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) {
            at::Tensor result = at::div(a, v);
            const at::ScalarType dtype = a.scalar_type();
            if (dtype != at::kFloat && dtype != at::kDouble && dtype != at::kHalf && dtype != at::kBFloat16) {
                result = result.to(dtype);
            }
            return result;
        });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle eq_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::eq(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle ne_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::ne(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle lt_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::lt(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle le_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::le(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle gt_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::gt(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle ge_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::ge(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle eq_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::eq(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle ne_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::ne(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle lt_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::lt(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle le_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::le(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle gt_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::gt(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle ge_scalar_fn(TrustTensorHandle lhs, const void* value) {
    try {
        return scalar_impl(lhs, value, [](const at::Tensor& a, const at::Scalar& v) { return at::ge(a, v); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle logical_and_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::logical_and(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle logical_or_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::logical_or(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle neg_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::neg(t); });
}

TrustTensorHandle abs_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::abs(t); });
}

TrustTensorHandle exp_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::exp(t); });
}

TrustTensorHandle log_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::log(t); });
}

TrustTensorHandle sqrt_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::sqrt(t); });
}

TrustTensorHandle max_fn(TrustTensorHandle handle) {
    // Full reduction to a 0-dim tensor; keep the dtype (torch would return kLong for some inputs).
    return unary_impl(handle, [](const at::Tensor& t) { return at::max(t).to(t.scalar_type()); });
}

TrustTensorHandle min_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return at::min(t).to(t.scalar_type()); });
}

TrustTensorHandle mean_fn(TrustTensorHandle handle) {
    // torch mean promotes to float; TrustLang keeps the tensor dtype.
    return unary_impl(handle, [](const at::Tensor& t) { return at::mean(t).to(t.scalar_type()); });
}

TrustTensorHandle transpose_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return t.transpose(0, 1); });
}

TrustTensorHandle flatten_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return t.flatten(0, -1); });
}

TrustTensorHandle squeeze_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return t.squeeze(); });
}

TrustTensorHandle unsqueeze_fn(TrustTensorHandle handle, int64_t axis) {
    return unary_impl(handle, [axis](const at::Tensor& t) { return t.unsqueeze(axis); });
}

TrustTensorHandle to_sparse_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return t.to_sparse(); });
}

TrustTensorHandle to_dense_fn(TrustTensorHandle handle) {
    return unary_impl(handle, [](const at::Tensor& t) { return t.to_dense(); });
}

TrustTensorHandle select_fn(TrustTensorHandle handle, int64_t axis, int64_t index) {
    return unary_impl(handle, [axis, index](const at::Tensor& t) { return t.select(axis, index); });
}

TrustTensorHandle matmul_fn(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    try {
        return binary_impl(lhs, rhs, [](const at::Tensor& a, const at::Tensor& b) { return at::matmul(a, b); });
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle sum_fn(TrustTensorHandle handle) {
    try {
        const at::Tensor& t = tensor_of_const(handle);
        if (t.scalar_type() == at::kBool) {
            fail("sum is not defined for Bool tensors");
        }
        return wrap(at::sum(t).to(t.scalar_type()));
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle reshape_fn(TrustTensorHandle handle, const int64_t* dims, int64_t rank) {
    try {
        const at::Tensor& t = tensor_of_const(handle);
        std::vector<int64_t> sizes(dims, dims + rank);
        return wrap(t.reshape(sizes));
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle slice_fn(TrustTensorHandle handle, int64_t start, int64_t stop, int64_t step) {
    try {
        const at::Tensor& t = tensor_of_const(handle);
        if (t.dim() != 1) {
            fail("slice requires a one-dimensional tensor");
        }
        if (step <= 0) {
            fail("slice step must be positive");
        }
        const int64_t n = t.size(0);
        int64_t s = start < 0 ? start + n : start;
        int64_t e = stop < 0 ? stop + n : stop;
        // Полуоткрытый срез `[s, e)` (как срез Range/Array/строка): stop НЕ включается.
        if (s < 0 || e < 0 || s > n || e > n || s > e) {
            fail("slice bounds out of range");
        }
        return wrap(t.slice(0, s, e, step));
    } catch (...) {
        return nullptr;
    }
}
/// Torch-only native bridge used by `trust::TorchTensor` (runtime/torch/tensor.hpp). Not part of
/// the generated-code contract.
void* native_fn(TrustTensorHandle handle) {
    try {
        return &tensor_of(handle);
    } catch (...) {
        return nullptr;
    }
}

TrustTensorHandle from_native_fn(const void* at_tensor) {
    try {
        if (at_tensor == nullptr) {
            fail("null at::Tensor");
        }
        return wrap(*static_cast<const at::Tensor*>(at_tensor));
    } catch (...) {
        return nullptr;
    }
}

const trust::tensor::ProviderAbi kAbi = {
    &create,       &destroy,      &last_error,     &dtype_fn,      &rank_fn,       &numel_fn,      &shape_fn,       &get_fn,        &set_fn,
    &add_fn,       &sub_fn,       &mul_fn,         &div_fn,        &add_scalar_fn, &sub_scalar_fn, &mul_scalar_fn,  &div_scalar_fn, &eq_fn,
    &ne_fn,        &lt_fn,        &le_fn,          &gt_fn,         &ge_fn,         &eq_scalar_fn,  &ne_scalar_fn,   &lt_scalar_fn,  &le_scalar_fn,
    &gt_scalar_fn, &ge_scalar_fn, &logical_and_fn, &logical_or_fn, &neg_fn,        &abs_fn,        &exp_fn,         &log_fn,        &sqrt_fn,
    &max_fn,       &min_fn,       &mean_fn,        &transpose_fn,  &flatten_fn,    &squeeze_fn,    &unsqueeze_fn,   &to_sparse_fn,  &to_dense_fn,
    &select_fn,    &matmul_fn,    &sum_fn,         &reshape_fn,    &slice_fn,      &native_fn,     &from_native_fn,
};

} // namespace

extern "C" const trust::tensor::ProviderAbi* trust_tensor_provider() {
    return &kAbi;
}