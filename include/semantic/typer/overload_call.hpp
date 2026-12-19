#pragma once

#include "semantic/diag.hpp"

// Единые хелперы РАЗРЕШЕНИЯ ПЕРЕГРУЗКИ ВЫЗОВА: сбор типов аргументов и разрешение с
// диагностикой для свободных функций, методов и operator().

#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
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

/// Один аргумент сайта вызова: все факты позиции в ОДНОЙ записи (R14) — тип (нативная
/// ref-as-value развёрнута к pointee), значение-узел и элемент-тип односимвольного строкового
/// литерала (tie-break Char/StrChar; INVALID — не такой литерал).
struct CallArgSite {
    TypeId type = INVALID_TYPE_ID;
    const AstNodeBase* node = nullptr;
    TypeId charLiteral = INVALID_TYPE_ID;
};

/// Элемент-тип односимвольного строкового литерала в позиции аргумента (INVALID — не такой литерал).
/// Единый владелец факта для tie-break'а Char/StrChar в ранжировании перегрузки; узел `CallArgument`
/// разворачивается в значение.
inline TypeId singleCharLiteralElementOfArg(AnalysisContext& actx, const AstNodeBase* node) {
    if (node == nullptr) {
        return INVALID_TYPE_ID;
    }
    const AstNodeBase* value = node;
    if (value->is<CallArgument>()) {
        value = static_cast<const CallArgument&>(*value).m_value.get();
        if (value == nullptr) {
            return INVALID_TYPE_ID;
        }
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

/// ЕДИНЫЙ сборщик аргументов сайта вызова (R14): одна запись на позицию; `CallArgument`
/// разворачивается в значение, отсутствующий узел → INVALID (any-подобный).
[[nodiscard]] inline std::vector<CallArgSite> collectCallArgSites(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    std::vector<CallArgSite> out;
    out.reserve(raw.size());
    for (const auto& a : raw) {
        CallArgSite site;
        const AstNodeBase* node = a.get();
        if (node != nullptr) {
            const AstNodeBase* value = node;
            if (value->is<CallArgument>()) {
                value = static_cast<const CallArgument&>(*value).m_value.get();
            }
            site.node = value;
            site.type = value != nullptr ? nativeRefOperandValue(actx.registry(), actx.facts().exprType(*value)) : INVALID_TYPE_ID;
            site.charLiteral = singleCharLiteralElementOfArg(actx, value);
        }
        out.push_back(site);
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

/// Проверка привязки не-const нативной ссылки (`@[reftype("ref")@] T`): временный/const
/// аргумент запрещён семантически (C++-ошибка не должна всплывать только в целевом C++).
inline void checkNonConstNativeRefArguments(AnalysisContext& actx, const CallExpr& call, TypeId signature) {
    if (signature == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = actx.registry();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(signature));
    if (fd == nullptr) {
        return;
    }
    // Канонический порядок аргументов: `boundArguments` (binding именованных/default-аргументов уже
    // применён) либо синтаксический `m_args`, если binding не применялся. Параметры объявления
    // идут с позиции 0 (неявный объект в `boundArguments` не входит).
    const std::size_t argCount = ast::argumentCount(call);
    const std::size_t count = std::min(fd->paramTypes.size(), argCount);
    for (std::size_t i = 0; i < count; ++i) {
        const TypeId pt = reg.store().desugaredTypeId(fd->paramTypes[i]);
        const std::optional<RefType> paramRef = typeRefOf(pt);
        if (!paramRef.has_value() || !isLvalueNativeRefKind(*paramRef) || hasPointeeConstFlag(getTypeKind(pt))) {
            continue;
        }
        const std::size_t slot = i;
        const AstNodeBase* value = nullptr;
        const BoundArgument* bound = ast::boundArgumentAt(call, slot);
        if (bound != nullptr) {
            if (bound->defaultDecl.isValid()) {
                continue;
            }
            value = bound->value;
        } else if (call.m_args && i < call.m_args->size()) {
            const AstNodeBase* node = (*call.m_args)[i].get();
            if (node != nullptr && node->is<CallArgument>()) {
                value = static_cast<const CallArgument&>(*node).m_value.get();
            } else {
                value = node;
            }
        }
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
/// текст — для fix-it однозначимой неоднозначности (`:StrChar("a")` / `:Char(0x61)`, DEF-4).
struct CharLiteralArgSite {
    TypeId element = INVALID_TYPE_ID;
    MapperRange range;
    std::string literalText;
    bool hasValue = false; ///< false — аргумент не односимвольный строковый литерал
};

/// Разбор аргументов вызова в записи `CharLiteralArgSite` (по одной на аргумент; порядок = позиции).
inline std::vector<CharLiteralArgSite> callArgCharLiteralSites(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    std::vector<CharLiteralArgSite> out;
    for (const CallArgSite& arg : collectCallArgSites(actx, raw)) {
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
inline std::vector<CharLiteralArgSite> callArgCharLiteralSites(AnalysisContext& actx, const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return callArgCharLiteralSites(actx, call.m_args ? *call.m_args : kEmpty);
}

/// Единый список кандидатов перегрузки в диагностику (notes): формат и перечень — ОДИН владелец
/// для всех форм вызова (функция/метод/конструктор/оператор/статический член). `ambiguous` —
/// сигнатуры, конфликтующие в ранжировании (помечаются `[ambiguous]`).
inline void reportOverloadCandidates(AnalysisContext& actx, MapperRange range, std::span<const TypeId> sigs, std::string_view what,
                                     std::span<const TypeId> ambiguous = {}) {
    const TypeReadModel& reg = actx.registry().read();
    const auto isAmbiguous = [&](TypeId sig) {
        return std::any_of(ambiguous.begin(), ambiguous.end(), [&](TypeId a) { return reg.identity().sameSemanticType(a, sig); });
    };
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
        if (isAmbiguous(sig)) {
            message += " [ambiguous]";
        }
        actx.ctx().diag().reportNote(range, "{}", message);
    }
}

/// Прикрепить fix-it к ambiguous-диагностике односимвольного литерала (DEF-4): если среди
/// конфликтующих кандидатов на позицию литерала есть char-семья и строковая семья того же
/// элемента — предлагаются явные `:Str...("a")` и `:Char(0x61)`.
inline void attachCharLiteralAmbiguityFixits(AnalysisContext& actx, DiagnosticEntry* entry, std::span<const TypeId> sigs, std::span<const TypeId> ambiguous,
                                             std::span<const CharLiteralArgSite> sites) {
    if (entry == nullptr || sites.empty() || sigs.empty()) {
        return;
    }
    const TypeReadModel& reg = actx.registry().read();
    const auto isAmbiguous = [&](TypeId sig) {
        return std::any_of(ambiguous.begin(), ambiguous.end(), [&](TypeId a) { return reg.identity().sameSemanticType(a, sig); });
    };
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
            if (!isAmbiguous(sig)) {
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

/// Тексты неуспеха принадлежат ФОРМЕ вызова (`[]`, `()`, статический член); разрешение общее.
/// `uninstantiable` - набор содержит неинстанцируемую сигнатуру (native-template с несколькими
/// типовыми параметрами). `ambiguousCount` - к тексту амбигуа дописывается число кандидатов.
struct CallFailureText {
    std::string ambiguous;
    std::string noMatch;
    std::string uninstantiable;
    bool ambiguousCount = false;
};

} // namespace trust
