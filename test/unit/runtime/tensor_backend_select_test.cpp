#include "runtime/backends/tensor_backend_select.hpp"

#include <gtest/gtest.h>

#include <initializer_list>
#include <string>
#include <vector>

using trust::tensor::backend_search_dirs;
using trust::tensor::BackendFamily;
using trust::tensor::describe_backend;
using trust::tensor::driver_compatible;
using trust::tensor::family_name;
using trust::tensor::PluginDesc;
using trust::tensor::select_backend;
using trust::tensor::select_backend_candidates;
using trust::tensor::select_provider;
using trust::tensor::with_driver_constraints;

namespace {

PluginDesc plugin(std::string variant, std::string vendor, BackendFamily family, int driver_min = 0) {
    PluginDesc desc;
    desc.variant = std::move(variant);
    desc.vendor = std::move(vendor);
    desc.family = family;
    desc.driver_min = driver_min;
    return desc;
}

std::vector<BackendFamily> order(std::initializer_list<BackendFamily> items) {
    return std::vector<BackendFamily>(items.begin(), items.end());
}

} // namespace

TEST(TensorBackendSelect, FamilyNameTokens) {
    EXPECT_EQ(std::string(family_name(BackendFamily::Cpu)), "cpu");
    EXPECT_EQ(std::string(family_name(BackendFamily::Cuda)), "cuda");
    EXPECT_EQ(std::string(family_name(BackendFamily::Rocm)), "roc");
    EXPECT_EQ(std::string(family_name(BackendFamily::None)), "");
}

TEST(TensorBackendSelect, DescribeBackendCpu) {
    PluginDesc desc;
    ASSERT_TRUE(describe_backend("torch_cpu", desc));
    EXPECT_EQ(desc.vendor, "cpu");
    EXPECT_EQ(desc.family, BackendFamily::Cpu);
    EXPECT_EQ(desc.driver_min, 0);
    EXPECT_EQ(desc.runtime_libs, "libc10.so,libtorch_cpu.so,libtorch.so");
}

TEST(TensorBackendSelect, DescribeBackendCudaDriverMinFromTable) {
    PluginDesc desc;
    ASSERT_TRUE(describe_backend("torch_cu132", desc));
    EXPECT_EQ(desc.vendor, "nvidia");
    EXPECT_EQ(desc.family, BackendFamily::Cuda); // a GPU plugin serves the GPU family ONLY
    EXPECT_EQ(desc.driver_min, 13020);           // cu132 -> CUDA 13.2 -> 1000*13 + 10*2
    EXPECT_EQ(desc.runtime_libs, "libc10.so,libtorch_cpu.so,libtorch.so,libc10_cuda.so,libtorch_cuda.so");
    PluginDesc c134;
    ASSERT_TRUE(describe_backend("torch_cu134", c134));
    EXPECT_EQ(c134.driver_min, 13040);
}

TEST(TensorBackendSelect, DescribeBackendRocm) {
    PluginDesc desc;
    ASSERT_TRUE(describe_backend("torch_rocm100", desc));
    EXPECT_EQ(desc.vendor, "amd");
    EXPECT_EQ(desc.family, BackendFamily::Rocm);
    EXPECT_EQ(desc.driver_min, 0);
    EXPECT_EQ(desc.runtime_libs, "libc10.so,libtorch_cpu.so,libtorch.so,libc10_hip.so,libtorch_hip.so");
}

TEST(TensorBackendSelect, DescribeBackendUnknownNaming) {
    PluginDesc desc;
    EXPECT_FALSE(describe_backend("vendorfoo", desc));   // no torch_ prefix
    EXPECT_FALSE(describe_backend("torch_", desc));      // empty suffix
    EXPECT_FALSE(describe_backend("torch_weird", desc)); // not in the supported variant table
    EXPECT_FALSE(describe_backend("torch_cu", desc));    // not in the supported variant table
}

TEST(TensorBackendSelect, SelectProviderExactVariant) {
    const std::vector<PluginDesc> installed = {
        plugin("torch_cpu", "cpu", BackendFamily::Cpu),
        plugin("torch_cu132", "nvidia", BackendFamily::Cuda),
    };
    const PluginDesc* provider = select_provider(installed, "torch_cu132");
    ASSERT_NE(provider, nullptr);
    EXPECT_EQ(provider->variant, "torch_cu132");
    EXPECT_EQ(select_provider(installed, "cu132"), nullptr); // exact only, no prefix heuristics
    EXPECT_EQ(select_provider(installed, "torch_nope"), nullptr);
}

TEST(TensorBackendSelect, VendorPreferenceWins) {
    const std::vector<PluginDesc> installed = {
        plugin("torch_rocm100", "amd", BackendFamily::Rocm),
        plugin("torch_cu132", "nvidia", BackendFamily::Cuda),
    };
    // requested nvidia: the cuda plugin wins for `auto` over the rocm one
    const PluginDesc* best = select_backend(installed, order({BackendFamily::Cuda, BackendFamily::Rocm}), "nvidia");
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->variant, "torch_cu132");
}

TEST(TensorBackendSelect, AutoFallsBackToCpuWhenGpuPluginAbsent) {
    // Machine with a CUDA driver present but only a CPU plugin installed: `auto` must not fail.
    const std::vector<PluginDesc> installed = {plugin("torch_cpu", "cpu", BackendFamily::Cpu)};
    const PluginDesc* best = select_backend(installed, order({BackendFamily::Cuda, BackendFamily::Rocm, BackendFamily::Cpu}), "nvidia");
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->variant, "torch_cpu");
}

TEST(TensorBackendSelect, StrictGpuWithoutPluginFailsClosed) {
    // Strict cuda request (single-family order): no plugin advertises cuda -> no match.
    const std::vector<PluginDesc> installed = {plugin("torch_cpu", "cpu", BackendFamily::Cpu)};
    EXPECT_EQ(select_backend(installed, order({BackendFamily::Cuda}), "nvidia"), nullptr);
}

TEST(TensorBackendSelect, DeterministicTieBreak) {
    // Same driver_min: the variant name breaks the tie deterministically (R42).
    const std::vector<PluginDesc> installed = {
        plugin("torch_cu12x", "nvidia", BackendFamily::Cuda, 12000),
        plugin("torch_cu13x", "nvidia", BackendFamily::Cuda, 12000),
    };
    const PluginDesc* best = select_backend(installed, order({BackendFamily::Cuda}), "nvidia");
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->variant, "torch_cu13x"); // larger variant wins deterministically (R42)
}

TEST(TensorBackendSelect, HigherDriverMinBuildWins) {
    // Same device family, both compatible: the NEWER build (higher declared driver_min) is preferred.
    const std::vector<PluginDesc> installed = {
        plugin("torch_cu132", "nvidia", BackendFamily::Cuda, 13020),
        plugin("torch_cu134", "nvidia", BackendFamily::Cuda, 13040),
    };
    const PluginDesc* best = select_backend(installed, order({BackendFamily::Cuda}), "nvidia");
    ASSERT_NE(best, nullptr);
    EXPECT_EQ(best->variant, "torch_cu134");
}

TEST(TensorBackendSelect, NoPluginsNoMatch) {
    const std::vector<PluginDesc> installed;
    EXPECT_EQ(select_backend(installed, order({BackendFamily::Cpu}), ""), nullptr);
}

TEST(TensorBackendSelect, CandidatesOrderedByDeviceThenRank) {
    const std::vector<PluginDesc> installed = {
        plugin("torch_cpu", "cpu", BackendFamily::Cpu),
        plugin("torch_cu132", "nvidia", BackendFamily::Cuda, 13020),
        plugin("torch_cu134", "nvidia", BackendFamily::Cuda, 13040),
    };
    const std::vector<const PluginDesc*> candidates = select_backend_candidates(installed, order({BackendFamily::Cuda, BackendFamily::Cpu}), "nvidia");
    ASSERT_EQ(candidates.size(), 3u);
    EXPECT_EQ(candidates[0]->variant, "torch_cu134"); // cuda group first, newer build wins
    EXPECT_EQ(candidates[1]->variant, "torch_cu132");
    EXPECT_EQ(candidates[2]->variant, "torch_cpu"); // cpu group last
}

TEST(TensorBackendSelect, CandidatesDeduplicateSameFamily) {
    // Repeating the same family in the order must not list a plugin twice (pointer dedup).
    const std::vector<PluginDesc> installed = {plugin("torch_cu132", "nvidia", BackendFamily::Cuda)};
    const std::vector<const PluginDesc*> candidates = select_backend_candidates(installed, order({BackendFamily::Cuda, BackendFamily::Cuda}), "nvidia");
    ASSERT_EQ(candidates.size(), 1u);
}

TEST(TensorBackendSelect, DriverCompatibleRule) {
    EXPECT_TRUE(driver_compatible(0, 0));          // no requirement
    EXPECT_TRUE(driver_compatible(0, 12010));      // no requirement, any driver
    EXPECT_FALSE(driver_compatible(13020, 0));     // requires a driver, none present
    EXPECT_FALSE(driver_compatible(13020, 12010)); // driver too old
    EXPECT_TRUE(driver_compatible(13020, 13020));  // exact
    EXPECT_TRUE(driver_compatible(13020, 13040));  // newer driver is fine
}

TEST(TensorBackendSelect, OldDriverDropsGpuCandidate) {
    const std::vector<PluginDesc> installed = {
        plugin("torch_cpu", "cpu", BackendFamily::Cpu),
        plugin("torch_cu132", "nvidia", BackendFamily::Cuda, 13020),
    };
    // Present CUDA driver is too old (12010 < 13020): the cuda plugin loses its device family.
    const std::vector<PluginDesc> constrained = with_driver_constraints(installed, 12010, 0);
    ASSERT_EQ(constrained.size(), 2u);
    EXPECT_EQ(constrained[1].family, BackendFamily::None);
    // `auto` then runs on the CPU plugin instead of failing on the GPU plugin.
    EXPECT_EQ(select_backend(constrained, order({BackendFamily::Cuda, BackendFamily::Cpu}), "nvidia")->variant, "torch_cpu");
}

TEST(TensorBackendSelect, NewEnoughDriverKeepsGpuCandidate) {
    const std::vector<PluginDesc> installed = {plugin("torch_cu132", "nvidia", BackendFamily::Cuda, 13020)};
    const std::vector<PluginDesc> constrained = with_driver_constraints(installed, 13040, 0);
    ASSERT_EQ(constrained.size(), 1u);
    EXPECT_EQ(constrained[0].family, BackendFamily::Cuda);
}

TEST(TensorBackendSelect, SearchDirsIncludeStandardLocationAndEnv) {
    const std::vector<std::string> dirs = backend_search_dirs("/opt/trust/lib", "/opt/trust/bin", "/extra:/more");
    ASSERT_EQ(dirs.size(), 6u);
    EXPECT_EQ(dirs[0], "/opt/trust/lib");
    EXPECT_EQ(dirs[1], "/opt/trust/bin");
    EXPECT_EQ(dirs[2], "/opt/trust/lib/../share/trust/tensor-backends");
    EXPECT_EQ(dirs[3], "/opt/trust/bin/../share/trust/tensor-backends");
    EXPECT_EQ(dirs[4], "/extra");
    EXPECT_EQ(dirs[5], "/more");
    // The current working directory is never a candidate (uncontrolled search path).
    for (const std::string& dir : dirs) {
        EXPECT_NE(dir, ".");
        EXPECT_NE(dir, "");
    }
}

TEST(TensorBackendSelect, SearchDirsDropEmptyAndDuplicate) {
    const std::vector<std::string> dirs = backend_search_dirs("/lib", "", ":/lib::/x");
    ASSERT_EQ(dirs.size(), 3u); // /lib, std location; "/lib" env token is a duplicate, empty tokens dropped
    EXPECT_EQ(dirs[0], "/lib");
    EXPECT_EQ(dirs[1], "/lib/../share/trust/tensor-backends");
    EXPECT_EQ(dirs[2], "/x");
}
