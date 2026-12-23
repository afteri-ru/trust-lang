#include "semantic/typer/extension_lookup.hpp"

#include "ast/ast_nodes.hpp"
#include "location/decl_node_index.hpp"
#include "semantic/typer/overload_call.hpp"
#include "types/call.hpp"
#include "types/call/template_bound.hpp"
#include "types/group.hpp"
#include "types/inheritance.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "types/type_subtype.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace trust {

namespace {

/// Кандидат-получатель, к которому допустим upcast к базовому классу: trust-классы/структуры и
/// нативные классы. Это НЕ полный `isClassLikeGroup` (тот включает async/sync/exceptions):
/// здесь только типы, для которых применимо правило приведения получателя ([call.single-resolver]).
bool isExtensionReceiverClassLike(const TypeReadModel& reg, TypeId type) {
    const Group g = reg.groupOf(type);
    return belongsToCategory(g, ValueCategory::kClasses) || g == Group::kStructs || g == Group::kNativeClass || g == Group::kNative;
}

} // namespace

bool extensionReceiverAllowed(const TypeReadModel& reg, TypeId receiver, TypeId param) {
    if (receiver == INVALID_TYPE_ID || param == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId r = reg.store().desugaredTypeId(receiver);
    const TypeId p = reg.store().desugaredTypeId(param);
    if (r == INVALID_TYPE_ID || p == INVALID_TYPE_ID) {
        return false;
    }
    if (reg.identity().sameSemanticType(r, p)) {
        return true;
    }
    // Шаблонный параметр-получатель: применимость определяется унификацией (точное связывание).
    if (reg.store().isTemplateParamType(p)) {
        return true;
    }
    if (p == reg.store().desugaredTypeId(reg.getType(type_generic::Any))) {
        return false;
    }
    const TypeId receiverBase = [&]() -> TypeId {
        const std::optional<RefType> rr = typeRefOf(r);
        if (rr.has_value() && (*rr == RefType::kRef || *rr == RefType::kRref)) {
            const QualType pointee = reg.store().getPointeeType(QualType::fromTypeId(r));
            if (pointee.isValid()) {
                return reg.store().desugaredTypeId(pointee.getTypeId());
            }
        }
        return r;
    }();
    if (typeRefOf(p).has_value()) {
        if (isCovariantRefConversion(reg, r, p)) {
            return true;
        }
        const std::optional<RefType> pref = typeRefOf(p);
        if (pref.has_value() && (*pref == RefType::kRef || *pref == RefType::kRref)) {
            const QualType pointee = reg.store().getPointeeType(QualType::fromTypeId(p));
            if (!pointee.isValid()) {
                return false;
            }
            const TypeId pointeeId = reg.store().desugaredTypeId(pointee.getTypeId());
            if (reg.identity().sameSemanticType(pointeeId, receiverBase)) {
                return true;
            }
            // [call.single-resolver]: привязка ссылки + upcast к базовому классу (Base& от Derived).
            return isExtensionReceiverClassLike(reg, pointeeId) && isSubtypeOf(reg, receiverBase, pointeeId);
        }
        return false;
    }
    if (typeRefOf(r).has_value()) {
        return false; // без неявного развёртывания/завёртки
    }
    return isExtensionReceiverClassLike(reg, p) && isSubtypeOf(reg, r, p);
}

namespace {

const Symbol* resolveInTypeScope(void* ctx, const AstNodeBase* ownerDecl, std::string_view typeScopeNamespace, std::string_view name) {
    const auto& actx = *static_cast<AnalysisContext*>(ctx);
    return actx.symbols().resolveTypeScopeMember(ownerDecl, typeScopeNamespace, name);
}

} // namespace

void reportExtensionReceiverRejection(AnalysisContext& actx, MapperRange range, const ExtensionReceiverRejection& rejection) {
    const TypeReadModel& reg = actx.registry().read();
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtensionReceiver, range, rejection.functionName,
                                  reg.printer().typeNameOf(rejection.receiver), reg.printer().typeNameOf(rejection.param));
}

bool extensionSignatureShadowsMember(const TypeReadModel& reg, TypeId freeSig, TypeId memberSig, TypeId receiver) {
    const TypeId fs = reg.store().desugaredTypeId(freeSig);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(fs);
    if (fd == nullptr || fd->paramTypes.empty()) {
        return false;
    }
    if (!extensionReceiverAllowed(reg, receiver, fd->paramTypes.front())) {
        return false;
    }
    return bound_detail::freeExtensionRequirementMatch(reg, fs, memberSig, bound_detail::SignatureMatchMode::kExact);
}

std::string typeScopeNamespaceOf(const TypeReadModel& reg, TypeId type) {
    const TypeStore& store = reg.store();
    TypeId canon = store.desugaredTypeId(type);
    if (canon == INVALID_TYPE_ID) {
        return {};
    }
    if (const auto inst = store.instanceOf(canon); inst.has_value()) {
        canon = inst->templateOf;
    } else if (store.isNativeTemplateType(canon)) {
        canon = store.nativeTemplateOwner(canon);
    }
    const std::string_view name = store.nameOf(canon);
    if (name.empty()) {
        return {};
    }
    const std::string_view ns = store.namespacePath(canon);
    return ns.empty() ? std::string(name) : utils::qualifyTrustName(ns, name);
}

bool collectExtensionCandidates(const TypeReadModel& reg, std::string_view name, TypeId receiverType, const ExtensionNameResolver& resolveName,
                                void* resolverCtx, const DeclNodeIndex* declNodes, ExtensionCandidateSet& out, ExtensionReceiverRejection* rejection) {
    out = ExtensionCandidateSet{};
    const TypeId receiverCanon = reg.store().desugaredTypeId(receiverType);
    if (receiverCanon == INVALID_TYPE_ID) {
        return false;
    }
    // Namespace-сужение привязано к типу-владельцу; для параметра-получателя с границей —
    // к головному типу границы (член-вид), иначе — к самому типу. Также рассматриваются области
    // базовых типов получателя (наследуемые type-scope расширения). Простое имя `name` НЕ ищется:
    // обычная свободная функция не является членом типа и через точку не вызывается.
    const TypeId namedOwner = reg.store().desugaredTypeId(boundViewOf(reg, receiverCanon));
    std::vector<TypeId> owners;
    const auto enqueueOwner = [&](TypeId owner, auto&& self) -> void {
        const TypeId canon = reg.store().desugaredTypeId(owner);
        if (canon == INVALID_TYPE_ID || std::find(owners.begin(), owners.end(), canon) != owners.end()) {
            return;
        }
        owners.push_back(canon);
        for (const BaseClass& base : reg.store().basesOf(canon)) {
            self(base.type, self);
        }
    };
    enqueueOwner(namedOwner != INVALID_TYPE_ID ? namedOwner : receiverCanon, enqueueOwner);
    if (namedOwner != INVALID_TYPE_ID && namedOwner != receiverCanon) {
        enqueueOwner(receiverCanon, enqueueOwner);
    }
    for (const TypeId owner : owners) {
        const std::string typeName = typeScopeNamespaceOf(reg, owner);
        if (typeName.empty()) {
            continue;
        }
        // Область объявления типа-владельца: расширение ищется в лексической области самого
        // объявления типа ([fact.canonicalizer]), а не в произвольной активной области точки вызова.
        TypeId declType = reg.store().desugaredTypeId(owner);
        if (const auto inst = reg.store().instanceOf(declType); inst.has_value()) {
            declType = inst->templateOf;
        } else if (reg.store().isNativeTemplateType(declType)) {
            declType = reg.store().nativeTemplateOwner(declType);
        }
        const DeclId declId = declType != INVALID_TYPE_ID ? reg.store().typeDeclarationId(declType) : DeclId{};
        const AstNodeBase* ownerDecl = declNodes != nullptr && declId.isValid() ? declNodes->find(declId) : nullptr;
        const Symbol* s = resolveName(resolverCtx, ownerDecl, typeName, name);
        if (s == nullptr || s->decl == nullptr || !s->decl->is<FuncDecl>()) {
            continue;
        }
        // Статический член (`@::`/Storage::Static) — не расширение. Проверяем КОРОТКОЕ имя
        // объявления, а не квалифицированное имя символа: namespace-суженное `Class::f` содержит
        // `::` как часть trust-пути, но расширением является (isStaticName — про `@::`).
        const HasText* declText = s->decl->as_text();
        const std::string_view declName = declText != nullptr ? declText->text() : std::string_view{};
        if (s->storage == Storage::Static || (declText != nullptr && utils::isStaticName(declName))) {
            continue;
        }
        for (const CallableId overloadId : s->overloads) {
            const CallableOverload& ov = reg.callables().get(overloadId);
            const auto* sigFd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(ov.signature));
            if (sigFd == nullptr || sigFd->paramTypes.empty()) {
                continue;
            }
            const AstNodeBase* declNode = declNodes != nullptr && ov.decl.isValid() ? declNodes->find(ov.decl) : nullptr;
            ExtensionCandidate candidate;
            candidate.signature = ov.signature;
            candidate.overload = &ov;
            candidate.declarationScope = declNode;
            std::string entityName(s->name);
            if (declNode != nullptr && declNode->is<FuncDecl>()) {
                entityName = std::string(requiredText(*declNode));
            }
            candidate.qualifiedName = ov.namespacePath.empty() ? entityName : utils::qualifyTrustName(ov.namespacePath, utils::shortNameOf(entityName));
            if (!extensionReceiverAllowed(reg, receiverType, sigFd->paramTypes.front())) {
                if (rejection != nullptr && rejection->receiver == INVALID_TYPE_ID) {
                    rejection->receiver = receiverType;
                    rejection->param = sigFd->paramTypes.front();
                    rejection->functionName = candidate.qualifiedName;
                }
                continue;
            }
            out.entries.push_back(std::move(candidate));
        }
    }
    return !out.entries.empty();
}

bool collectExtensionCandidates(AnalysisContext& actx, std::string_view name, TypeId receiverType, const ExtensionNameResolver& resolveName, void* resolverCtx,
                                ExtensionCandidateSet& out, ExtensionReceiverRejection* rejection) {
    return collectExtensionCandidates(actx.registry().read(), name, receiverType, resolveName, resolverCtx, &actx.ctx().declNodes(), out, rejection);
}

bool collectExtensionCandidates(AnalysisContext& actx, std::string_view name, TypeId receiverType, ExtensionCandidateSet& out,
                                ExtensionReceiverRejection* rejection) {
    return collectExtensionCandidates(actx.registry().read(), name, receiverType, &resolveInTypeScope, &actx, &actx.ctx().declNodes(), out, rejection);
}

} // namespace trust
