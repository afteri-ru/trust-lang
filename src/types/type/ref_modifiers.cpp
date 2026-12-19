#include "types/type/ref_modifiers.hpp"

#include "types/registry/type_store.hpp"

#include <utility>

namespace trust {

TypeId refModifierOf(const RefTypeData& data, RefModifierAxis axis) noexcept {
    switch (axis) {
    case RefModifierAxis::kDeleter:
        return data.deleterType;
    case RefModifierAxis::kAccessPolicy:
        return data.accessPolicyType;
    case RefModifierAxis::kImpl:
        return data.implType;
    }
    return INVALID_TYPE_ID;
}

void setRefModifier(RefTypeData& data, RefModifierAxis axis, TypeId value) noexcept {
    switch (axis) {
    case RefModifierAxis::kDeleter:
        data.deleterType = value;
        return;
    case RefModifierAxis::kAccessPolicy:
        data.accessPolicyType = value;
        return;
    case RefModifierAxis::kImpl:
        data.implType = value;
        return;
    }
}

std::string_view refModifierCode(RefModifierAxis axis) noexcept {
    switch (axis) {
    case RefModifierAxis::kDeleter:
        return "D";
    case RefModifierAxis::kAccessPolicy:
        return "P";
    case RefModifierAxis::kImpl:
        return "I";
    }
    return {};
}

namespace {
TypeId modifierOfType(const TypeStore& store, TypeId refType, RefModifierAxis axis) noexcept {
    const auto* data = store.getTypeDataAs<RefTypeData>(refType);
    return data != nullptr ? refModifierOf(*data, axis) : INVALID_TYPE_ID;
}
} // namespace

TypeId refDeleterOf(const TypeStore& store, TypeId refType) {
    return modifierOfType(store, refType, RefModifierAxis::kDeleter);
}

TypeId refAccessPolicyOf(const TypeStore& store, TypeId refType) {
    return modifierOfType(store, refType, RefModifierAxis::kAccessPolicy);
}

TypeId refImplOf(const TypeStore& store, TypeId refType) {
    return modifierOfType(store, refType, RefModifierAxis::kImpl);
}

} // namespace trust
