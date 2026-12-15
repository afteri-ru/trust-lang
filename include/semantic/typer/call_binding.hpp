#include "semantic/diag.hpp"

#pragma once

// Привязка аргументов вызова к параметрам: позиционные, именованные (`.name=`) и
// опциональные (default). Метаданные (`CallableParamInfo`) НЕ входят в TypeKey/суффикс;
// опущенный слот с default заполняется выражением объявления (полный список в порядке
// параметров, именованные — в любом порядке; пропуск default в середине допустим).

#include "types/type_read.hpp"
#include "target/decl_cpp_facts.hpp"
#include "symbols/decl_binders.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/ast_nodes.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/overload_call.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Привязанные аргументы вызова: записи `узел + тип` одного набора.
struct BoundArg {
    const AstNodeBase* node = nullptr;
    TypeId type{INVALID_TYPE_ID};
    DeclId defaultDecl{}; ///< валиден — узел подставлен из default-выражения объявления
};

struct BoundCallArguments {
    std::vector<BoundArg> args;
};

/// Узлы связанных аргументов (проекция для AST-факта `CallExpr::boundArgs`).
[[nodiscard]] inline std::vector<BoundArgument> boundArgumentNodes(const BoundCallArguments& bound) {
    std::vector<BoundArgument> nodes;
    nodes.reserve(bound.args.size());
    for (const BoundArg& arg : bound.args) {
        nodes.push_back(BoundArgument{arg.node, arg.defaultDecl});
    }
    return nodes;
}

[[nodiscard]] inline CallableParamInfo callableParamInfo(const FuncDecl& f, std::vector<const Parameter*>* paramNodesOut = nullptr) {
    CallableParamInfo info;
    if (!f.m_params) {
        return info;
    }
    for (const auto& p : *f.m_params) {
        if (!p || !p->is<Parameter>() || isVariadicParamMarker(p.get())) {
            continue;
        }
        const auto& a = static_cast<const Parameter&>(*p);
        if (a.isTypePack) {
            continue;
        }
        info.slots.push_back(ParamSlot{std::string(a.text()), a.m_value != nullptr});
        if (paramNodesOut != nullptr) {
            paramNodesOut->push_back(&a);
        }
    }
    if (info.hasAnyDefault()) {
        info.defaultsDecl = f.declId();
    }
    return info;
}

/// Template binders of a declaration in DECLARATION ORDER are provided by
/// analysis/decl_binders.hpp (single extractor for SymbolTable and semantic).

[[nodiscard]] inline bool hasNamedArguments(const CallExpr& call) {
    if (!call.m_args) {
        return false;
    }
    for (const auto& a : *call.m_args) {
        if (a && a->is<CallArgument>() && !static_cast<const CallArgument&>(*a).text().empty()) {
            return true;
        }
    }
    return false;
}

/// Метаданные параметров ОБЪЯВЛЕНИЯ по индексу в наборе. Индекс (а не TypeId) - единственный
/// корректный ключ: два разных объявления могут делить один TypeId (позиционная identity).
/// nullptr - у символа нет вызываемых перегрузок (не-функция) либо метаданные неизвестны.
[[nodiscard]] inline const CallableParamInfo* overloadParamInfoAt(const Symbol& sym, std::size_t index) {
    if (sym.overloads.empty()) {
        EXPECT(index == 0 && "overloadParamInfoAt: a non-callable symbol has only index 0");
        return nullptr;
    }
    EXPECT(index < sym.overloads.size() && "overloadParamInfoAt: index is out of range");
    return &sym.overloads[index].params;
}

/// Метаданные параметров метода по индексу в наборе (nullptr - метаданные неизвестны:
/// native/builtin; это законный случай, не ошибка).
[[nodiscard]] inline const CallableParamInfo* methodParamInfoAt(const ::trust::MethodRef& method, std::size_t index) {
    return index < method.entries.size() ? &method.entries[index].params : nullptr;
}

/// Привязать сырые аргументы вызова к слотам параметров. nullopt - ошибка (error заполнен).
[[nodiscard]] inline std::optional<BoundCallArguments> bindCallArguments(AnalysisContext& actx, const std::vector<AstNodePtr>& raw,
                                                                         const CallableParamInfo& info, bool variadic, std::string_view what,
                                                                         std::string* error) {
    const auto fail = [&](std::string message) -> std::optional<BoundCallArguments> {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };
    bool seenDefault = false;
    for (const ParamSlot& slot : info.slots) {
        if (slot.hasDefault) {
            seenDefault = true;
        } else if (seenDefault) {
            return fail("optional parameter before a required parameter");
        }
    }
    const std::size_t n = info.slots.size();
    std::vector<const AstNodeBase*> slots(n);
    std::vector<bool> bound(n, false);
    std::vector<bool> fromDefault(n, false);
    std::vector<const AstNodeBase*> extras;

    // Default-выражения принадлежат объявлению-владельцу (`defaultsDecl`): адрес — через индекс
    // `DeclId → узел` (R1). Список узлов параметров строится ТЕМ ЖЕ фильтром, что и `slots`.
    std::vector<const Parameter*> defaultParams;
    if (info.defaultsDecl.isValid()) {
        const AstNodeBase* owner = actx.ctx().declNodes().find(info.defaultsDecl);
        EXPECT(owner != nullptr && owner->is<FuncDecl>() && "defaultsDecl must address a function declaration");
        const CallableParamInfo ownerInfo = callableParamInfo(*owner->as<FuncDecl>(), &defaultParams);
        EXPECT(ownerInfo.slots.size() == n && "default owner parameter count must match callable metadata");
    }

    for (const auto& arg : raw) {
        if (!arg) {
            return fail("null argument node for " + std::string(what));
        }
        std::string name;
        const AstNodeBase* value = arg.get();
        if (arg->is<CallArgument>()) {
            const auto& an = static_cast<const CallArgument&>(*arg);
            name = std::string(an.text());
            value = an.m_value.get();
            if (value == nullptr) {
                return fail("argument '" + name + "' has no value");
            }
        }
        if (!name.empty()) {
            std::size_t idx = n;
            for (std::size_t i = 0; i < n; ++i) {
                if (info.slots[i].name == name) {
                    idx = i;
                    break;
                }
            }
            if (idx == n) {
                return fail("unknown named argument '." + name + "' for " + std::string(what));
            }
            if (bound[idx]) {
                return fail("duplicate argument '." + name + "' for " + std::string(what));
            }
            slots[idx] = value;
            bound[idx] = true;
        } else {
            std::size_t idx = 0;
            while (idx < n && bound[idx]) {
                ++idx;
            }
            if (idx < n) {
                slots[idx] = value;
                bound[idx] = true;
            } else {
                extras.push_back(value);
            }
        }
    }

    const std::size_t required = info.requiredCount();
    for (std::size_t i = 0; i < required; ++i) {
        if (!bound[i]) {
            return fail("missing required argument '" + info.slots[i].name + "' for " + std::string(what));
        }
    }
    // Подстановка defaults в ПРАВИЛЬНУЮ позицию: опущенный слот с default получает выражение
    // объявления; список аргументов становится полным (порядок = порядок параметров).
    for (std::size_t i = 0; i < n; ++i) {
        if (bound[i]) {
            continue;
        }
        if (!info.slots[i].hasDefault) {
            return fail("missing required argument '" + info.slots[i].name + "' for " + std::string(what));
        }
        EXPECT(i < defaultParams.size() && defaultParams[i] != nullptr && defaultParams[i]->m_value != nullptr &&
               "declared default parameter must own a default expression");
        slots[i] = defaultParams[i]->m_value.get();
        bound[i] = true;
        fromDefault[i] = true;
    }
    if (!extras.empty() && !variadic) {
        return fail("too many arguments for " + std::string(what));
    }

    BoundCallArguments out;
    out.args.reserve(n + extras.size());
    for (std::size_t i = 0; i < n; ++i) {
        out.args.push_back(BoundArg{slots[i], actx.facts().exprType(*slots[i]), fromDefault[i] ? info.defaultsDecl : DeclId{}});
    }
    for (const auto& extra : extras) {
        out.args.push_back(BoundArg{extra, actx.facts().exprType(*extra), DeclId{}});
    }
    return out;
}

/// Результат сбора bound-кандидатов (общая часть free-функций/методов/operator()).
struct BoundCandidateSet {
    std::vector<OverloadCandidate> candidates;
    std::vector<BoundCallArguments> bound;
    std::string firstError;
};

template <typename InfoFor>
[[nodiscard]] inline BoundCandidateSet gatherBoundCandidates(AnalysisContext& actx, const std::vector<AstNodePtr>& raw, std::span<const TypeId> signatures,
                                                             InfoFor infoFor, std::string_view what) {
    BoundCandidateSet out;
    const TypeReadModel& reg = actx.registry();
    // A candidate without CallableParamInfo (native/builtin) cannot be named/default-bound, but it
    // MUST stay in the set: dropping it silently would let a metadata-bearing overload win against
    // a viable native one. It participates with positional arguments only.
    const auto hasNamed = [&]() {
        for (const auto& arg : raw) {
            if (arg && arg->is<CallArgument>() && !static_cast<const CallArgument&>(*arg).text().empty()) {
                return true;
            }
        }
        return false;
    };
    const bool namedPresent = hasNamed();
    for (std::size_t i = 0; i < signatures.size(); ++i) {
        const TypeId sig = signatures[i];
        const CallableParamInfo* info = infoFor(i, sig);
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
        if (fd == nullptr) {
            continue;
        }
        if (info == nullptr) {
            if (namedPresent) {
                if (out.firstError.empty()) {
                    out.firstError = "named arguments require parameter metadata for a callable candidate";
                }
                continue;
            }
            const std::size_t fixed = fd->paramTypes.size();
            const bool variadic = fd->variadicType != INVALID_TYPE_ID;
            if ((!variadic && raw.size() != fixed) || (variadic && raw.size() < fixed)) {
                if (out.firstError.empty()) {
                    out.firstError = "argument count does not match a callable candidate without parameter metadata";
                }
                continue;
            }
            BoundCallArguments bound;
            bound.args.reserve(raw.size());
            bool ok = true;
            for (const auto& arg : raw) {
                if (!arg) {
                    ok = false;
                    break;
                }
                const AstNodeBase* value = arg.get();
                if (arg->is<CallArgument>()) {
                    const auto& an = static_cast<const CallArgument&>(*arg);
                    value = an.m_value.get();
                    if (value == nullptr) {
                        ok = false;
                        break;
                    }
                }
                bound.args.push_back(BoundArg{value, actx.facts().exprType(*value)});
            }
            if (!ok) {
                if (out.firstError.empty()) {
                    out.firstError = "null argument node for " + std::string(what);
                }
                continue;
            }
            std::vector<TypeId> argumentTypes;
            argumentTypes.reserve(bound.args.size());
            for (std::size_t bi = 0; bi < bound.args.size(); ++bi) {
                const BoundArg& arg = bound.args[bi];
                TypeId argType = arg.type;
                const TypeId paramTarget = bi < fd->paramTypes.size() ? fd->paramTypes[bi] : (bi == fd->paramTypes.size() ? fd->variadicType : INVALID_TYPE_ID);
                if (arg.node != nullptr && arg.node->kind() == ParserToken::Kind::ArrayInit && paramTarget != INVALID_TYPE_ID &&
                    reg.store().isArrayType(getUnqualifiedType(paramTarget)) &&
                    semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*arg.node), paramTarget)) {
                    argType = paramTarget;
                }
                argumentTypes.push_back(argType);
            }
            out.candidates.push_back(OverloadCandidate{sig, std::move(argumentTypes), fixed, false, true});
            OverloadCandidate& positional = out.candidates.back();
            for (std::size_t i = 0; i < bound.args.size() && i < positional.arguments.size(); ++i) {
                positional.arguments[i].charLiteralElement = singleCharLiteralElementOfArg(actx, bound.args[i].node);
            }
            out.bound.push_back(std::move(bound));
            continue;
        }
        std::string err;
        auto bound = bindCallArguments(actx, raw, *info, fd->variadicType != INVALID_TYPE_ID, what, &err);
        if (!bound) {
            if (out.firstError.empty()) {
                out.firstError = std::move(err);
            }
            continue;
        }
        out.candidates.push_back(OverloadCandidate{sig, {}, info->requiredCount(), false, true});
        OverloadCandidate& candidate = out.candidates.back();
        candidate.arguments.reserve(bound->args.size());
        for (std::size_t slot = 0; slot < bound->args.size(); ++slot) {
            const BoundArg& arg = bound->args[slot];
            const TypeId target = slot < fd->paramTypes.size() ? fd->paramTypes[slot] : fd->variadicType;
            TypeId argType = arg.type;
            if (arg.node != nullptr && arg.node->kind() == ParserToken::Kind::ArrayInit && target != INVALID_TYPE_ID &&
                reg.store().isArrayType(getUnqualifiedType(target)) &&
                semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*arg.node), target)) {
                argType = target;
            }
            // Ранжируются ТОЛЬКО явно переданные аргументы (C++: default не входит в сигнатуру);
            // default остаётся в bound для эмиссии полного вызова в правильных позициях.
            candidate.arguments.push_back(OverloadArgument{argType, target, !arg.defaultDecl.isValid(), singleCharLiteralElementOfArg(actx, arg.node)});
        }
        out.bound.push_back(std::move(*bound));
    }
    return out;
}

/// ЕДИНАЯ диагностика неуспеха binding-пути (аргументы не разложены по слотам).
inline void reportBoundCandidatesFailure(AnalysisContext& actx, MapperRange range, const BoundCandidateSet& gathered, std::span<const TypeId> sigs,
                                         std::string_view what) {
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, range, what, gathered.firstError.empty() ? "" : gathered.firstError);
    reportOverloadCandidates(actx, range, sigs, what);
}

/// ЕДИНАЯ диагностика неуспеха ранжирования после binding (ambiguous / no match).
inline void reportBoundResolutionFailure(AnalysisContext& actx, MapperRange range, const OverloadResolution& r, std::span<const TypeId> sigs,
                                         std::string_view what) {
    if (!r.ambiguous.empty()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, what, r.ambiguous.size());
    } else {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadFor, range, what);
    }
    reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
}

} // namespace trust
