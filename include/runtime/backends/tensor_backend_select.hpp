// include/runtime/backends/tensor_backend_select.hpp
// Pure (driver-free, I/O-free) selection core of the tensor backend loader: the discovered plugin
// set, the per-variant runtime facts and the provider/device ranking. Split out of
// src/runtime/tensor.cpp so the rules are unit-testable without a compute library or a driver.
//
// Fact ownership (R1): a plugin's runtime facts (vendor / device family / driver_min / runtime libtorch
// preload list) are looked up by `describe_backend` below in the SINGLE-OWNER in-code variant table
// `tensor_backend_variants.def` (also read by cmake/vendor_deps.cmake) — the table is the single
// source of truth. The file base name is only the lookup KEY (string identity); the facts are typed
// table fields and are never decoded from the text (type safety, R53). The device vocabulary is TYPED
// (`BackendFamily`); no device name text is parsed. The loader hardcodes no per-variant logic: it
// enumerates any `libtrust_tensor_torch_*` and rejects variants absent from the table.
#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace trust::tensor {

namespace {
/// C++17-совместимая замена `std::string_view::starts_with` (C++20).
inline bool startsWith(std::string_view s, std::string_view prefix) noexcept {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}
} // namespace

/// Single owner of the env-var name that points at the plugin/libtorch prefix (colon list). Used by
/// BOTH plugin discovery and the native-library preload, so the name exists in exactly one place.
inline constexpr const char* kTensorPathEnv = "TRUST_TENSOR_PATH";

/// Device family of a plugin/variant (TYPED device vocabulary, no text decoding). This ONE list is
/// the SINGLE SOURCE of every family fact — the enumerators, their display/request name, the vendor
/// and the native libtorch preload list are ALL generated from it, so the enum can never drift from
/// `family_name`/`family_facts`. Row: X(<name>, <name-text>, <vendor>, <native preload libs>).
/// `None` marks a plugin whose GPU family was dropped (its declared driver minimum is not met) — it
/// is then not a candidate and carries empty text/vendor/libs.
#define TRUST_TENSOR_BACKEND_FAMILIES(X)                                                               \
    X(None, "", "", "")                                                                                \
    X(Cpu, "cpu", "cpu", "libc10.so,libtorch_cpu.so,libtorch.so")                                      \
    X(Cuda, "cuda", "nvidia", "libc10.so,libtorch_cpu.so,libtorch.so,libc10_cuda.so,libtorch_cuda.so") \
    X(Rocm, "roc", "amd", "libc10.so,libtorch_cpu.so,libtorch.so,libc10_hip.so,libtorch_hip.so")

enum class BackendFamily {
#define TRUST_TENSOR_BACKEND_FAMILY_ENUMERATOR(name, text, vendor, libs) name,
    TRUST_TENSOR_BACKEND_FAMILIES(TRUST_TENSOR_BACKEND_FAMILY_ENUMERATOR)
#undef TRUST_TENSOR_BACKEND_FAMILY_ENUMERATOR
};

/// A plugin discovered next to the loader: one `libtrust_tensor_<variant>.so.<abi_major>`. The
/// variant and ABI come from the file name; the runtime facts are looked up in the single-owner
/// variant table by `describe_backend` (known BEFORE dlopen — two torch trees cannot coexist, so the
/// facts must be available without opening the library).
struct PluginDesc {
    std::string variant;                        ///< Variant (file base name minus the `libtrust_tensor_` prefix / suffix).
    std::string path;                           ///< Full path of the `.so.<abi_major>`.
    std::string vendor;                         ///< "cpu" | "nvidia" | "amd".
    BackendFamily family = BackendFamily::None; ///< Device family the plugin serves (TYPED device vocabulary).
    /// Minimum GPU driver version this plugin needs (0 = unconstrained): the CUDA driver version for
    /// a CUDA build, the HIP driver version for a ROCm build (see `with_driver_constraints`).
    int driver_min = 0;
    /// Native entry libraries to preload (RTLD_GLOBAL, dependencies-first) before dlopen, so the
    /// plugin's DT_NEEDED resolve against already-loaded SONAMEs from the resolved dir.
    std::string runtime_libs;
};

/// True when a plugin requires driver `driver_min` and it is satisfied by the present driver
/// `driver_version`. A `driver_min` of 0 means unconstrained; otherwise a present (`> 0`) and new
/// enough driver is required (an absent driver, `0`, never satisfies a positive requirement).
inline bool driver_compatible(int driver_min, int driver_version) {
    return driver_min == 0 || driver_version >= driver_min;
}

/// Drops the GPU family of every plugin whose declared driver minimum is not met by the present GPU
/// drivers (a plugin left with `BackendFamily::None` is simply not a candidate).
/// `cuda_version`/`hip_version` are the driver API versions (0 when the driver is absent). Runs
/// BEFORE ranking, so a GPU whose driver is too old degrades to the CPU plugin for `auto` instead of
/// failing.
inline std::vector<PluginDesc> with_driver_constraints(const std::vector<PluginDesc>& installed, int cuda_version, int hip_version) {
    std::vector<PluginDesc> out;
    out.reserve(installed.size());
    for (const PluginDesc& desc : installed) {
        PluginDesc constrained = desc;
        if (desc.family == BackendFamily::Cuda && !driver_compatible(desc.driver_min, cuda_version)) {
            constrained.family = BackendFamily::None;
        }
        if (desc.family == BackendFamily::Rocm && !driver_compatible(desc.driver_min, hip_version)) {
            constrained.family = BackendFamily::None;
        }
        out.push_back(std::move(constrained));
    }
    return out;
}

/// Ordered discovery directories: the loader directory, the executable directory, the standard
/// package location `<base>/../share/trust/tensor-backends` (so a plugin installed by a package
/// manager is found without any environment setup) and finally the colon-separated env override.
/// The current working directory is never included (uncontrolled search path). Empty and duplicate
/// entries are dropped.
inline std::vector<std::string> backend_search_dirs(const std::string& loader_dir, const std::string& exe_dir, const std::string& env_path) {
    std::vector<std::string> dirs;
    auto push = [&](const std::string& dir) {
        if (!dir.empty() && std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) {
            dirs.push_back(dir);
        }
    };
    push(loader_dir);
    push(exe_dir);
    if (!loader_dir.empty()) {
        push(loader_dir + "/../share/trust/tensor-backends");
    }
    if (!exe_dir.empty()) {
        push(exe_dir + "/../share/trust/tensor-backends");
    }
    std::size_t pos = 0;
    while (pos <= env_path.size()) {
        const std::size_t sep = env_path.find(':', pos);
        push(env_path.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos));
        if (sep == std::string::npos) {
            break;
        }
        pos = sep + 1;
    }
    return dirs;
}

/// A supported variant row, sourced from the single owner tensor_backend_variants.def.
struct VariantDesc {
    std::string_view suffix;
    BackendFamily family;
    int32_t driver_min;
};

/// Supported variants — generated from the X-macro table (single owner). The build system reads the
/// SAME `.def` for the provider set; its build-only coordinates (archive dir/link libs) live
/// in cmake/vendor_deps.cmake keyed by the same suffix and are validated against this list.
inline constexpr VariantDesc kTensorBackendVariants[] = {
#define TRUST_TENSOR_VARIANT(suffix, family, driver_min) {std::string_view{#suffix}, BackendFamily::family, static_cast<int32_t>(driver_min)},
#include "tensor_backend_variants.def"
#undef TRUST_TENSOR_VARIANT
};

/// Facts of a family — generated from the SAME single family list: its display/request name (the
/// `TRUST_TENSOR_BACKEND` provider key and diagnostics), its vendor and its native libtorch preload list.
struct FamilyFacts {
    const char* name;
    const char* vendor;
    const char* runtime_libs;
};

constexpr FamilyFacts family_facts(BackendFamily family) {
    switch (family) {
#define TRUST_TENSOR_BACKEND_FAMILY_FACTS_CASE(name, text, vendor, libs) \
    case BackendFamily::name:                                            \
        return {text, vendor, libs};
        TRUST_TENSOR_BACKEND_FAMILIES(TRUST_TENSOR_BACKEND_FAMILY_FACTS_CASE)
#undef TRUST_TENSOR_BACKEND_FAMILY_FACTS_CASE
    }
    return {"", "", ""};
}

/// Display / request name of a family.
constexpr const char* family_name(BackendFamily family) {
    return family_facts(family).name;
}

/// Runtime facts of the plugin variant `torch_<suffix>`, looked up in the single-owner table — the
/// facts are TYPED (family + driver minimum), never decoded from the name text. Returns false for a
/// variant that is not in the supported set (the plugin is then not a candidate).
inline bool describe_backend(std::string_view variant, PluginDesc& out) {
    constexpr std::string_view kTorchPrefix = "torch_";
    if (!startsWith(variant, kTorchPrefix)) {
        return false;
    }
    const std::string_view suffix = variant.substr(kTorchPrefix.size());
    for (const VariantDesc& row : kTensorBackendVariants) {
        if (row.suffix != suffix) {
            continue;
        }
        const FamilyFacts facts = family_facts(row.family);
        out.vendor = facts.vendor;
        out.family = row.family;
        out.driver_min = static_cast<int>(row.driver_min);
        out.runtime_libs = facts.runtime_libs;
        return true;
    }
    return false;
}

/// Ranks two plugins: a vendor-preferred one wins (when `vendor` is non-empty), then the higher
/// `driver_min` — i.e. the NEWER build of the same device family (its declared driver minimum is a
/// real capability order, not a name accident: cu134 > cu132). The variant name is only a final
/// deterministic tie-break (R42).
inline bool ranked_before(const PluginDesc& a, const PluginDesc& b, std::string_view vendor) {
    const bool a_pref = !vendor.empty() && std::string_view(a.vendor) == vendor;
    const bool b_pref = !vendor.empty() && std::string_view(b.vendor) == vendor;
    if (a_pref != b_pref) {
        return a_pref;
    }
    if (a.driver_min != b.driver_min) {
        return a.driver_min > b.driver_min;
    }
    return a.variant > b.variant;
}

/// Ordered candidates supporting ANY of the requested device families, most preferred first (the
/// device order is respected; within one family, `ranked_before`). CPU is passed last by the caller,
/// so a present GPU wins and CPU is the universal fallback. The loader tries them in order so a
/// plugin that cannot be loaded is skipped for the next candidate. Empty when no plugin supports any
/// requested family.
inline std::vector<const PluginDesc*> select_backend_candidates(const std::vector<PluginDesc>& installed, const std::vector<BackendFamily>& device_order,
                                                                std::string_view preferred_vendor) {
    std::vector<const PluginDesc*> out;
    for (const BackendFamily family : device_order) {
        std::vector<const PluginDesc*> group;
        for (const PluginDesc& desc : installed) {
            if (desc.family == family) {
                group.push_back(&desc);
            }
        }
        std::sort(group.begin(), group.end(), [preferred_vendor](const PluginDesc* a, const PluginDesc* b) { return ranked_before(*a, *b, preferred_vendor); });
        for (const PluginDesc* candidate : group) {
            if (std::find(out.begin(), out.end(), candidate) == out.end()) {
                out.push_back(candidate);
            }
        }
    }
    return out;
}

/// Selects the best plugin supporting ANY of the requested device families (the first candidate).
/// Returns nullptr when no plugin supports any listed family.
inline const PluginDesc* select_backend(const std::vector<PluginDesc>& installed, const std::vector<BackendFamily>& device_order,
                                        std::string_view preferred_vendor) {
    const std::vector<const PluginDesc*> candidates = select_backend_candidates(installed, device_order, preferred_vendor);
    return candidates.empty() ? nullptr : candidates.front();
}

/// Selects a plugin by exact variant name (the provider axis, `TRUST_TENSOR_BACKEND`). Returns
/// nullptr when not installed.
inline const PluginDesc* select_provider(const std::vector<PluginDesc>& installed, std::string_view variant) {
    for (const PluginDesc& desc : installed) {
        if (std::string_view(desc.variant) == variant) {
            return &desc;
        }
    }
    return nullptr;
}

} // namespace trust::tensor
