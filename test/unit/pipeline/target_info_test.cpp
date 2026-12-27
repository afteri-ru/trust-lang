#include "pipeline/backend/backend.hpp"
#include "pipeline/run/target_options.hpp"
#include "target/target.hpp"

#include "driver/options.hpp"

#include <gtest/gtest.h>

#include <string>
#include <type_traits>
#include <utility>

namespace trust {
namespace {

// Целевой контракт — данные владельца `TargetContract` ([target.facts-owner]/[toolchain.outside-pipeline]): значения считаются один раз из
// нейтральной модели опций и хранятся у владельца; стадии получают невладеющую ссылку на контракт.
TEST(TargetContract, DefaultValues) {
    const TargetContract contract;
    EXPECT_EQ(contract.targetInfo().cpp_standard, std::string(kDefaultCppStandard));
    EXPECT_TRUE(contract.targetInfo().triple.empty());
    EXPECT_TRUE(contract.targetInfo().features.empty());
}

TEST(TargetContract, OwnerStoresValuesFromOptions) {
    PipelineOpts opts;
    opts.compiler = "clang++-22";
    const TargetContract contract(targetInfoFromOptions(opts));
    EXPECT_EQ(contract.targetInfo().provider, "clang++-22");
    EXPECT_EQ(contract.targetInfo().cpp_standard, std::string(kDefaultCppStandard));
}

TEST(TargetDevice, DefaultsToCpu) {
    // Целевое устройство — целевой факт ([target.facts-owner]): default `cpu` при отсутствии опции.
    const TargetInfo info = targetInfoFromOptions(PipelineOpts{});
    EXPECT_EQ(info.device, "cpu");
}

TEST(TargetDevice, FollowsNeutralOption) {
    // Значение нейтральной опции драйвера переносится в целевой контракт (единственная точка, [target.facts-owner]).
    PipelineOpts opts;
    opts.target_device = "gpu";
    EXPECT_EQ(targetInfoFromOptions(opts).device, "gpu");
}

TEST(TargetContract, StageRequestReferencesOwner) {
    // Контракт — невладеющая ссылка на владельца значений, а не копия его фактов ([fact.owner]/[target.facts-owner]):
    // единственный путь чтения у стадии — порт прогона (`RunServices::target()`).
    static_assert(std::is_same_v<decltype(std::declval<RunServices>().target()), const TargetContract&>,
                  "RunServices must expose the target contract owner reference ([fact.owner]/[target.facts-owner])");
}

} // namespace
} // namespace trust