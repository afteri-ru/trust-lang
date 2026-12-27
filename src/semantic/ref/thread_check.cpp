#include "semantic/diag.hpp"

// Потоковые контракты: см. include/semantic/ref/thread_check.hpp (границы ответственности).
// Потоковая безопасность тела проверяется пост-проходом semantic/verify/function_attrs;
// здесь — launch-контракт в точке запуска и применимость атрибутов.
#include "semantic/ref/thread_check.hpp"

#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "ast/token_base.hpp"
#include "diag/diag.hpp"
#include "semantic/typer/call_binding.hpp"
#include "session/context.hpp"
#include "symbols/symbol_table.hpp"
#include "types/access_policy.hpp"
#include "types/type/reference_contract.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/names.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace trust {

bool hasAttrOnNodeOrType(const AstNodeBase* node, const AstNodeBase* typeNode, const AttrPool& attrs, std::string_view name) {
    const auto* self = (node != nullptr) ? node->as_attr() : nullptr;
    if (self != nullptr && self->has_attr(attrs, name)) {
        return true;
    }
    const auto* typeAttr = (typeNode != nullptr) ? typeNode->as_attr() : nullptr;
    return typeAttr != nullptr && typeAttr->has_attr(attrs, name);
}

bool paramHasAttr(const Parameter& pd, const AttrPool& attrs, std::string_view name) {
    return hasAttrOnNodeOrType(&pd, pd.m_type.get(), attrs, name);
}

bool typeIsThreadSafe(AnalysisContext& actx, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const TypeStore& store = actx.ctx().readTypes().store();
    const std::string_view name = store.nameOf(type);
    if (!name.empty() && actx.registry().annotations().isThreadSafeType(name)) {
        return true;
    }
    const TypeId base = store.desugaredTypeId(type);
    const std::string_view baseName = store.nameOf(base);
    return !baseName.empty() && actx.registry().annotations().isThreadSafeType(baseName);
}

const FuncDecl* threadTargetOf(const AstNodeBase* arg) {
    if (arg == nullptr) {
        return nullptr;
    }
    if (arg->is<FuncDecl>()) {
        const auto* fn = arg->as<FuncDecl>();
        return fn->isLambda() ? fn : nullptr;
    }
    if (arg->is<RefMakeExpr>()) {
        const auto& make = *arg->as<RefMakeExpr>();
        if (make.m_body.empty()) {
            return nullptr;
        }
        const AstNodeBase* operand = make.m_body[0].get();
        if (operand == nullptr || operand->kind() != ParserToken::Kind::Ident) {
            return nullptr;
        }
        const AstNodeBase* decl = operand->as<IdentName>()->resolvedDecl;
        return (decl != nullptr && decl->is<FuncDecl>()) ? decl->as<FuncDecl>() : nullptr;
    }
    return nullptr;
}

namespace {

bool isReferenceParam(TypeId paramType) {
    return paramType != INVALID_TYPE_ID && typeRefOf(paramType).has_value();
}

void checkThreadResultVoid(AnalysisContext& actx, const FuncDecl& fn, const FunctionTypeData& fd, std::string_view what) {
    const TypeStore& store = actx.ctx().readTypes().store();
    const TypeId voidId = store.builtinIdByName(type::Void);
    if (fd.returnType != INVALID_TYPE_ID && fd.returnType != voidId) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMustReturn, fn.range(), what);
    }
}

} // namespace

void checkThreadLaunchSignature(AnalysisContext& actx, const FuncDecl& fn, std::string_view what) {
    // Ссылочный захват пересекает границу потока: источник живёт в порождающем потоке,
    // время жизни не моделируется между потоками -> явный запрет (без тихой подстановки).
    if (fn.isLambda() && fn.m_captures) {
        for (const auto& cap : *fn.m_captures) {
            if (cap && cap->is<Capture>() && cap->as<Capture>()->isReferenceCapture()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReference, cap->range());
                break;
            }
        }
    }
    const TypeStore& store = actx.ctx().readTypes().store();
    const TypeId sig = actx.types().buildFuncType(fn);
    if (sig == INVALID_TYPE_ID) {
        return; // сигнатура уже диагностирована
    }
    const auto* fd = store.getTypeDataAs<FunctionTypeData>(sig);
    EXPECT(fd != nullptr && "a built function signature must carry FunctionTypeData");
    checkThreadResultVoid(actx, fn, *fd, what);

    std::size_t slot = 0;
    if (fn.m_params) {
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || !pnode->is<Parameter>()) {
                continue;
            }
            const auto& pd = static_cast<const Parameter&>(*pnode);
            if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                continue;
            }
            EXPECT(slot < fd->paramTypes.size() && "parameter slot order must match buildFuncType");
            const TypeId ptype = fd->paramTypes[slot++];
            const bool hasRefType = isReferenceParam(ptype);
            const bool marked =
                typeIsThreadSafe(actx, ptype) || paramHasAttr(pd, actx.ctx().attrs(), attr::ThreadSafe) || paramHasAttr(pd, actx.ctx().attrs(), attr::Const);
            if (!hasRefType) {
                continue;
            }
            const std::optional<RefType> kind = typeRefOf(ptype);
            const bool managedSharedOrWeak = kind.has_value() && (referenceContractOf(*kind).ownership == RefOwnership::kShared ||
                                                                  referenceContractOf(*kind).ownership == RefOwnership::kWeak);
            if (!managedSharedOrWeak) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferencePointer, pd.range(), pd.text(), what);
                continue;
            }
            const TypeId policy = refAccessPolicyOf(store, ptype);
            if (marked && isSingleThreadAccessPolicy(store, policy)) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticThreadSafe, pd.range(), pd.text());
                continue;
            }
            if (!marked && !isThreadSafeAccessPolicy(store, policy)) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferenceParameter, pd.range(), pd.text(), what);
            }
        }
    }
}

void checkThreadCallArgs(AnalysisContext& actx, const CallExpr& call) {
    const auto* ident = (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) ? call.m_callee->as<IdentName>() : nullptr;
    if (ident == nullptr || ident->resolvedDecl == nullptr || !ident->resolvedDecl->is<FuncDecl>()) {
        return;
    }
    const auto& fn = *ident->resolvedDecl->as<FuncDecl>();
    if (!fn.m_params || !call.m_args) {
        return;
    }
    const AttrPool& attrs = actx.ctx().attrs();
    bool variadic = false;
    for (const auto& pnode : *fn.m_params) {
        if (!pnode) {
            continue;
        }
        if (isVariadicParamMarker(pnode.get())) {
            variadic = true;
            continue;
        }
        if (pnode->is<Parameter>() && static_cast<const Parameter&>(*pnode).isTypePack) {
            variadic = true;
        }
    }
    auto bindFailure = ArgumentBindingFailure{};
    const auto bound = bindCallArguments(actx, *call.m_args, callableParamInfo(fn), variadic, &bindFailure);
    if (!bound) {
        return; // привязка аргументов уже диагностирована вызывающим типером
    }
    std::size_t slot = 0;
    for (const auto& pnode : *fn.m_params) {
        if (!pnode || !pnode->is<Parameter>()) {
            continue;
        }
        const auto& pd = static_cast<const Parameter&>(*pnode);
        if (isVariadicParamMarker(&pd) || pd.isTypePack) {
            continue;
        }
        const AstNodeBase* arg = slot < bound->args.size() ? bound->args[slot].node : nullptr;
        ++slot;
        if (arg == nullptr || !paramHasAttr(pd, attrs, attr::Thread)) {
            continue;
        }
        const FuncDecl* target = threadTargetOf(arg);
        if (target == nullptr) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgument, arg->range());
            continue;
        }
        checkThreadLaunchSignature(actx, *target, "thread body function");
    }
}

void checkThreadAttrApplicability(AnalysisContext& actx, const FuncDecl& fn) {
    const AttrPool& attrs = actx.ctx().attrs();
    // `@[thread_safe@]` — маркер ТИПА при его определении, а не объявления функции.
    if (fn.has_attr(attrs, attr::ThreadSafe)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeThread, fn.range());
    }
    // На ссылочном параметре `@[thread_safe@]` — самодостаточное обязательство программиста
    // (docs/safety/concurrency): доступ к такому параметру считается потокобезопасным без
    // отдельного маркера типа. Поэтому проверки «тип обязан быть помечен» здесь НЕТ.
}

void checkThreadMemberApplicability(AnalysisContext& actx, const FuncDecl& fn) {
    const AttrPool& attrs = actx.ctx().attrs();
    if (!fn.m_params) {
        return;
    }
    // Launch-API разрешена у СТАТИЧЕСКОГО члена (`@::name` → `ns::Class::name`) как у свободной
    // функции; у ЭКЗЕМПЛЯРНОГО члена контракт запуска бессмысленен.
    const bool isStaticMember = utils::isStaticName(fn.text());
    if (isStaticMember) {
        return;
    }
    for (const auto& pnode : *fn.m_params) {
        if (!pnode || !pnode->is<Parameter>()) {
            continue;
        }
        const auto& pd = static_cast<const Parameter&>(*pnode);
        if (paramHasAttr(pd, attrs, attr::Thread)) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticThread, pd.range());
        }
    }
}

} // namespace trust
