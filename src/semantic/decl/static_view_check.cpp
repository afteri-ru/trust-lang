// Единая проверка capability `static_view` (используется `class_decl_analyzer` для `::-` и
// `type_decl_analyzer` для `=`-реализаций builtin-шаблона, напр. `std::span`).
#include "semantic/decl/type_attr_check.hpp"

#include "analysis/builtin_catalog.hpp"
#include "attrs/attr_builtin.hpp"
#include "semantic/core/pass.hpp"
#include "types/type/method_key.hpp"
#include "types/type_data.hpp"
#include "session/context.hpp"
#include "types/type_read.hpp"
#include "types/types.hpp"

#include <string>

namespace trust::semantic {

StaticViewShape checkStaticViewShape(AnalysisContext& actx, TypeId cls, const ClassDecl& ncd, bool nativeDeclaration) {
    if (!nativeDeclaration) {
        return {false, "only a native import ('::-') or a built-in implementation ('=') can be a static view"};
    }
    const AttrPool& attrs = actx.ctx().attrs();
    if (!ncd.has_attr(attrs, attr::Dependent)) {
        return {false, "it must also be marked '@[dependent@]' (non-owning view contract)"};
    }
    TypeSystem& reg = actx.registry();
    const auto methodReturn = [&](const char* name) -> const FunctionTypeData* {
        const auto ref = reg.methods().findMethodInfo(cls, trustMethodKey(name, /*isConst=*/true));
        if (!ref.has_value() || ref->entries.empty()) {
            return nullptr;
        }
        const TypeId sig = reg.store().desugaredTypeId(ref->entries.front().signature);
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
        if (fd == nullptr || !fd->paramTypes.empty() || fd->variadicType != INVALID_TYPE_ID || fd->paramPackType != INVALID_TYPE_ID) {
            return nullptr;
        }
        return fd;
    };
    const auto* size = methodReturn("size");
    if (size == nullptr) {
        return {false, "missing const method '.size^(): UInt64'"};
    }
    const TypeId uint64 = actx.ctx().readTypes().getType(type::UInt64);
    if (reg.store().desugaredTypeId(size->returnType) != reg.store().desugaredTypeId(uint64)) {
        return {false, "const method '.size^' must return UInt64"};
    }
    const auto* data = methodReturn("data");
    if (data == nullptr) {
        return {false, "missing const method '.data^(): @[reftype(\"ptr\")@] Elem^'"};
    }
    const TypeKind dataKind = getTypeKind(reg.store().desugaredTypeId(data->returnType));
    if (typeRefOf(dataKind) != RefType::kPtr || !hasPointeeConstFlag(dataKind)) {
        return {false, "const method '.data^' must return a pointer to const element ('@[reftype(\"ptr\")@] Elem^')"};
    }
    return {true, {}};
}

} // namespace trust::semantic