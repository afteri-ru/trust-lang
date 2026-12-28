#pragma once

#include "semantic/diag.hpp"

// Единые хелперы РАЗРЕШЕНИЯ ПЕРЕГРУЗКИ ВЫЗОВА: сбор типов аргументов и разрешение с
// диагностикой для свободных функций, методов и operator().

#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/typer/array_literal_target.hpp"
#include "semantic/typer/template_param.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/typekind.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Диагностика неуспеха разбора явных шаблонных аргументов (`arity`/`resolved`) — единый
/// владелец маппинга для явного вызова и явного адреса. true — привязки пригодны.
[[nodiscard]] inline bool reportExplicitTemplateArgFailure(AnalysisContext& actx, MapperRange range, std::string_view name,
                                                           const semantic::ExplicitTemplateArgBinding& bind) {
    if (!bind.arityOk) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionTemplateArgCount, range, name, bind.expected, bind.provided);
        return false;
    }
    if (!bind.resolved) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionTemplateArgUnresolved, range, name);
        return false;
    }
    return true;
}

/// Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`) в позиции аргумента ведёт себя как ЗНАЧЕНИЕ
/// (C++-совместимо): тип разворачивается к pointee. Прочие ссылочные виды — как есть (требуют `*`).
inline TypeId nativeRefOperandValue(const TypeSystem& reg, TypeId t) {
    if (t == INVALID_TYPE_ID) {
        return t;
    }
    const std::optional<RefType> kind = typeRefOf(t);
    if (!kind.has_value() || !isLvalueNativeRefKind(*kind)) {
        return t;
    }
    const QualType pointee = reg.read().store().getPointeeType(QualType::fromTypeId(t));
    return pointee.isValid() ? pointee.getTypeId() : t;
}

/// Один аргумент сайта вызова: все факты позиции в ОДНОЙ записи ([fact.no-ordinal-coupling]) — тип (нативная
/// ref-as-value развёрнута к pointee), значение-узел и элемент-тип односимвольного строкового
/// литерала (tie-break Char/std::string; INVALID — не такой литерал).
struct CallArgSite {
    TypeId type = INVALID_TYPE_ID;
    const AstNodeBase* node = nullptr;
    TypeId charLiteral = INVALID_TYPE_ID;
    std::string_view name; ///< имя `.name=` (пусто — позиционный)
};

/// Элемент-тип односимвольного строкового литерала в позиции аргумента (INVALID — не такой литерал).
/// Единый владелец факта для tie-break'а Char/std::string в ранжировании перегрузки; узел `CallArgument`
/// разворачивается в значение.
inline TypeId singleCharLiteralElementOfArg(AnalysisContext& actx, const AstNodeBase* node) {
    const AstNodeBase* value = ast::callArgumentValueOf(node);
    if (value == nullptr) {
        return INVALID_TYPE_ID;
    }
    if (!is_string_literal_kind(value->kind())) {
        return INVALID_TYPE_ID;
    }
    const std::optional<StringLiteralChar> cls = classifyStringLiteral(static_cast<const Literal&>(*value), actx.registry().read(), actx.ctx().target());
    if (cls.has_value() && cls->count == 1) {
        return cls->element;
    }
    return INVALID_TYPE_ID;
}

/// Запись аргумента сайта вызова по значению-узлу (вызов/член-элемент): тип — `exprType` с фолбэком на
/// материализованный тип слота; нативная ссылка разворачивается к pointee (`nativeRefOperandValue`, единое
/// правило позиции аргумента). ЕДИНЫЙ владелец проекции «узел-значение → `CallArgSite`» ([fact.single-derivation]).
[[nodiscard]] inline CallArgSite makeCallArgSite(AnalysisContext& actx, const AstNodeBase* node, std::string_view name = {}) {
    CallArgSite site;
    site.node = node;
    site.name = name;
    if (node != nullptr) {
        TypeId t = actx.facts().exprType(*node);
        if (t == INVALID_TYPE_ID) {
            t = ast::materializedValueType(*node).getTypeId();
        }
        site.type = nativeRefOperandValue(actx.registry(), t);
        site.charLiteral = singleCharLiteralElementOfArg(actx, node);
    }
    return site;
}

/// ЕДИНЫЙ сборщик аргументов сайта вызова ([fact.no-ordinal-coupling]): одна запись на позицию; `CallArgument`
/// разворачивается в значение (`ast::syntaxArgumentViewOf`), отсутствующий узел → INVALID
/// (any-подобный). Тип — `exprType` с фолбэком на материализованный тип слота (единая проекция
/// для семантики и формат-проверки, [fact.single-derivation]).
[[nodiscard]] inline std::vector<CallArgSite> collectCallArgSites(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    std::vector<CallArgSite> out;
    out.reserve(raw.size());
    for (const auto& a : raw) {
        const ast::SyntaxArgumentView view = ast::syntaxArgumentViewOf(a);
        out.push_back(makeCallArgSite(actx, view.value, view.name));
    }
    return out;
}

[[nodiscard]] inline std::vector<CallArgSite> collectCallArgSites(AnalysisContext& actx, const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return collectCallArgSites(actx, call.m_args ? *call.m_args : kEmpty);
}

/// Типы аргументов по синтаксическому списку узлов (проекция `collectCallArgSites`).
inline std::vector<TypeId> callArgTypes(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    std::vector<TypeId> argTypes;
    for (const CallArgSite& site : collectCallArgSites(actx, raw)) {
        argTypes.push_back(site.type);
    }
    return argTypes;
}

inline std::vector<TypeId> callArgTypes(AnalysisContext& actx, const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return callArgTypes(actx, call.m_args ? *call.m_args : kEmpty);
}

/// Типовые параметры сигнатуры, требующие ВЫВОДА из аргументов. Параметры, уже фиксированные
/// типом получателя (аргументы класса-шаблона/контейнера или внешний generic-контекст, напр.
/// `Vector<T>` в generic-функции), выводу не подлежат: их нельзя «второй раз» выводить из
/// вызова — иначе `v[i]` для `v: Vector<T>` ложно считается шаблонным методом (N3).
inline std::vector<TypeId> templateParamsNeedingDeduction(const TypeReadModel& reg, TypeId signature, TypeId receiverType) {
    std::vector<TypeId> sigParams;
    collectTemplateParams(reg, signature, sigParams);
    if (sigParams.empty() || receiverType == INVALID_TYPE_ID) {
        return sigParams;
    }
    std::vector<TypeId> fixedParams;
    collectTemplateParams(reg, receiverType, fixedParams);
    if (fixedParams.empty()) {
        return sigParams;
    }
    const auto isFixedByReceiver = [&](TypeId param) {
        return std::any_of(fixedParams.begin(), fixedParams.end(), [&](TypeId fixed) { return reg.identity().sameSemanticType(param, fixed); });
    };
    sigParams.erase(std::remove_if(sigParams.begin(), sigParams.end(), isFixedByReceiver), sigParams.end());
    return sigParams;
}

/// lvalue-узел (объект в памяти) для проверки привязки не-const нативной ссылки.
inline bool isLvalueArgumentNode(const AstNodeBase* node) {
    if (node == nullptr) {
        return false;
    }
    switch (node->kind()) {
    case ParserToken::Kind::Ident:
    case ParserToken::Kind::MemberAccess:
    case ParserToken::Kind::ArrayAccess:
    case ParserToken::Kind::RefTakeExpr:
    case ParserToken::Kind::SelfExpr:
    case ParserToken::Kind::ContextMacro:
        return true;
    default:
        return false;
    }
}

/// Объявленные аргументы ОПЕРАТОРНОЙ формы как значения-узлы в порядке параметров выбранной
/// сигнатуры (получатель member-формы неявный — в список не входит; синтезированные маркеры, напр.
/// postfix `int`, дают `nullptr`). ЕДИНЫЙ маппинг «форма оператора → слоты объявленных аргументов»
/// для приведения типов и проверки привязки не-const нативной ссылки ([fact.single-derivation]).
/// Не-операторный носитель (или форма без оператора) — пустой список.
[[nodiscard]] inline std::vector<const AstNodeBase*> operatorDeclaredArgumentValues(const Binary& node) {
    std::vector<const AstNodeBase*> out;
    if (!isOperatorCall(ast::callSiteOf(node).axes())) {
        return out;
    }
    const auto valueOf = [](const AstNodePtr& value) { return ast::callArgumentValueOf(value.get()); };
    const bool member = ast::callSiteOf(node).methodOwner() != INVALID_TYPE_ID;
    if (node.kind() == ParserToken::Kind::AssignOp && node.m_left && node.m_left->kind() == ParserToken::Kind::ArrayAccess) {
        // `lhs[k] = v` с объявленным `_setitem_` (member-only): индексы, затем значение.
        if (!member) {
            return out;
        }
        const Binary& sub = static_cast<const Binary&>(*node.m_left);
        if (sub.m_indices.empty()) {
            if (sub.m_right) {
                out.push_back(valueOf(sub.m_right));
            }
        } else {
            for (const auto& idx : sub.m_indices) {
                out.push_back(valueOf(idx));
            }
        }
        out.push_back(valueOf(node.m_right));
        return out;
    }
    switch (node.kind()) {
    case ParserToken::Kind::ArrayAccess:
        // `[]` (`_getitem_`, member-only): индексы — объявленные параметры.
        if (node.m_indices.empty()) {
            if (node.m_right) {
                out.push_back(valueOf(node.m_right));
            }
        } else {
            for (const auto& idx : node.m_indices) {
                out.push_back(valueOf(idx));
            }
        }
        return out;
    case ParserToken::Kind::AppendStmt:
        // `x []= v` (`_appenditem_`, member-only): единственный объявленный параметр — значение.
        out.push_back(valueOf(node.m_right));
        return out;
    case ParserToken::Kind::MemberAccess:
        // `_dot_` (member-only): имя члена — синтезированный строковый аргумент (узла нет).
        return out;
    default:
        break;
    }
    if (isIncDecOp(node.m_op)) {
        const AstNodeBase* operand = valueOf(node.m_left ? node.m_left : node.m_right);
        const bool postfix = isPostfixIncDecOp(node.m_op);
        if (member) {
            if (postfix) {
                out.push_back(nullptr); // синтезированный `int` маркер postfix-формы
            }
            return out;
        }
        out.push_back(operand);
        if (postfix) {
            out.push_back(nullptr);
        }
        return out;
    }
    const AstNodeBase* left = valueOf(node.m_left);
    const AstNodeBase* right = valueOf(node.m_right);
    if (node.m_left == nullptr) {
        // Унарная форма: member — 0 объявленных параметров, free — один (операнд `m_right`).
        if (!member) {
            out.push_back(right);
        }
        return out;
    }
    if (member) {
        out.push_back(right);
    } else {
        out.push_back(left);
        out.push_back(right);
    }
    return out;
}

/// То же для `RefTakeExpr` (пользовательский `*`): member `_deref_` имеет 0 параметров,
/// free `_deref_(x)` — один (операнд).
[[nodiscard]] inline std::vector<const AstNodeBase*> operatorDeclaredArgumentValues(const RefTakeExpr& node) {
    std::vector<const AstNodeBase*> out;
    if (!isOperatorCall(ast::callSiteOf(node).axes()) || ast::callSiteOf(node).methodOwner() != INVALID_TYPE_ID) {
        return out;
    }
    out.push_back(node.m_body.empty() ? nullptr : ast::callArgumentValueOf(node.m_body.front().get()));
    return out;
}

/// Ядро проверки привязки не-const нативной ссылки (`@[reftype("ref")@] T`): временный/const
/// аргумент запрещён семантически (C++-ошибка не должна всплывать только в целевом C++). Аргумент
/// позиции i сопоставляется параметру `paramOffset + i`; `valueAt(i)` — значение позиции
/// (nullptr — позиции нет / подставлен default). ЕДИНАЯ реализация для всех узлов-носителей вызова.
template <typename ValueAt>
inline void checkNonConstNativeRefArgumentsFrom(AnalysisContext& actx, TypeId signature, std::size_t paramOffset, std::size_t count, ValueAt&& valueAt) {
    if (signature == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = actx.registry();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(signature));
    if (fd == nullptr) {
        return;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t pi = paramOffset + i;
        const TypeId pt = reg.store().desugaredTypeId(pi < fd->paramTypes.size() ? fd->paramTypes[pi] : fd->variadicType);
        const std::optional<RefType> paramRef = typeRefOf(pt);
        if (!paramRef.has_value() || !isLvalueNativeRefKind(*paramRef) || hasPointeeConstFlag(getTypeKind(pt))) {
            continue;
        }
        const AstNodeBase* value = valueAt(i);
        if (value == nullptr) {
            continue;
        }
        const QualType state = actx.facts().exprState(*value);
        const bool constValue = state.isValid() && state.isConst();
        if (isLvalueArgumentNode(value) && !constValue) {
            continue;
        }
        const QualType pointee = reg.store().getPointeeType(QualType::fromTypeId(pt));
        const std::string typeLabel = std::string(reg.printer().typeNameOf(pointee.isValid() ? pointee.getTypeId() : pt));
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNonConstRefTemporary, value->range(), typeLabel);
    }
}

/// Проверка привязки не-const нативной ссылки на узле `CallExpr`: канонический порядок аргументов
/// (`boundArguments` при применённом binding либо синтаксический `m_args`); параметры — с позиции 0.
inline void checkNonConstNativeRefArguments(AnalysisContext& actx, const CallExpr& call, TypeId signature) {
    const std::size_t count = std::min(ast::argumentCount(call), ast::callSiteOf(call).hasBoundArguments() ? ast::callSiteOf(call).boundArgumentCount()
                                                                                                           : (call.m_args ? call.m_args->size() : 0u));
    checkNonConstNativeRefArgumentsFrom(actx, signature, 0, count, [&](std::size_t slot) -> const AstNodeBase* {
        if (const BoundArgument* bound = ast::boundArgumentAt(call, slot)) {
            return bound->defaultDecl.isValid() ? nullptr : bound->value;
        }
        return ast::syntaxArgumentValueAt(call, slot);
    });
}

/// Проверка привязки не-const нативной ссылки на узле `DictLiteralNode` (`:T(args)`/`:f<:T>(args)`):
/// значения элементов в каноническом порядке (binding либо `m_body`).
inline void checkNonConstNativeRefArguments(AnalysisContext& actx, const DictLiteralNode& dict, TypeId signature, std::size_t paramOffset = 0) {
    const bool bound = ast::callSiteOf(dict).hasBoundArguments();
    const std::size_t count = bound ? ast::callSiteOf(dict).boundArgumentCount() : dict.m_body.size();
    checkNonConstNativeRefArgumentsFrom(actx, signature, paramOffset, count, [&](std::size_t i) -> const AstNodeBase* {
        if (bound) {
            const BoundArgument* entry = ast::callSiteOf(dict).boundArgumentAt(i);
            return entry != nullptr && !entry->defaultDecl.isValid() ? entry->value : nullptr;
        }
        if (i < dict.m_body.size() && dict.m_body[i] && dict.m_body[i]->is<ElementMember>()) {
            return dict.m_body[i]->as<ElementMember>()->m_value.get();
        }
        return nullptr;
    });
}

/// Проверка привязки не-const нативной ссылки на узле-операторе `Binary` (`[]`/`[]=`/бинарные/
/// унарные/`++`/`--`/`_dot_`): объявленные аргументы в порядке параметров — из ЕДИНОГО маппинга
/// `operatorDeclaredArgumentValues` (получатель member-формы неявный, в слоты не входит).
inline void checkNonConstNativeRefArguments(AnalysisContext& actx, const Binary& node, TypeId signature) {
    std::vector<const AstNodeBase*> values = operatorDeclaredArgumentValues(node);
    if (ast::callSiteOf(node).hasBoundArguments()) {
        // Binding (named/default) уже применил порядок параметров: слоты — из bound-аргументов.
        values.clear();
        values.reserve(ast::callSiteOf(node).boundArgumentCount());
        for (const BoundArgument& arg : ast::callSiteOf(node).boundArguments()) {
            values.push_back(arg.isDefault() ? nullptr : arg.value);
        }
    }
    checkNonConstNativeRefArgumentsFrom(actx, signature, 0, values.size(), [&](std::size_t i) { return values[i]; });
}

/// Проверка привязки не-const нативной ссылки на узле пользовательского `*` (`_deref_`).
inline void checkNonConstNativeRefArguments(AnalysisContext& actx, const RefTakeExpr& node, TypeId signature) {
    std::vector<const AstNodeBase*> values = operatorDeclaredArgumentValues(node);
    if (ast::callSiteOf(node).hasBoundArguments()) {
        values.clear();
        values.reserve(ast::callSiteOf(node).boundArgumentCount());
        for (const BoundArgument& arg : ast::callSiteOf(node).boundArguments()) {
            values.push_back(arg.isDefault() ? nullptr : arg.value);
        }
    }
    checkNonConstNativeRefArgumentsFrom(actx, signature, 0, values.size(), [&](std::size_t i) { return values[i]; });
}

/// Типы аргументов для КОНКРЕТНОГО кандидата: литерал-массив, совместимый с целевым контейнерным
/// типом параметра (target-directed), ранжируется как точное совпадение с целью.
inline std::vector<TypeId> adaptedCandidateArgTypes(const TypeReadModel& reg, TypeId sig, std::span<const CallArgSite> args) {
    std::vector<TypeId> out;
    out.reserve(args.size());
    for (const CallArgSite& arg : args) {
        out.push_back(arg.type);
    }
    if (args.empty()) {
        return out;
    }
    const TypeId sigCanon = reg.store().desugaredTypeId(sig);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sigCanon);
    if (fd == nullptr) {
        return out;
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        const AstNodeBase* node = args[i].node;
        if (node == nullptr || node->kind() != ParserToken::Kind::ArrayInit) {
            continue;
        }
        const TypeId target = i < fd->paramTypes.size() ? fd->paramTypes[i] : (i == fd->paramTypes.size() ? fd->variadicType : INVALID_TYPE_ID);
        if (target == INVALID_TYPE_ID || !reg.store().isArrayType(getUnqualifiedType(target))) {
            continue;
        }
        if (semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*node), target)) {
            out[i] = target;
        }
    }
    return out;
}

/// Позиция односимвольного строкового литерала-аргумента: элемент семьи, диапазон и исходный
/// текст — для fix-it однозначимой неоднозначности (`:std::string("a")` / `:Char(0x61)`, DEF-4).
struct CharLiteralArgSite {
    TypeId element = INVALID_TYPE_ID;
    MapperRange range;
    std::string literalText;
    bool hasValue = false; ///< false — аргумент не односимвольный строковый литерал
};

/// Разбор СОБРАННЫХ записей аргументов в записи `CharLiteralArgSite` (по одной на аргумент; порядок = позиции).
/// ЕДИНЫЙ владелец проекции «аргумент сайта → char-сайт fix-it» ([fact.single-derivation]).
[[nodiscard]] inline std::vector<CharLiteralArgSite> charLiteralSitesOfCallSites(std::span<const CallArgSite> sites) {
    std::vector<CharLiteralArgSite> out;
    out.reserve(sites.size());
    for (const CallArgSite& arg : sites) {
        CharLiteralArgSite site;
        if (arg.charLiteral != INVALID_TYPE_ID && arg.node != nullptr) {
            site.element = arg.charLiteral;
            site.range = arg.node->range();
            site.literalText = std::string(requiredText(*arg.node));
            site.hasValue = true;
        }
        out.push_back(std::move(site));
    }
    return out;
}

/// Разбор аргументов вызова в записи `CharLiteralArgSite` (по одной на аргумент; порядок = позиции).
inline std::vector<CharLiteralArgSite> callArgCharLiteralSites(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    const std::vector<CallArgSite> sites = collectCallArgSites(actx, raw);
    return charLiteralSitesOfCallSites(sites);
}

/// Аргументы member-формы как записи сайта: получатель первым (тип/узел получателя + аргументы вызова).
[[nodiscard]] inline std::vector<CallArgSite> receiverFirstCallArgSites(TypeId receiverType, const AstNodeBase* receiverNode,
                                                                        std::span<const CallArgSite> args) {
    std::vector<CallArgSite> out;
    out.reserve(1 + args.size());
    out.push_back(CallArgSite{receiverType, receiverNode, INVALID_TYPE_ID});
    out.insert(out.end(), args.begin(), args.end());
    return out;
}

/// Bound-записи из записей сайта: значение `node` (без `CallArgument`-обёртки, она уже снята сборщиком).
[[nodiscard]] inline std::vector<BoundArgument> boundArgumentsFromSites(std::span<const CallArgSite> sites) {
    std::vector<BoundArgument> bound;
    bound.reserve(sites.size());
    for (const CallArgSite& arg : sites) {
        if (arg.node != nullptr) {
            bound.push_back(BoundArgument{arg.node, DeclId{}});
        }
    }
    return bound;
}

/// ЕДИНЫЙ предикат «сигнатура входит в список неоднозначных» (по семантической идентичности типа).
[[nodiscard]] inline bool isAmbiguousSignature(const TypeReadModel& reg, std::span<const TypeId> ambiguous, TypeId sig) {
    return std::any_of(ambiguous.begin(), ambiguous.end(), [&](TypeId a) { return reg.identity().sameSemanticType(a, sig); });
}

/// Разбор аргументов вызова в записи `CharLiteralArgSite` (по одной на аргумент; порядок = позиции).
inline std::vector<CharLiteralArgSite> callArgCharLiteralSites(AnalysisContext& actx, const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return callArgCharLiteralSites(actx, call.m_args ? *call.m_args : kEmpty);
}

/// Минимально требуемое число аргументов значения функционального типа ([fact.single-derivation]): у `std::function`
/// default-значения стёрты (полная арность), у немедленной inline-лямбды (`directLambda`)
/// объявленные defaults сохраняются — считаем обязательные слоты через `ast::parameterSlotsOf`
/// (без variadic-маркера/type-pack).
[[nodiscard]] inline std::size_t functionValueRequiredArgs(const FunctionTypeData& fd, const FuncDecl* directLambda) {
    std::size_t required = fd.paramTypes.size();
    if (directLambda != nullptr) {
        std::size_t directRequired = 0;
        for (const Parameter* p : ast::parameterSlotsOf(*directLambda)) {
            if (p != nullptr && p->m_value == nullptr) {
                ++directRequired;
            }
        }
        required = std::min(required, directRequired);
    }
    return required;
}

/// Единый список кандидатов перегрузки в диагностику (notes): формат и перечень — ОДИН владелец
/// для всех форм вызова (функция/метод/конструктор/оператор/статический член). `ambiguous` —
/// сигнатуры, конфликтующие в ранжировании (помечаются `[ambiguous]`).
inline void reportOverloadCandidates(AnalysisContext& actx, MapperRange range, std::span<const TypeId> sigs, std::string_view what,
                                     std::span<const TypeId> ambiguous = {}) {
    const TypeReadModel& reg = actx.registry().read();
    for (const TypeId rawSig : sigs) {
        if (rawSig == INVALID_TYPE_ID) {
            continue;
        }
        const TypeId sig = reg.store().desugaredTypeId(rawSig);
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
        if (fd == nullptr) {
            continue;
        }
        std::string params;
        for (std::size_t i = 0; i < fd->paramTypes.size(); ++i) {
            if (i != 0) {
                params += ", ";
            }
            params += reg.printer().typeNameOf(fd->paramTypes[i]);
        }
        if (fd->variadicType != INVALID_TYPE_ID) {
            if (!params.empty()) {
                params += ", ";
            }
            params += "...";
        }
        std::string message = std::format("candidate {}: ({})", what, params);
        if (fd->returnType != INVALID_TYPE_ID) {
            message += " -> " + reg.printer().typeNameOf(fd->returnType);
        }
        message += std::format(" accepts {} argument(s)", fd->paramTypes.size());
        if (isAmbiguousSignature(reg, ambiguous, sig)) {
            message += " [ambiguous]";
        }
        actx.ctx().diag().reportNote(range, "{}", message);
    }
}

/// Прикрепить fix-it к ambiguous-диагностике односимвольного литерала (DEF-4): если среди
/// конфликтующих кандидатов на позицию литерала есть char-семья и строковая семья того же
/// элемента — предлагаются явные `:std::basic_string("a")` и `:Char(0x61)`.
inline void attachCharLiteralAmbiguityFixits(AnalysisContext& actx, DiagnosticEntry* entry, std::span<const TypeId> sigs, std::span<const TypeId> ambiguous,
                                             std::span<const CharLiteralArgSite> sites) {
    if (entry == nullptr || sites.empty() || sigs.empty()) {
        return;
    }
    const TypeReadModel& reg = actx.registry().read();
    for (std::size_t argIdx = 0; argIdx < sites.size(); ++argIdx) {
        const CharLiteralArgSite& site = sites[argIdx];
        if (!site.hasValue || site.element == INVALID_TYPE_ID || site.range.isInvalid()) {
            continue;
        }
        TypeId charParam = INVALID_TYPE_ID;
        TypeId strParam = INVALID_TYPE_ID;
        for (const TypeId rawSig : sigs) {
            if (rawSig == INVALID_TYPE_ID) {
                continue;
            }
            const TypeId sig = reg.store().desugaredTypeId(rawSig);
            if (!isAmbiguousSignature(reg, ambiguous, sig)) {
                continue;
            }
            const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
            if (fd == nullptr || argIdx >= fd->paramTypes.size()) {
                continue;
            }
            const TypeId p = reg.store().desugaredTypeId(fd->paramTypes[argIdx]);
            const Group g = reg.groupOf(p);
            if (g == Group::kChars && charParam == INVALID_TYPE_ID) {
                charParam = p;
            } else if (g == Group::kStrings && strParam == INVALID_TYPE_ID && reg.store().stringElementType(p) == site.element) {
                strParam = p;
            }
        }
        if (charParam == INVALID_TYPE_ID || strParam == INVALID_TYPE_ID) {
            continue;
        }
        actx.ctx().diag().fixit(entry, site.range, ":" + reg.printer().typeNameOf(strParam) + "(\"" + utils::escapeCppString(site.literalText) + "\")");
        // Кодовая единица литерала: тело хранится без кавычек, escape — общим декодером
        // (utils/strings); для односимвольного литерала достаточно первой декодированной единицы.
        const std::string decoded = utils::unescapeCppString(site.literalText);
        if (!decoded.empty()) {
            const unsigned code = static_cast<unsigned char>(decoded.front());
            actx.ctx().diag().fixit(entry, site.range, std::format(":{}(0x{:02X})", reg.printer().typeNameOf(charParam), code));
        }
    }
}

/// Явная форма диагностики вызова ([fact.owner]/[fact.single-derivation]): НЕ выводится из комбинации полей и не несёт
/// готовых строк. Тексты форменных сообщений строятся ЕДИНЫМ маппингом `Failure → диагностика`
/// из типизированного субъекта (`CallSubject`). `kOperatorMember` — member-only операторная
/// форма (`[]`/`()`): её сообщения называют оператор и тип-владелец.
enum class CallDiagnosticForm : std::uint8_t {
    kFunction,
    kMethod,
    kStaticMember,
    kNativeFunction,
    kOperator,
    kOperatorMember,
    kConstructor,
    kVariantAlternative,
    kGenericLambda,
    kGenericValue,
    /// Вызов значения функционального типа (`:Function<...>`/closure) — единая форма диагностики
    /// (вырожденный набор из call-operator'а значения, [call.single-resolver]).
    kFunctionValue,
};

/// Стиль фразы владельца в операторном субъекте (`operator '[]' of 'T'` / `of type 'T'`).
enum class CallOwnerStyle : std::uint8_t { kOf, kOfType };

/// Субъект диагностики вызова: типизированное описание (форма + имя/владелец) с ЛЕНИВЫМ
/// форматированием (строка строится только при неуспехе).
struct CallSubject {
    CallDiagnosticForm form = CallDiagnosticForm::kFunction;
    std::string_view name;
    std::string_view owner;
    CallOwnerStyle ownerStyle = CallOwnerStyle::kOfType;

    [[nodiscard]] std::string format() const {
        switch (form) {
        case CallDiagnosticForm::kFunction:
            return std::format("function '{}'", name);
        case CallDiagnosticForm::kMethod:
            return std::format("method '{}' of type '{}'", name, owner);
        case CallDiagnosticForm::kStaticMember:
            return std::format("static member '{}'", name);
        case CallDiagnosticForm::kNativeFunction:
            return std::format("native function '{}'", name);
        case CallDiagnosticForm::kOperator:
            return owner.empty() ? std::format("operator '{}'", name) : std::format("operator '{}' of type '{}'", name, owner);
        case CallDiagnosticForm::kOperatorMember:
            if (owner.empty()) {
                return std::format("operator '{}'", name);
            }
            return ownerStyle == CallOwnerStyle::kOf ? std::format("operator '{}' of '{}'", name, owner)
                                                     : std::format("operator '{}' of type '{}'", name, owner);
        case CallDiagnosticForm::kConstructor:
            return std::format("constructor of '{}'", owner);
        case CallDiagnosticForm::kVariantAlternative:
            return std::format("variant alternative '{}.{}'", owner, name);
        case CallDiagnosticForm::kGenericLambda:
            return "generic lambda";
        case CallDiagnosticForm::kGenericValue:
            return "generic function value";
        case CallDiagnosticForm::kFunctionValue:
            return "function value";
        }
        return {};
    }
};

} // namespace trust
