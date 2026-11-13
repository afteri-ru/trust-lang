// Анализатор потоковых контрактов: см. include/semantic/ref/thread_check.hpp (контракт).
#include "semantic/ref/thread_check.hpp"

#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "ast/token_base.hpp"
#include "diag/diag.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/call_binding.hpp"
#include "session/context.hpp"
#include "symbols/symbol_table.hpp"
#include "types/access_policy.hpp"
#include "types/names.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace trust {

namespace {

/// Атрибут на узле ИЛИ на узле его ТИПА: парсер может привязать его к аннотации
/// (`fn: @[thread] F`, `K : Int32^`, `K : @[readonly] Int32`) — один факт в двух позициях.
bool hasAttrOnNodeOrType(const AstNodeBase* node, const AstNodeBase* typeNode, const AttrPool& attrs, std::string_view name) {
    const auto* self = (node != nullptr) ? node->as_attr() : nullptr;
    if (self != nullptr && self->has_attr(attrs, name)) {
        return true;
    }
    const auto* typeAttr = (typeNode != nullptr) ? typeNode->as_attr() : nullptr;
    return typeAttr != nullptr && typeAttr->has_attr(attrs, name);
}

bool paramHasAttr(const ArgNode& pd, const AttrPool& attrs, std::string_view name) {
    return hasAttrOnNodeOrType(&pd, pd.m_type.get(), attrs, name);
}

/// Тип помечен `@[thread_safe]` в своём объявлении/определении (маркер типа, не произвольной аннотации).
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

/// Ссылочный/указательный ли параметр (вид ссылки в TypeKind его идентичности).
bool isReferenceParam(TypeId paramType) {
    return paramType != INVALID_TYPE_ID && typeRefOf(paramType) != RefType::kValue;
}

/// Функция-тело потока/обработчик, на которую ссылается аргумент вызова: `& name` (адрес функции)
/// либо лямбда-значение. nullptr — аргумент не является ссылкой на функцию.
const FuncDecl* functionTargetOf(const AstNodeBase* arg) {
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

/// Результат тела потока/обработчика обязан быть Void (результат через pthread_join не доставляется).
void checkThreadResultVoid(AnalysisContext& actx, const FuncDecl& fn, const FunctionTypeData& fd, std::string_view what) {
    const TypeStore& store = actx.ctx().readTypes().store();
    const TypeId voidId = store.builtinIdByName(type::Void);
    if (fd.returnType != INVALID_TYPE_ID && fd.returnType != voidId) {
        actx.ctx().diag().report(Severity::Error, fn.range(), "{} must return Void: a pthread body result cannot be delivered through join()", what);
    }
}

/// Цель вызова-идентификатора (свободная функция/статический член): её объявление. nullptr —
/// callee не является прямой ссылкой на функцию (метод объекта, значение-функция, рантайм).
const FuncDecl* callTargetOf(const CallExpr& call) {
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return nullptr;
    }
    const AstNodeBase* decl = call.m_callee->as<IdentName>()->resolvedDecl;
    return (decl != nullptr && decl->is<FuncDecl>()) ? decl->as<FuncDecl>() : nullptr;
}

/// Вызов «безопасен» по контракту: тело потока, чистая/константная функция.
bool hasThreadSafeCallContract(const AttrPool& attrs, const FuncDecl& target) {
    return target.has_attr(attrs, attr::Thread) || target.has_attr(attrs, attr::FuncPure) || target.has_attr(attrs, attr::FuncConst);
}

/// Эффекты исполняемой в потоке функции:
///   * доступ к ВНЕШНЕЙ переменной (program-storage либо захват лямбды) без маркера thread-safety —
///     диагностика (по умолчанию Error);
///   * вызов функции без контракта `@[thread]`/`@[func_pure]`/`@[func_const]` — диагностика
///     (по умолчанию Warning): эффект вызова на разделяемое состояние не доказан.
/// Разрешено: `@[thread_safe]` на объявлении, `@[readonly]`, `shared`/`weak` с thread-safe политикой.
void checkThreadBodyEffects(AnalysisContext& actx, const FuncDecl& fn, std::string_view what) {
    if (!fn.body()) {
        return;
    }
    const AttrPool& attrs = actx.ctx().attrs();
    const TypeStore& store = actx.ctx().readTypes().store();
    // VarDecl, объявленные ВНУТРИ тела, локальны (не «внешние»); параметры — ArgNode (не VarDecl).
    std::unordered_set<const AstNodeBase*> localDecls;
    std::function<void(const AstNodeBase*)> collect = [&](const AstNodeBase* node) {
        if (node == nullptr) {
            return;
        }
        if (node->kind() == ParserToken::Kind::VarDecl) {
            localDecls.insert(node);
        }
        for (const auto& child : node->children()) {
            collect(child.get());
        }
    };
    for (const auto& stmt : *fn.body()) {
        collect(stmt.get());
    }

    std::unordered_set<const AstNodeBase*> reportedAccess;
    std::unordered_set<const AstNodeBase*> reportedCall;
    std::function<void(const AstNodeBase*)> walk = [&](const AstNodeBase* node) {
        if (node == nullptr) {
            return;
        }
        if (node->kind() == ParserToken::Kind::Ident) {
            const auto* ident = node->as<IdentName>();
            const AstNodeBase* decl = ident != nullptr ? ident->resolvedDecl : nullptr;
            if (decl != nullptr && decl->kind() == ParserToken::Kind::VarDecl && localDecls.find(decl) == localDecls.end()) {
                const VarDecl* varDecl = decl->as<VarDecl>();
                const AstNodeBase* declType = varDecl != nullptr ? varDecl->m_type.get() : nullptr;
                const bool marked = typeIsThreadSafe(actx, varDecl != nullptr ? varDecl->inferredType.getTypeId() : INVALID_TYPE_ID);
                const bool readonlyDecl = hasAttrOnNodeOrType(decl, declType, attrs, attr::ReadOnly);
                if (reportedAccess.insert(decl).second && !marked && !readonlyDecl) {
                    const TypeId type = varDecl->inferredType.getTypeId();
                    const RefType kind = type != INVALID_TYPE_ID ? typeRefOf(type) : RefType::kValue;
                    const bool safeRef = (kind == RefType::kShared || kind == RefType::kWeak) && isThreadSafeAccessPolicy(store, accessPolicyOf(store, type));
                    if (!safeRef) {
                        actx.ctx().report(
                            node->range(), semantic::DiagId::ThreadExternalAccess,
                            "{} accesses external variable '{}' without a thread-safe marker; mark it '@[thread_safe]' or '@[readonly]', or pass it "
                            "as a thread-safe reference parameter (AccessMutex/AccessRwMutex)",
                            what, ident->text());
                    }
                }
            }
        } else if (node->kind() == ParserToken::Kind::CallExpr) {
            const auto& call = *node->as<CallExpr>();
            const FuncDecl* target = callTargetOf(call);
            if (target != nullptr && reportedCall.insert(target).second && !hasThreadSafeCallContract(attrs, *target)) {
                actx.ctx().report(call.range(), semantic::DiagId::ThreadUnsafeCall,
                                  "{} calls '{}', which has no '@[thread]'/'@[func_pure]'/'@[func_const]' contract; its effect on shared state is not proven "
                                  "thread-safe",
                                  what, target->text());
            }
        }
        for (const auto& child : node->children()) {
            walk(child.get());
        }
    };
    for (const auto& stmt : *fn.body()) {
        walk(stmt.get());
    }
}

} // namespace

void checkThreadBodyParams(AnalysisContext& actx, const FuncDecl& fn, std::string_view what) {
    const AttrPool& attrs = actx.ctx().attrs();
    const TypeStore& store = actx.ctx().readTypes().store();
    const TypeId sig = actx.types().buildFuncType(fn);
    if (sig == INVALID_TYPE_ID) {
        checkThreadBodyEffects(actx, fn, what);
        return; // сигнатура уже диагностирована
    }
    const auto* fd = store.getTypeDataAs<FunctionTypeData>(sig);
    EXPECT(fd != nullptr && "a built function signature must carry FunctionTypeData");
    checkThreadResultVoid(actx, fn, *fd, what);

    std::size_t slot = 0;
    if (fn.m_params) {
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || pnode->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            const auto& pd = static_cast<const ArgNode&>(*pnode);
            if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                continue;
            }
            EXPECT(slot < fd->paramTypes.size() && "parameter slot order must match buildFuncType");
            const TypeId ptype = fd->paramTypes[slot++];
            const bool hasRefType = isReferenceParam(ptype);
            const bool marked = typeIsThreadSafe(actx, ptype);
            if (!hasRefType) {
                continue;
            }
            const RefType kind = typeRefOf(ptype);
            if (kind != RefType::kShared && kind != RefType::kWeak) {
                actx.ctx().diag().report(Severity::Error, pd.range(),
                                         "reference/pointer parameter '{}' of {} cannot cross the pthread boundary: a thread body accepts "
                                         "only value/shared/weak parameters (raw/native references and unique ownership are rejected)",
                                         pd.text(), what);
                continue;
            }
            const TypeId policy = accessPolicyOf(store, ptype);
            if (marked && isSingleThreadAccessPolicy(store, policy)) {
                actx.ctx().diag().report(Severity::Error, pd.range(),
                                         "'@[thread_safe]' on '{}' contradicts access policy 'AccessSingleThread' (the object is confined to its own thread)",
                                         pd.text());
                continue;
            }
            if (!marked && !isThreadSafeAccessPolicy(store, policy)) {
                actx.ctx().diag().report(Severity::Error, pd.range(),
                                         "reference parameter '{}' of {} must be marked '@[thread_safe]' or carry a thread-safe access policy "
                                         "(AccessMutex/AccessRwMutex)",
                                         pd.text(), what);
            }
        }
    }
    checkThreadBodyEffects(actx, fn, what);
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
        if (pnode->kind() == ParserToken::Kind::ArgNode && static_cast<const ArgNode&>(*pnode).isTypePack) {
            variadic = true;
        }
    }
    std::string bindError;
    const auto bound = bindCallArguments(actx, *call.m_args, callableParamInfo(fn), variadic, "call", &bindError);
    if (!bound) {
        return; // привязка аргументов уже диагностирована вызывающим типером
    }
    std::size_t slot = 0;
    for (const auto& pnode : *fn.m_params) {
        if (!pnode || pnode->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        const auto& pd = static_cast<const ArgNode&>(*pnode);
        if (isVariadicParamMarker(&pd) || pd.isTypePack) {
            continue; // пакет/хвост: потоковый контракт к нему не относится
        }
        const AstNodeBase* arg = slot < bound->args.size() ? bound->args[slot].node : nullptr;
        ++slot;
        if (arg == nullptr) {
            continue;
        }
        const bool bodyParam = paramHasAttr(pd, attrs, attr::Thread);
        if (!bodyParam) {
            continue;
        }
        const FuncDecl* target = functionTargetOf(arg);
        if (target == nullptr) {
            actx.ctx().diag().report(Severity::Error, arg->range(),
                                     "argument bound to a '@[thread]' parameter must be a reference to a function ('& name') or a lambda");
            continue;
        }
        // Тело с явным `@[thread]` уже проверено при объявлении (Z17): не дублируем диагностику.
        if (target->isLambda() || !target->has_attr(attrs, attr::Thread)) {
            checkThreadBodyParams(actx, *target, "referenced thread body function");
        }
    }
}

void checkThreadAttrApplicability(AnalysisContext& actx, const FuncDecl& fn) {
    const AttrPool& attrs = actx.ctx().attrs();
    // `@[thread_safe]` — маркер ТИПА при его определении, а не объявления функции.
    if (fn.has_attr(attrs, attr::ThreadSafe)) {
        actx.ctx().diag().report(Severity::Error, fn.range(), "attribute '@[thread_safe]' applies to a type definition, not to a function declaration");
    }
    // На аннотации параметра атрибут допустим только для типа, помеченного в определении.
    if (fn.m_params) {
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || pnode->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            const auto& pd = static_cast<const ArgNode&>(*pnode);
            if (!paramHasAttr(pd, attrs, attr::ThreadSafe) || !pd.m_type) {
                continue;
            }
            const std::optional<TypeId> paramType = actx.types().resolveTypeRef(*pd.m_type);
            if (!paramType.has_value() || !typeIsThreadSafe(actx, *paramType)) {
                actx.ctx().diag().report(Severity::Error, pd.range(),
                                         "attribute '@[thread_safe]' on '{}' requires a type marked '@[thread_safe]' at its definition", pd.text());
            }
        }
    }
}

void checkThreadMemberApplicability(AnalysisContext& actx, const FuncDecl& fn) {
    const AttrPool& attrs = actx.ctx().attrs();
    if (fn.has_attr(attrs, attr::Thread)) {
        actx.ctx().diag().report(Severity::Error, fn.range(),
                                 "attribute '@[thread]' is not supported on a class member: a thread body must be a free function or a lambda");
    }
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
        if (!pnode || pnode->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        const auto& pd = static_cast<const ArgNode&>(*pnode);
        if (paramHasAttr(pd, attrs, attr::Thread)) {
            actx.ctx().diag().report(
                Severity::Error, pd.range(),
                "thread launch contract '@[thread]' is not supported on a class member's parameter; use a free function");
        }
    }
}

} // namespace trust
