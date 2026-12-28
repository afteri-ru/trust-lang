// Зона встроенных определений: языковой предикат абстрактного структурного контейнера.
#include "types/registry/builtin_registry.hpp"

#include "types/names/type_names.hpp"
#include "types/registry/type_store.hpp"
#include "types/type_data.hpp"

namespace trust {

TypeId abstractBuiltinOfType(const TypeStore& store, TypeId id) noexcept {
    const TypeId canonical = store.desugaredTypeId(id);
    if (store.isArrayType(canonical)) {
        return store.builtinIdByName(store.isVectorType(canonical) ? type::Vector : type::Array);
    }
    if (store.isRangeType(canonical)) {
        return store.builtinIdByName(type_category::Range);
    }
    if (store.isTensorType(canonical)) {
        return store.abstractTensorOf(canonical);
    }
    if (store.isStringType(canonical)) {
        return store.builtinIdByName(type::BasicString);
    }
    // `std::span<Elem>` — встроенный нативный шаблон-view.
    const TypeId span = store.builtinIdByName(type::Span);
    if (span != INVALID_TYPE_ID && store.isNativeTemplateType(canonical) && store.nativeTemplateOwner(canonical) == store.desugaredTypeId(span)) {
        return span;
    }
    return INVALID_TYPE_ID;
}

TypeId memberOwnerBuiltinOf(const TypeStore& store, TypeId id) noexcept {
    const TypeId canonical = store.desugaredTypeId(id);
    // Handle-API видов ссылок: методы ссылочной обёртки принадлежат builtin-маркеру вида
    // (`shared<T>`/`shared<T,Policy>` → SharedHandle, `weak<...>` → WeakHandle). Политика
    // в маппинг не входит: контракт handle-API единый для всех backend'ов (REFType.md §10 L2).
    const std::optional<RefType> refKind = typeRefOf(canonical);
    if (refKind == RefType::kShared) {
        return store.builtinIdByName(type::SharedHandle);
    }
    if (refKind == RefType::kWeak) {
        return store.builtinIdByName(type::WeakHandle);
    }
    const TypeId abstractOwner = abstractBuiltinOfType(store, canonical);
    if (abstractOwner != INVALID_TYPE_ID) {
        return abstractOwner;
    }
    // Generic native-шаблон (Optional/Pair/…): члены объявлены на маркере шаблона (`templateOf`).
    if (store.isNativeTemplateType(canonical)) {
        const auto* tpl = store.getTypeDataAs<NativeTemplateTypeData>(canonical);
        if (tpl != nullptr && tpl->templateOf != INVALID_TYPE_ID) {
            return tpl->templateOf;
        }
    }
    return INVALID_TYPE_ID;
}

TypeId BuiltinRegistry::abstractBuiltinOf(TypeId id) const noexcept {
    return abstractBuiltinOfType(m_store, id);
}

} // namespace trust