// src/runtime/tensor.cpp
// Tensor runtime library (front layer). Implements the public front C ABI (stdlib/core/
// tensor_runtime.hpp) by forwarding to a swappable provider plugin loaded at runtime with
// dlopen/dlsym. Contains NO torch: the compute library lives entirely in the plugins.
// Provider selection + device policy live here (TRUST_TENSOR_PROVIDER / TRUST_TENSOR_DEVICE).
// Discovery is DATA-DRIVEN: the loader enumerates `libtrust-tensor-torch-*-<series>.so` next to itself
// and looks each plugin's variant up in the SINGLE-OWNER in-code table of supported variants
// (`describe_provider`, tensor_provider_variants.def) — the variant name is the key, its facts are
// typed table fields (never decoded from the text). The file NAME carries the toolchain release series
// (`<series>` = TRUST_VERSION_MAJOR, unified numbering — cmake/version.cmake): only plugins of the
// current series are enumerated. The interface layout is additionally validated at load time by
// ProviderAbi::struct_size.
#include "stdlib/core/tensor_runtime.hpp"

#include "runtime/providers/tensor_provider.hpp"
#include "runtime/providers/tensor_provider_select.hpp"
#include "utils/dynamic_library.hpp"

#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace {

using trust::tensor::DeviceDesc;
using trust::tensor::DeviceKind;
using trust::tensor::PluginDesc;
using trust::tensor::ProviderAbi;
using trust::tensor::ProviderFamily;

constexpr char kPluginPrefix[] = "libtrust-tensor-torch-";

/// Parsed device request from TRUST_TENSOR_DEVICE. The loader is the SINGLE owner of device
/// resolution: `Auto` is resolved to a concrete kind from the chosen plugin's advertised devices,
/// and the plugin receives only a concrete DeviceDesc (it never re-probes).
struct DeviceRequest {
    DeviceKind kind = DeviceKind::Auto;
    int32_t index = 0;
};

std::atomic<void*> g_plugin_handle{nullptr};
std::atomic<const ProviderAbi*> g_abi{nullptr};
/// Concrete device resolved together with the loaded plugin (written before g_abi is published via
/// its release store, so a reader that acquire-loads a non-null g_abi observes this value).
DeviceDesc g_device{static_cast<int32_t>(DeviceKind::Cpu), 0};
thread_local std::string t_last_error;
std::mutex g_mutex;

/// Acquire-load of the loaded provider table (nullptr until ensure_provider succeeds).
const ProviderAbi* abi() noexcept {
    return g_abi.load(std::memory_order_acquire);
}

/// Candidate directories for plugin discovery. dladdr works when the loader is a shared
/// library; when it is compiled into an executable (unit tests) its symbols may be absent from
/// the dynamic symbol table, so the executable directory and env path are also tried. Provider plugins
/// are installed NEXT TO the executables (the same directory as the backend plugins — no separate
/// provider subdirectory), so the executable directory is the package location.
/// `TRUST_TENSOR_PATH` (colon list) is the SAME env used to locate the plugin's native libraries
/// (libtorch), so one variable points at the plugin/libtorch prefix. cwd is deliberately NOT searched
/// (uncontrolled search path: a plugin dropped in cwd must not be loaded).
std::vector<std::string> candidate_dirs() {
    std::string loader_dir;
    Dl_info info;
    if (dladdr(reinterpret_cast<void*>(&trust_tensor_last_error), &info) != 0 && info.dli_fname != nullptr) {
        const std::string path(info.dli_fname);
        const std::size_t slash = path.find_last_of('/');
        loader_dir = slash == std::string::npos ? std::string(".") : path.substr(0, slash);
    }
    std::string exe_dir;
    {
        char buffer[4096];
        const ssize_t len = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
        if (len > 0) {
            buffer[len] = '\0';
            const std::string exe(buffer);
            const std::size_t slash = exe.find_last_of('/');
            exe_dir = slash == std::string::npos ? std::string(".") : exe.substr(0, slash);
        }
    }
    const char* env = std::getenv(trust::tensor::kTensorPathEnv);
    return trust::tensor::provider_search_dirs(loader_dir, exe_dir, env != nullptr ? env : "");
}

/// Parses TRUST_TENSOR_DEVICE into a device REQUEST (the default is `Auto`; the concrete device is
/// fixed by the loader when it selects a plugin). Returns false on a malformed spec — an index is
/// never silently defaulted to 0.
bool parse_device_request(DeviceRequest& out) {
    out.kind = DeviceKind::Auto;
    out.index = 0;
    const char* raw = std::getenv("TRUST_TENSOR_DEVICE");
    if (raw == nullptr || *raw == '\0' || std::strcmp(raw, "auto") == 0) {
        return true;
    }
    if (std::strcmp(raw, "cpu") == 0) {
        out.kind = DeviceKind::Cpu;
        return true;
    }
    const std::string_view spec(raw);
    auto parse = [&](std::string_view prefix, DeviceKind kind) -> bool {
        if (spec.size() < prefix.size() || spec.substr(0, prefix.size()) != prefix) {
            return false;
        }
        if (spec.size() > prefix.size() && spec[prefix.size()] != ':') {
            return false;
        }
        out.kind = kind;
        if (spec.size() > prefix.size()) {
            const std::string_view digits = spec.substr(prefix.size() + 1);
            if (digits.empty() || digits.find_first_not_of("0123456789") != std::string_view::npos) {
                return false;
            }
            out.index = static_cast<int32_t>(std::atoi(std::string(digits).c_str()));
        }
        return true;
    };
    if (parse("cuda", DeviceKind::Cuda)) {
        return true;
    }
    if (parse("roc", DeviceKind::Rocm)) {
        return true;
    }
    t_last_error = "unknown TRUST_TENSOR_DEVICE (expected cpu | auto | cuda[:index] | roc[:index])";
    return false;
}

/// Enumerates installed plugins across the candidate directories; a variant absent from the
/// supported-variant table is not a candidate (see describe_provider).
std::vector<PluginDesc> discover_plugins() {
    std::vector<PluginDesc> out;
    const std::string suffix = std::string("-") + std::to_string(TRUST_VERSION_MAJOR) + ".so";
    for (const std::string& dir : candidate_dirs()) {
        DIR* handle = ::opendir(dir.c_str());
        if (handle == nullptr) {
            continue;
        }
        while (struct dirent* entry = ::readdir(handle)) {
            const std::string name(entry->d_name);
            const std::size_t prefix_len = sizeof(kPluginPrefix) - 1;
            if (name.size() <= prefix_len + suffix.size()) {
                continue;
            }
            if (name.compare(0, prefix_len, kPluginPrefix) != 0) {
                continue;
            }
            if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
                continue;
            }
            // Base name carries the variant with hyphens (libtrust-tensor-torch-<variant>-<abi>.so);
            // the supported-variant table key is `torch_<variant>`.
            const std::string middle = name.substr(prefix_len, name.size() - prefix_len - suffix.size());
            const std::string variant = "torch_" + middle;
            bool known = false;
            for (const PluginDesc& existing : out) {
                if (existing.variant == variant) {
                    known = true;
                    break;
                }
            }
            if (known) {
                continue;
            }
            PluginDesc desc;
            if (!trust::tensor::describe_provider(variant, desc)) { // not in the supported variant table -> not a candidate
                continue;
            }
            desc.variant = variant;
            desc.path = dir + "/" + name;
            out.push_back(std::move(desc));
        }
        ::closedir(handle);
    }
    return out;
}

/// Result of probing a GPU driver through its own runtime API only (never loads a compute
/// framework). `version` is the driver API version (0 when the driver is absent); `present` is true
/// when the driver reports at least one usable device (an optional init call precedes the count).
struct DriverProbe {
    int version = 0;
    bool present = false;
};

DriverProbe probe_driver(const char* const* libraries, const char* version_symbol, const char* count_symbol, const char* init_symbol) {
    DriverProbe probe;
    for (const char* const* name = libraries; *name != nullptr; ++name) {
        trust::utils::DynamicLibrary handle;
        if (!handle.open(*name, RTLD_LAZY | RTLD_LOCAL)) {
            continue;
        }
        if (probe.version == 0) {
            auto version_fn = handle.symbol<int (*)(int*)>(version_symbol);
            if (version_fn != nullptr) {
                int version = 0;
                if (version_fn(&version) == 0) {
                    probe.version = version;
                }
            }
        }
        if (!probe.present) {
            auto count_fn = handle.symbol<int (*)(int*)>(count_symbol);
            if (count_fn != nullptr) {
                bool ready = true;
                if (init_symbol != nullptr) {
                    auto init_fn = handle.symbol<int (*)(unsigned)>(init_symbol);
                    ready = init_fn != nullptr && init_fn(0) == 0;
                }
                if (ready) {
                    int devices = 0;
                    probe.present = count_fn(&devices) == 0 && devices > 0;
                }
            }
        }
        if (probe.version != 0 || probe.present) {
            return probe;
        }
    }
    return probe;
}

/// Probes the CUDA driver (driver API only — never loads torch).
DriverProbe cuda_driver() {
    static const char* const libraries[] = {"libcuda.so.1", "libcuda.so", nullptr};
    return probe_driver(libraries, "cuDriverGetVersion", "cuDeviceGetCount", "cuInit");
}

/// Probes the ROCm/HIP driver (HIP runtime only — never loads torch).
DriverProbe rocm_driver() {
    static const char* const libraries[] = {"libamdhip64.so", "libamdhip64.so.6", "libamdhip64.so.5", nullptr};
    return probe_driver(libraries, "hipDriverGetVersion", "hipGetDeviceCount", nullptr);
}

/// Selects the ordered PLUGIN candidates for the request. The PROVIDER axis (TRUST_TENSOR_PROVIDER =
/// exact variant) wins when set; otherwise the DEVICE axis selects plugins that advertise the device
/// — the two axes are orthogonal. For `auto` a present GPU (probed via the driver, never by "first
/// openable") is preferred and CPU is the universal fallback, so one program runs on any hardware
/// with a matching plugin installed. A GPU token whose declared driver minimum is not met by the
/// present driver is dropped, so `auto` degrades to CPU instead of failing. Returns false when
/// nothing compatible is installed (fail-closed; strict cuda/roc never silently fall back to CPU).
/// The caller tries the candidates in order.
bool choose_providers(const std::vector<PluginDesc>& installed, DeviceKind asked, std::vector<PluginDesc>& out) {
    const char* env = std::getenv("TRUST_TENSOR_PROVIDER");
    if (env != nullptr && *env != '\0' && std::strcmp(env, "auto") != 0) {
        const PluginDesc* provider = trust::tensor::select_provider(installed, env);
        if (provider == nullptr) {
            return false;
        }
        out.push_back(*provider);
        return true;
    }
    const DriverProbe cuda = cuda_driver();
    const DriverProbe rocm = rocm_driver();
    std::vector<ProviderFamily> device_order;
    std::string vendor;
    switch (asked) {
    case DeviceKind::Cuda:
        device_order = {ProviderFamily::Cuda};
        vendor = "nvidia";
        break;
    case DeviceKind::Rocm:
        device_order = {ProviderFamily::Rocm};
        vendor = "amd";
        break;
    case DeviceKind::Auto:
        // Prefer a present GPU; CPU is the universal fallback (missing GPU-vendor plugin must not
        // turn an `auto` run into a failure).
        if (cuda.present) {
            device_order = {ProviderFamily::Cuda, ProviderFamily::Rocm, ProviderFamily::Cpu};
            vendor = "nvidia";
        } else if (rocm.present) {
            device_order = {ProviderFamily::Rocm, ProviderFamily::Cuda, ProviderFamily::Cpu};
            vendor = "amd";
        } else {
            device_order = {ProviderFamily::Cpu};
            vendor.clear();
        }
        break;
    case DeviceKind::Cpu:
    default:
        device_order = {ProviderFamily::Cpu};
        vendor = "cpu";
        break;
    }
    const std::vector<PluginDesc> compatible = trust::tensor::with_driver_constraints(installed, cuda.version, rocm.version);
    for (const PluginDesc* candidate : trust::tensor::select_provider_candidates(compatible, device_order, vendor)) {
        out.push_back(*candidate);
    }
    return !out.empty();
}

std::string installed_summary(const std::vector<PluginDesc>& installed) {
    if (installed.empty()) {
        return "none installed";
    }
    std::string list;
    for (const PluginDesc& desc : installed) {
        if (!list.empty()) {
            list += ", ";
        }
        list += desc.variant + "(" + desc.vendor + ", " + trust::tensor::family_name(desc.family) + ")";
    }
    return list;
}

using ProviderGetter = const ProviderAbi* (*)();

/// Directory part of a path ("" -> ".").
std::string dir_name(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

/// Splits a comma list into non-empty tokens (library names are exact, no trimming).
std::vector<std::string> split_commas(const std::string& list) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= list.size()) {
        const std::size_t sep = list.find(',', pos);
        const std::string token = list.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos);
        if (!token.empty()) {
            out.push_back(token);
        }
        if (sep == std::string::npos) {
            break;
        }
        pos = sep + 1;
    }
    return out;
}

/// Runtime search dirs for a plugin's native libraries: the shared `kTensorPathEnv` var (colon list)
/// plus standard locations relative to the plugin. The loader knows NO library/provider names — they
/// all come from the plugin's facts (variant table). cwd is never searched (uncontrolled search path).
std::vector<std::string> runtime_search_dirs(const PluginDesc& desc) {
    std::vector<std::string> dirs;
    auto push = [&](std::string dir) {
        if (!dir.empty() && std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) {
            dirs.push_back(std::move(dir));
        }
    };
    if (const char* env = std::getenv(trust::tensor::kTensorPathEnv); env != nullptr) {
        const std::string_view sv(env);
        std::size_t pos = 0;
        while (pos <= sv.size()) {
            const std::size_t sep = sv.find(':', pos);
            push(std::string(sv.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos)));
            if (sep == std::string::npos) {
                break;
            }
            pos = sep + 1;
        }
    }
    const std::string plugin_dir = dir_name(desc.path);
    push(plugin_dir);
    push(plugin_dir + "/lib");
    push(plugin_dir + "/../lib");
    return dirs;
}

/// Preloads the plugin's runtime libraries (RTLD_GLOBAL) from the first search dir that
/// resolves them ALL, keeping them loaded so the plugin's DT_NEEDED bind to the loaded SONAMEs.
/// Needed because RUNPATH cannot read the env and glibc caches LD_LIBRARY_PATH at process start.
/// Best-effort: a false result does not by itself reject the plugin (a build-tree RUNPATH may still
/// work); dlopen below remains authoritative.
bool preload_runtime_libs(const PluginDesc& desc) {
    if (desc.runtime_libs.empty()) {
        return true;
    }
    const std::vector<std::string> libs = split_commas(desc.runtime_libs);
    for (const std::string& dir : runtime_search_dirs(desc)) {
        std::vector<trust::utils::DynamicLibrary> opened;
        bool ok = true;
        for (const std::string& lib : libs) {
            trust::utils::DynamicLibrary library;
            if (!library.open((dir + "/" + lib).c_str(), RTLD_NOW | RTLD_GLOBAL)) {
                ok = false;
                break;
            }
            opened.push_back(std::move(library));
        }
        if (ok) {
            for (trust::utils::DynamicLibrary& library : opened) {
                (void)library.release(); // preloaded runtime libs stay loaded for the plugin's DT_NEEDED
            }
            return true;
        }
    }
    return false;
}

/// The device kind a plugin serves (a GPU plugin advertises exactly one GPU family; the CPU plugin
/// advertises `Cpu`). `None` (driver-dropped) resolves to CPU so the loader still maps a concrete kind.
DeviceKind device_kind_of(const PluginDesc& desc) {
    switch (desc.family) {
    case ProviderFamily::Cuda:
        return DeviceKind::Cuda;
    case ProviderFamily::Rocm:
        return DeviceKind::Rocm;
    case ProviderFamily::Cpu:
    case ProviderFamily::None:
        break;
    }
    return DeviceKind::Cpu;
}

/// Loads (once) the provider plugin chosen for the requested device. The candidates are tried in
/// ranking order: a plugin that cannot be loaded (dlopen failure, missing entry point, null ABI
/// table) is skipped for the next, so one broken install does not sink an otherwise usable one.
bool ensure_provider(const DeviceRequest& req) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (abi() != nullptr) {
        return true;
    }
    const std::vector<PluginDesc> installed = discover_plugins();
    std::vector<PluginDesc> candidates;
    if (!choose_providers(installed, req.kind, candidates)) {
        const char* device = std::getenv("TRUST_TENSOR_DEVICE");
        t_last_error = "no compatible tensor provider for device '" + std::string(device != nullptr ? device : "auto") +
                       "' (installed: " + installed_summary(installed) +
                       "); install a provider package (tensor-torch-cu132 / tensor-torch-rocm100 / tensor-torch-cpu) or set TRUST_TENSOR_PROVIDER";
        return false;
    }
    std::string failures;
    for (const PluginDesc& chosen : candidates) {
        (void)preload_runtime_libs(chosen); // best-effort: satisfy the plugin's DT_NEEDED from the resolved libtorch dir
        trust::utils::DynamicLibrary library;
        if (!library.open(chosen.path.c_str(), RTLD_NOW | RTLD_LOCAL)) {
            failures += "\n  " + chosen.path + ": " + trust::utils::DynamicLibrary::lastError();
            continue;
        }
        auto getter = library.symbol<ProviderGetter>("trust_tensor_provider");
        if (getter == nullptr) {
            failures += "\n  " + chosen.path + ": exports no trust_tensor_provider()";
            continue;
        }
        const ProviderAbi* table = getter();
        if (table == nullptr) {
            failures += "\n  " + chosen.path + ": returned a null ABI table";
            continue;
        }
        if (table->struct_size != sizeof(ProviderAbi)) {
            failures += "\n  " + chosen.path + ": ABI layout mismatch (struct_size " + std::to_string(table->struct_size) + ", expected " +
                        std::to_string(sizeof(ProviderAbi)) + ")";
            continue;
        }
        const DeviceKind kind = device_kind_of(chosen);
        g_device = DeviceDesc{static_cast<int32_t>(kind), kind == DeviceKind::Cpu ? 0 : req.index};
        g_plugin_handle.store(library.release(), std::memory_order_release);
        g_abi.store(table, std::memory_order_release);
        return true;
    }
    t_last_error = "cannot load any installed tensor provider (tried:" + failures + " )";
    return false;
}

/// Forwards that operate on an existing handle: the provider is already loaded at creation.
bool provider_ready() {
    if (abi() != nullptr) {
        return true;
    }
    if (!t_last_error.empty()) {
        return false;
    }
    t_last_error = "tensor provider is not loaded";
    return false;
}

extern "C" {

TrustTensorHandle trust_tensor_create(int32_t dtype, const int64_t* dims, int64_t rank, const void* data, int64_t count) {
    t_last_error.clear();
    DeviceRequest request;
    if (!parse_device_request(request)) {
        return nullptr;
    }
    if (!ensure_provider(request)) {
        return nullptr;
    }
    const ProviderAbi* table = abi();
    return table != nullptr ? table->create(dtype, dims, rank, data, count, g_device) : nullptr;
}

void trust_tensor_destroy(TrustTensorHandle handle) {
    const ProviderAbi* table = abi();
    if (handle != nullptr && table != nullptr) {
        table->destroy(handle);
    }
}

const char* trust_tensor_last_error() {
    // A loader-level failure (device parse, no/locked provider) takes precedence: it is the reason
    // the last create failed even when a plugin is already loaded.
    if (!t_last_error.empty()) {
        return t_last_error.c_str();
    }
    const ProviderAbi* table = abi();
    return table != nullptr ? table->last_error() : "";
}

const char* trust_tensor_providers() {
    static thread_local std::string list;
    std::vector<std::string> variants;
    for (const PluginDesc& desc : discover_plugins()) {
        variants.push_back(desc.variant);
    }
    std::sort(variants.begin(), variants.end()); // deterministic listing ([determinism.reproducibility])
    list.clear();
    for (const std::string& variant : variants) {
        if (!list.empty()) {
            list += ' ';
        }
        list += variant;
    }
    return list.c_str();
}

int32_t trust_tensor_dtype(TrustTensorHandle handle) {
    return provider_ready() ? abi()->dtype(handle) : -1;
}

int64_t trust_tensor_rank(TrustTensorHandle handle) {
    return provider_ready() ? abi()->rank(handle) : -1;
}

int64_t trust_tensor_numel(TrustTensorHandle handle) {
    return provider_ready() ? abi()->numel(handle) : -1;
}

int trust_tensor_shape(TrustTensorHandle handle, int64_t* out) {
    return provider_ready() ? abi()->shape(handle, out) : 1;
}

int trust_tensor_get(TrustTensorHandle handle, const int64_t* indices, int64_t count, void* out) {
    return provider_ready() ? abi()->get(handle, indices, count, out) : 1;
}

int trust_tensor_set(TrustTensorHandle handle, const int64_t* indices, int64_t count, const void* value) {
    return provider_ready() ? abi()->set(handle, indices, count, value) : 1;
}

TrustTensorHandle trust_tensor_add(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->add(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_sub(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->sub(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_mul(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->mul(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_div(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->div(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_add_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->add_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_sub_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->sub_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_mul_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->mul_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_div_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->div_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_eq(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->eq(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_ne(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->ne(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_lt(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->lt(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_le(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->le(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_gt(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->gt(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_ge(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->ge(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_eq_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->eq_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_ne_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->ne_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_lt_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->lt_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_le_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->le_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_gt_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->gt_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_ge_scalar(TrustTensorHandle lhs, const void* value) {
    return provider_ready() ? abi()->ge_scalar(lhs, value) : nullptr;
}

TrustTensorHandle trust_tensor_logical_and(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->logical_and(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_logical_or(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->logical_or(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_neg(TrustTensorHandle handle) {
    return provider_ready() ? abi()->neg(handle) : nullptr;
}

TrustTensorHandle trust_tensor_abs(TrustTensorHandle handle) {
    return provider_ready() ? abi()->abs(handle) : nullptr;
}

TrustTensorHandle trust_tensor_exp(TrustTensorHandle handle) {
    return provider_ready() ? abi()->exp(handle) : nullptr;
}

TrustTensorHandle trust_tensor_log(TrustTensorHandle handle) {
    return provider_ready() ? abi()->log(handle) : nullptr;
}

TrustTensorHandle trust_tensor_sqrt(TrustTensorHandle handle) {
    return provider_ready() ? abi()->sqrt(handle) : nullptr;
}

TrustTensorHandle trust_tensor_max(TrustTensorHandle handle) {
    return provider_ready() ? abi()->max(handle) : nullptr;
}

TrustTensorHandle trust_tensor_min(TrustTensorHandle handle) {
    return provider_ready() ? abi()->min(handle) : nullptr;
}

TrustTensorHandle trust_tensor_mean(TrustTensorHandle handle) {
    return provider_ready() ? abi()->mean(handle) : nullptr;
}

TrustTensorHandle trust_tensor_transpose(TrustTensorHandle handle) {
    return provider_ready() ? abi()->transpose(handle) : nullptr;
}

TrustTensorHandle trust_tensor_flatten(TrustTensorHandle handle) {
    return provider_ready() ? abi()->flatten(handle) : nullptr;
}

TrustTensorHandle trust_tensor_squeeze(TrustTensorHandle handle) {
    return provider_ready() ? abi()->squeeze(handle) : nullptr;
}

TrustTensorHandle trust_tensor_unsqueeze(TrustTensorHandle handle, int64_t axis) {
    return provider_ready() ? abi()->unsqueeze(handle, axis) : nullptr;
}

TrustTensorHandle trust_tensor_to_sparse(TrustTensorHandle handle) {
    return provider_ready() ? abi()->to_sparse(handle) : nullptr;
}

TrustTensorHandle trust_tensor_to_dense(TrustTensorHandle handle) {
    return provider_ready() ? abi()->to_dense(handle) : nullptr;
}

TrustTensorHandle trust_tensor_select(TrustTensorHandle handle, int64_t axis, int64_t index) {
    return provider_ready() ? abi()->select(handle, axis, index) : nullptr;
}

TrustTensorHandle trust_tensor_matmul(TrustTensorHandle lhs, TrustTensorHandle rhs) {
    return provider_ready() ? abi()->matmul(lhs, rhs) : nullptr;
}

TrustTensorHandle trust_tensor_sum(TrustTensorHandle handle) {
    return provider_ready() ? abi()->sum(handle) : nullptr;
}

TrustTensorHandle trust_tensor_reshape(TrustTensorHandle handle, const int64_t* dims, int64_t rank) {
    return provider_ready() ? abi()->reshape(handle, dims, rank) : nullptr;
}

TrustTensorHandle trust_tensor_slice(TrustTensorHandle handle, int64_t start, int64_t stop, int64_t step) {
    return provider_ready() ? abi()->slice(handle, start, stop, step) : nullptr;
}

// Torch-only native bridge (declared in runtime/torch/tensor.hpp). Forwarded to the plugin; the
// provider may not be loaded yet (native adoption can precede any create), so it is loaded on
// demand. If the provider has no native handle type these return nullptr.
void* trust_tensor_native(TrustTensorHandle handle) {
    if (abi() == nullptr && !ensure_provider(DeviceRequest{DeviceKind::Cpu, 0})) {
        return nullptr;
    }
    const ProviderAbi* table = abi();
    return table != nullptr && table->native != nullptr ? table->native(handle) : nullptr;
}

TrustTensorHandle trust_tensor_from_native(const void* native) {
    if (abi() == nullptr && !ensure_provider(DeviceRequest{DeviceKind::Cpu, 0})) {
        return nullptr;
    }
    const ProviderAbi* table = abi();
    return table != nullptr && table->from_native != nullptr ? table->from_native(native) : nullptr;
}

} // extern "C"
} // namespace