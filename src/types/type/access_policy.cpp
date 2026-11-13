#include "types/access_policy.hpp"

#include "types/names/type_names.hpp"
#include "types/registry/type_store.hpp"
#include "types/type/data_payload.hpp"

namespace trust {

TypeId accessPolicyOf(const TypeStore& store, TypeId refType) {
    const auto* data = store.getTypeDataAs<RefTypeData>(refType);
    return data != nullptr ? data->accessPolicyType : INVALID_TYPE_ID;
}

bool isThreadSafeAccessPolicy(const TypeStore& store, TypeId policy) {
    if (policy == INVALID_TYPE_ID) {
        return false;
    }
    return policy == store.builtinIdByName(type::AccessMutex) || policy == store.builtinIdByName(type::AccessRwMutex);
}

bool isSingleThreadAccessPolicy(const TypeStore& store, TypeId policy) {
    return policy != INVALID_TYPE_ID && policy == store.builtinIdByName(type::AccessSingleThread);
}

} // namespace trust
