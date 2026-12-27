#include "semantic/diag.hpp"

#pragma once

// Единственная реализация применения ортогональных квалификаторов объявления/аннотации:
// const, вид ссылки (reftype), deleter, lifetime, pin. Используется анализаторами объявлений
// и резолвом аннотаций типов.

#include "semantic/ref/ref_kind.hpp"
#include "semantic/core/type_resolver.hpp"
#include "ast/ref_syntax.hpp"

#include <string>
#include <vector>

namespace trust {

[[nodiscard]] inline QualType applyDeclarationQualifiers(Context& ctx, const TypeResolution& types, QualType base, const AstNodeAttr& node, MapperRange range,
                                                         TypeId* deleterOutsideType = nullptr, bool nestOnRef = false) {
    if (!base.isValid()) {
        const AttrPool& attrs0 = ctx.attrs();
        if (const auto did0 = attrs0.lookup(attr::Deleter); did0.has_value() && node.has_attr(*did0)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDeleterRequiresAn, range);
        }
        return base;
    }
    const AttrPool& attrs = ctx.attrs();
    auto reftype_id = attrs.lookup(attr::Reftype);
    const bool hasReftype = reftype_id.has_value() && node.has_attr(*reftype_id);
    const bool isConst = node.has_attr(attrs, attr::Const);
    if (isConst && !hasReftype) {
        // `^`/`@[const@]` без вида ссылки — константность ОБЪЯВЛЕНИЯ/типа (bit B, qualifier-байт).
        base = base.withConst();
    }
    if (hasReftype) {
        const std::vector<std::string>* rargs = node.attr_args(*reftype_id);
        if (!rargs || rargs->empty()) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeReftypeRequires, range);
        } else {
            auto refkind = refKindFromAttrArgs(rargs);
            if (!refkind) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownReference, range, rargs->front());
            } else {
                if (rargs->size() > 3) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeReftype, range);
                }
                const TypeId accessPolicy = resolveAccessPolicy(ctx, rargs, *refkind, range);
                const TypeId impl = resolveImpl(ctx, rargs, *refkind, accessPolicy, range);
                // `^`/`@[const@]` на УЗЛЕ ТИПА вместе с видом ссылки — низкоуровневый const ЦЕЛИ
                // (bit 26 identity, как `const T*` в C++). Позиция ОБЪЯВЛЕНИЯ/маркера (`&*^ x`) — это
                // константность ПРИВЯЗКИ (term_to_ast_decl): два канона не смешивать (REFType.md §15.3).
                base = applyDeclaredRefKind(types.registry(), ctx, base, *refkind, range, /*subjectName=*/{}, /*actualLabel=*/"type", RefNameStyle::Mnemonic,
                                            accessPolicy, impl, /*pointeeConst=*/isConst, nestOnRef);
            }
        }
    }
    auto deleter_attr = attrs.lookup(attr::Deleter);
    if (deleter_attr.has_value() && node.has_attr(*deleter_attr)) {
        const std::vector<std::string>* dargs = node.attr_args(*deleter_attr);
        const std::optional<RefType> curKind = typeRefOf(base.getTypeId());
        if (!dargs || dargs->empty()) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDeleterRequires, range);
        } else if (dargs->size() != 1) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDeleter, range);
        } else if (checkQualifierApplicable(ctx, attr::Deleter, curKind, range)) {
            EXPECT(curKind.has_value() && "deleter applicability implies a reference kind");
            TypeSystem& reg = types.registry();
            const TypeId policy = refAccessPolicyOf(reg.read().store(), reg.read().store().desugaredTypeId(base.getTypeId()));
            if (*curKind == RefType::kShared && policy != INVALID_TYPE_ID) {
                // Синхронизированный `AccessShared` хранит значение в собственном control block
                // (AccessBox + замок); adopt внешнего handle с deleter не поддерживается — fail-closed.
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticDeleterAccessPolicyUnsupported, range);
            } else {
                const auto did = types.lookupTypeName(dargs->front());
                if (!did.has_value() || (!reg.read().store().isDeleterPolicyType(*did) && !reg.read().store().isNativeClassType(*did))) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownDeleter, range, dargs->front());
                } else {
                    // Resolve — единственная точка: кодоген тип D не резолвит по тексту ([backend.no-reanalysis]/[antipatterns.forbidden]).
                    // У `unique` D входит в identity типа (`RefTypeData`), поэтому отдельного факта
                    // объявления нет; иначе (shared) тип D хранится на объявлении (выход вызывающего).
                    if (*curKind == RefType::kUnique) {
                        base = reg.interner().applyRefType(reg.read().store().getPointeeType(base), RefType::kUnique, *did);
                    } else if (deleterOutsideType != nullptr) {
                        *deleterOutsideType = *did;
                    }
                }
            }
        }
    }
    if (const auto lt = attrs.lookup(attr::Lifetime); lt.has_value() && node.has_attr(*lt)) {
        validateLifetimeArgs(ctx, node.attr_args(*lt), typeRefOf(base.getTypeId()), range);
    }
    if (const auto pinid = attrs.lookup(attr::Pin); pinid.has_value() && node.has_attr(*pinid)) {
        checkQualifierApplicable(ctx, attr::Pin, typeRefOf(base.getTypeId()), range);
    }
    return base;
}

} // namespace trust
