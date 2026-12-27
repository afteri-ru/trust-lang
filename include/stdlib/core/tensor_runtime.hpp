// stdlib/core/tensor_runtime.hpp - C ABI of the tensor RUNTIME library (front contract).
// Delivered by the standard library package `share/trust/stdlib.trust` (include/stdlib/tensor_runtime.hpp)
// and is the ONLY
// contract between generated programs and the tensor runtime library `libtrust_tensor.so`.
// Generated code never sees libtorch types; `trust::Tensor<Elem>` calls these functions and the
// runtime library forwards them to a provider plugin (libtrust-tensor-torch-*.so), which is the
// implementation detail. The plugin ABI (loader <-> plugin) lives in runtime/providers/tensor_provider.hpp.
// Error contract: functions returning a handle return nullptr on failure; functions returning
// int return 0 on success and non-zero on failure. `trust::Tensor<Elem>` converts failures into
// `std::runtime_error` (no silent fallback).

#pragma once

#include <cstdint>

extern "C" {

/// Element dtype of a tensor. The numeric values are ABI-stable.
enum TrustTensorDtype : int32_t {
    TRUST_TENSOR_DTYPE_BOOL = 0,
    TRUST_TENSOR_DTYPE_INT8 = 1,
    TRUST_TENSOR_DTYPE_INT16 = 2,
    TRUST_TENSOR_DTYPE_INT32 = 3,
    TRUST_TENSOR_DTYPE_INT64 = 4,
    TRUST_TENSOR_DTYPE_FLOAT32 = 5,
    TRUST_TENSOR_DTYPE_FLOAT64 = 6,
};

/// Opaque tensor storage (owned by the provider plugin).
struct TrustTensorOpaque;
using TrustTensorHandle = TrustTensorOpaque*;

/// Creates a dense tensor of the declared shape on the device chosen by the runtime policy
/// (`TRUST_TENSOR_DEVICE`). `data` may be null when `count == 0` (zero-initialized tensor).
TrustTensorHandle trust_tensor_create(int32_t dtype, const int64_t* dims, int64_t rank, const void* data, int64_t count);

/// Destroys a tensor handle (nullptr is allowed).
void trust_tensor_destroy(TrustTensorHandle handle);

/// Text of the last C ABI failure (thread-local); empty when there was none. Read by the caller
/// after a nullptr handle / non-zero result to obtain the concrete reason.
const char* trust_tensor_last_error(void);

/// Human-readable, space-separated list of the installed provider provider VARIANT names (the values
/// accepted by `TRUST_TENSOR_PROVIDER` / `--trust:tensor-provider=`), for `--trust:help`. Enumerates
/// plugins without loading one; empty string when none are installed. The returned pointer is valid
/// until the next call (thread-local).
const char* trust_tensor_providers(void);

int32_t trust_tensor_dtype(TrustTensorHandle handle);
int64_t trust_tensor_rank(TrustTensorHandle handle);
int64_t trust_tensor_numel(TrustTensorHandle handle);

/// Writes `rank` dimensions into `out`.
int trust_tensor_shape(TrustTensorHandle handle, int64_t* out);

/// Reads/writes one element. Negative indices are normalized as `index + dim`.
int trust_tensor_get(TrustTensorHandle handle, const int64_t* indices, int64_t count, void* out);
int trust_tensor_set(TrustTensorHandle handle, const int64_t* indices, int64_t count, const void* value);

/// Element-wise binary operations (same dtype and broadcast-compatible shapes).
TrustTensorHandle trust_tensor_add(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_sub(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_mul(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_div(TrustTensorHandle lhs, TrustTensorHandle rhs);

/// Element-wise operation with a scalar of the tensor dtype.
TrustTensorHandle trust_tensor_add_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_sub_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_mul_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_div_scalar(TrustTensorHandle lhs, const void* value);

/// Element-wise comparisons (broadcast-compatible shapes) returning a Bool tensor.
TrustTensorHandle trust_tensor_eq(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_ne(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_lt(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_le(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_gt(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_ge(TrustTensorHandle lhs, TrustTensorHandle rhs);

/// Element-wise comparison with a scalar of the tensor dtype (result is a Bool tensor).
TrustTensorHandle trust_tensor_eq_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_ne_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_lt_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_le_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_gt_scalar(TrustTensorHandle lhs, const void* value);
TrustTensorHandle trust_tensor_ge_scalar(TrustTensorHandle lhs, const void* value);

/// Element-wise logical operations (Bool tensors, broadcast-compatible) returning a Bool tensor.
TrustTensorHandle trust_tensor_logical_and(TrustTensorHandle lhs, TrustTensorHandle rhs);
TrustTensorHandle trust_tensor_logical_or(TrustTensorHandle lhs, TrustTensorHandle rhs);

/// Element-wise unary operations (same dtype/shape).
TrustTensorHandle trust_tensor_neg(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_abs(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_exp(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_log(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_sqrt(TrustTensorHandle handle);

/// Full reductions to a 0-dim tensor of the same dtype.
TrustTensorHandle trust_tensor_max(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_min(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_mean(TrustTensorHandle handle);

/// Shape transforms (same dtype). `transpose` requires a 2-D tensor.
TrustTensorHandle trust_tensor_transpose(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_flatten(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_squeeze(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_unsqueeze(TrustTensorHandle handle, int64_t axis);

/// Storage layout conversion between dense (strided) and sparse (COO); same dtype/shape.
TrustTensorHandle trust_tensor_to_sparse(TrustTensorHandle handle);
TrustTensorHandle trust_tensor_to_dense(TrustTensorHandle handle);

/// Selects (drops) `axis` at `index` — the basic-indexing step used by extended index expressions.
TrustTensorHandle trust_tensor_select(TrustTensorHandle handle, int64_t axis, int64_t index);

/// Matrix multiplication.
TrustTensorHandle trust_tensor_matmul(TrustTensorHandle lhs, TrustTensorHandle rhs);

/// Sum of all elements (0-dim tensor of the same dtype).
TrustTensorHandle trust_tensor_sum(TrustTensorHandle handle);

/// Returns a view with a new shape (same data).
TrustTensorHandle trust_tensor_reshape(TrustTensorHandle handle, const int64_t* dims, int64_t rank);

/// 1-D half-open slice `t[start..stop..step]` (stop excluded; negative bounds are normalized; step > 0).
TrustTensorHandle trust_tensor_slice(TrustTensorHandle handle, int64_t start, int64_t stop, int64_t step);

} // extern "C"