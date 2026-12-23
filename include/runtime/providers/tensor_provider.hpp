// include/runtime/providers/tensor_provider.hpp
// Versioned C ABI contract of a tensor BACKEND PLUGIN (loader <-> plugin).
// A plugin implements this function table over its own compute library and exports the single
// symbol `trust_tensor_provider()`. The runtime loader (libtrust_tensor.so.<series>, its SONAME is
// the toolchain release series) discovers plugins by enumerating
// `libtrust-tensor-torch-<variant>-<series>.so` next to itself (the NAME carries the series) and
// looks each plugin's runtime facts (vendor/family/driver_min/runtime libtorch preload list) up in
// the SINGLE-OWNER variant table (`describe_provider` + tensor_provider_variants.def), then calls
// through the table.
//
// Fact ownership ([fact.owner]): the plugin file name carries the toolchain release series
// (TRUST_VERSION_MAJOR, unified numbering — see cmake/version.cmake). The interface LAYOUT is
// validated at load time by the struct layout fingerprint (ProviderAbi::struct_size): a plugin built
// against a different table layout is rejected regardless of the file name. The plugin VARIANT is the
// file base name (the lookup KEY); its runtime facts come from the SINGLE-OWNER variant table
// (tensor_provider_variants.def) as typed fields, never decoded from the name. The shared types
// (TrustTensorDtype, TrustTensorOpaque/TrustTensorHandle) are owned by the front ABI header
// `stdlib/core/tensor_runtime.hpp`; this header reuses them (no second declaration).

#pragma once

#include "stdlib/core/tensor_runtime.hpp"
#include "trust/version.h"

#include <cstdint>

namespace trust::tensor {

/// Device the caller requests. `Auto` means "prefer a GPU, fall back to CPU": the concrete
/// availability probe needs the compute library, so it stays inside the plugin (the loader only
/// parses the request string). `Rocm` maps to the AMD runtime on a ROCm build.
enum class DeviceKind : int32_t {
    Cpu = 0,
    Cuda = 1,
    Rocm = 2,
    Auto = 3,
};

struct DeviceDesc {
    int32_t kind;  ///< DeviceKind value.
    int32_t index; ///< Device ordinal (0 when unspecified).
};

/// Function table a provider plugin implements. The file name carries the toolchain release series
/// (the loader enumerates only plugins of the current series); the interface LAYOUT is validated at
/// load time by `struct_size` (the loader rejects a table whose size differs from the host's).
struct ProviderAbi {
    TrustTensorHandle (*create)(int32_t dtype, const int64_t* dims, int64_t rank, const void* data, int64_t count, DeviceDesc device);
    void (*destroy)(TrustTensorHandle handle);
    /// Text of the last failure (thread-local, per plugin); empty when there was none.
    const char* (*last_error)();

    int32_t (*dtype)(TrustTensorHandle handle);
    int64_t (*rank)(TrustTensorHandle handle);
    int64_t (*numel)(TrustTensorHandle handle);
    int (*shape)(TrustTensorHandle handle, int64_t* out);
    int (*get)(TrustTensorHandle handle, const int64_t* indices, int64_t count, void* out);
    int (*set)(TrustTensorHandle handle, const int64_t* indices, int64_t count, const void* value);

    TrustTensorHandle (*add)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*sub)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*mul)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*div)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*add_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*sub_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*mul_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*div_scalar)(TrustTensorHandle lhs, const void* value);

    TrustTensorHandle (*eq)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*ne)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*lt)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*le)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*gt)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*ge)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*eq_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*ne_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*lt_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*le_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*gt_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*ge_scalar)(TrustTensorHandle lhs, const void* value);
    TrustTensorHandle (*logical_and)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*logical_or)(TrustTensorHandle lhs, TrustTensorHandle rhs);

    /// Element-wise unary operations (same dtype/shape).
    TrustTensorHandle (*neg)(TrustTensorHandle handle);
    TrustTensorHandle (*abs)(TrustTensorHandle handle);
    TrustTensorHandle (*exp)(TrustTensorHandle handle);
    TrustTensorHandle (*log)(TrustTensorHandle handle);
    TrustTensorHandle (*sqrt)(TrustTensorHandle handle);
    /// Full reductions to a 0-dim tensor of the same dtype.
    TrustTensorHandle (*max)(TrustTensorHandle handle);
    TrustTensorHandle (*min)(TrustTensorHandle handle);
    TrustTensorHandle (*mean)(TrustTensorHandle handle);
    /// Shape transforms (same dtype).
    TrustTensorHandle (*transpose)(TrustTensorHandle handle);
    TrustTensorHandle (*flatten)(TrustTensorHandle handle);
    TrustTensorHandle (*squeeze)(TrustTensorHandle handle);
    TrustTensorHandle (*unsqueeze)(TrustTensorHandle handle, int64_t axis);
    /// Storage layout conversion dense <-> sparse (COO); same dtype/shape.
    TrustTensorHandle (*to_sparse)(TrustTensorHandle handle);
    TrustTensorHandle (*to_dense)(TrustTensorHandle handle);
    TrustTensorHandle (*select)(TrustTensorHandle handle, int64_t axis, int64_t index);

    TrustTensorHandle (*matmul)(TrustTensorHandle lhs, TrustTensorHandle rhs);
    TrustTensorHandle (*sum)(TrustTensorHandle handle);
    TrustTensorHandle (*reshape)(TrustTensorHandle handle, const int64_t* dims, int64_t rank);
    TrustTensorHandle (*slice)(TrustTensorHandle handle, int64_t start, int64_t stop, int64_t step);

    /// Optional native bridge (torch-only). Null when the provider has no native handle type.
    void* (*native)(TrustTensorHandle handle);
    TrustTensorHandle (*from_native)(const void* native);

    /// Layout fingerprint (Vulkan/N-API style): the plugin leaves this at its own
    /// `sizeof(ProviderAbi)`; a plugin built against a different table layout reports a different
    /// size and the loader rejects it. Layout-only — carries no second version number (unified
    /// numbering: the file name already carries the toolchain release series).
    std::uint32_t struct_size = sizeof(ProviderAbi);
};

} // namespace trust::tensor

extern "C" {
/// Single entry point of a provider plugin. The loader resolves it with `dlsym` after `dlopen`.
const trust::tensor::ProviderAbi* trust_tensor_provider();
}