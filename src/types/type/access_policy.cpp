#include "types/access_policy.hpp"

#include "types/names/type_names.hpp"
#include "types/registry/type_store.hpp"
#include "types/type/ref_modifiers.hpp"

#include <optional>
#include <string_view>

namespace trust {

namespace {

struct AccessPolicyEntry {
    std::string_view name;
    AccessPolicyCapability capability;
};

constexpr AccessPolicyEntry kAccessPolicies[] = {
#define TRUST_ACCESS_POLICY_ENTRY(name, data, threadSafe, singleThread) {type::name, {threadSafe, singleThread}},
    TRUST_ACCESS_POLICY_TABLE(TRUST_ACCESS_POLICY_ENTRY)
#undef TRUST_ACCESS_POLICY_ENTRY
};

const AccessPolicyCapability* capabilityOf(const TypeStore& store, TypeId policy) noexcept {
    if (policy == INVALID_TYPE_ID) {
        return nullptr;
    }
    for (const AccessPolicyEntry& entry : kAccessPolicies) {
        if (policy == store.builtinIdByName(entry.name)) {
            return &entry.capability;
        }
    }
    return nullptr;
}

} // namespace

std::optional<AccessPolicyCapability> accessPolicyCapabilityOf(const TypeStore& store, TypeId policy) {
    const AccessPolicyCapability* capability = capabilityOf(store, policy);
    if (capability == nullptr) {
        return std::nullopt;
    }
    return *capability;
}

bool isAccessPolicyTypeOf(const TypeStore& store, TypeId policy) {
    return capabilityOf(store, policy) != nullptr;
}

bool isThreadSafeAccessPolicy(const TypeStore& store, TypeId policy) {
    const AccessPolicyCapability* capability = capabilityOf(store, policy);
    return capability != nullptr && capability->threadSafe;
}

bool isSingleThreadAccessPolicy(const TypeStore& store, TypeId policy) {
    const AccessPolicyCapability* capability = capabilityOf(store, policy);
    return capability != nullptr && capability->singleThread;
}

TypeId effectiveLockOf(const TypeStore& store, TypeId refType) {
    const TypeId impl = refImplOf(store, refType);
    return impl != INVALID_TYPE_ID ? impl : refAccessPolicyOf(store, refType);
}

} // namespace trust
