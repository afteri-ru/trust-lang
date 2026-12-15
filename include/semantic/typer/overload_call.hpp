#include "semantic/diag.hpp"

#pragma once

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

/// Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`) в позиции аргумента ведёт себя как ЗНАЧЕНИЕ
/// (C++-совместимо): тип разворачивается к pointee. Прочие ссылочные виды — как есть (требуют `*`).
inline TypeId nativeRefOperandValue(const TypeSystem& reg, TypeId t) {
    if (t == INVALID_TYPE_ID || typeRefOf(t) != RefType::kRef) {
        return t;
    }
    const QualType pointee = reg.read().store().getPointeeType(QualType::fromTypeId(t));
    return pointee.isValid() ? pointee.getTypeId() : t;
}

/// Типы аргументов вызова ПОЗИЦИОННО: `CallArgument` → тип его значения (named-аргумент), прочий
/// узел → тип выражения (`exprType`). Отсутствующий узел → INVALID (any-подобный).
inline std::vector<TypeId> callArgTypes(AnalysisContext& actx, const CallExpr& call) {
    std::vector<TypeId> argTypes;
    if (!call.m_args) {
        return argTypes;
    }
    argTypes.reserve(call.m_args->size());
    for (const auto& a : *call.m_args) {
        if (!a) {
            argTypes.push_back(INVALID_TYPE_ID);
        } else if (a->is<CallArgument>()) {
            const auto& an = static_cast<const CallArgument&>(*a);
            argTypes.push_back(an.m_value ? nativeRefOperandValue(actx.registry(), actx.facts().exprType(*an.m_value)) : INVALID_TYPE_ID);
        } else {
            argTypes.push_back(nativeRefOperandValue(actx.registry(), actx.facts().exprType(*a)));
        }
    }
    return argTypes;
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

/// Значения аргументов вызова (CallArgument разворачивается в m_value) — для target-directed
/// адаптации литералов-массивов при ранжировании перегрузок.
inline std::vector<const AstNodeBase*> callArgValueNodes(const CallExpr& call) {
    std::vector<const AstNodeBase*> out;
    if (!call.m_args) {
        return out;
    }
    out.reserve(call.m_args->size());
    for (const auto& a : *call.m_args) {
        const AstNodeBase* value = a.get();
        if (value != nullptr && value->is<CallArgument>()) {
            value = static_cast<const CallArgument*>(value)->m_value.get();
        }
        out.push_back(value);
    }
    return out;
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
    // Канонический порядок аргументов: `boundArgs` (binding именованных/default-аргументов уже
    // применён) либо синтаксический `m_args`, если binding не применялся.
    const std::size_t argCount = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args ? call.m_args->size() : 0);
    const std::size_t count = std::min(fd->paramTypes.size(), argCount);
    for (std::size_t i = 0; i < count; ++i) {
        const TypeId pt = reg.store().desugaredTypeId(fd->paramTypes[i]);
        if (typeRefOf(pt) != RefType::kRef || hasPointeeConstFlag(getTypeKind(pt))) {
            continue;
        }
        const AstNodeBase* value = nullptr;
        const BoundArgument* bound = ast::boundArgumentAt(call, i);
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
inline std::vector<TypeId> adaptedCandidateArgTypes(const TypeReadModel& reg, TypeId sig, std::span<const TypeId> argTypes,
                                                    const std::vector<const AstNodeBase*>& argNodes) {
    std::vector<TypeId> out(argTypes.begin(), argTypes.end());
    if (argNodes.empty()) {
        return out;
    }
    const TypeId sigCanon = reg.store().desugaredTypeId(sig);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sigCanon);
    if (fd == nullptr) {
        return out;
    }
    const std::size_t n = std::min(argNodes.size(), out.size());
    for (std::size_t i = 0; i < n; ++i) {
        const AstNodeBase* node = argNodes[i];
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

/// Элемент-тип односимвольного строкового литерала в позиции аргумента (INVALID — не такой литерал).
/// Единый владелец факта для tie-break'а Char/StrChar в ранжировании перегрузки; узел `CallArgument`
/// разворачивается в значение (как `callArgTypes`).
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

/// Параллельно `callArgTypes`: элемент-тип односимвольного строкового литерала на позицию.
inline std::vector<TypeId> callArgCharLiterals(AnalysisContext& actx, const CallExpr& call) {
    std::vector<TypeId> out;
    if (!call.m_args) {
        return out;
    }
    out.reserve(call.m_args->size());
    for (const auto& a : *call.m_args) {
        out.push_back(singleCharLiteralElementOfArg(actx, a.get()));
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
inline std::vector<CharLiteralArgSite> callArgCharLiteralSites(AnalysisContext& actx, const CallExpr& call) {
    std::vector<CharLiteralArgSite> out;
    if (!call.m_args) {
        return out;
    }
    out.reserve(call.m_args->size());
    const TypeReadModel& reg = actx.registry().read();
    for (const auto& a : *call.m_args) {
        CharLiteralArgSite site;
        const AstNodeBase* value = a.get();
        if (value != nullptr && value->is<CallArgument>()) {
            value = static_cast<const CallArgument&>(*value).m_value.get();
        }
        if (value != nullptr && is_string_literal_kind(value->kind())) {
            const auto cls = classifyStringLiteral(static_cast<const Literal&>(*value), reg, actx.ctx().target());
            if (cls.has_value() && cls->count == 1) {
                site.element = cls->element;
                site.range = value->range();
                site.literalText = std::string(requiredText(*value));
                site.hasValue = true;
            }
        }
        out.push_back(std::move(site));
    }
    return out;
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

/// Записать флаг односимвольного литерала в аргументы кандидата (по позиции).
inline void applyCharLiteralFlags(OverloadCandidate& candidate, std::span<const TypeId> charLiterals) {
    const std::size_t n = std::min(charLiterals.size(), candidate.arguments.size());
    for (std::size_t i = 0; i < n; ++i) {
        candidate.arguments[i].charLiteralElement = charLiterals[i];
    }
}

/// Разрешить перегрузку набора `sigs` по `argTypes`. При неуспехе - ЯВНАЯ диагностика
/// (`what` - человекочитаемое описание вызываемого, напр. "function 'f'", "method 'f' of type 'T'").
/// Возвращает выбранную сигнатуру либо INVALID_TYPE_ID (диагностика уже выдана).
/// `what` - по значению: вызывающий обычно передаёт `std::format(...)` (временный объект).
inline OverloadResolution resolveCallOverload(AnalysisContext& actx, std::span<const TypeId> sigs, std::span<const TypeId> argTypes, MapperRange range,
                                              std::string what, std::span<const TypeId> charLiterals = {}, std::span<const CharLiteralArgSite> charSites = {},
                                              const std::vector<const AstNodeBase*>& argNodes = {}) {
    TypeSystem& reg = actx.registry();
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, adaptedCandidateArgTypes(reg.read(), sig, argTypes, argNodes), 0, false, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen != INVALID_TYPE_ID) {
        return r;
    }
    DiagnosticEntry* entry = nullptr;
    if (!r.ambiguous.empty()) {
        entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, what, r.ambiguous.size());
        attachCharLiteralAmbiguityFixits(actx, entry, sigs, r.ambiguous, charSites);
    } else if (r.failure == OverloadResolution::Failure::PackWithoutTemplate) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallToRequires, range, what);
    } else {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, range, what, argTypes.size());
    }
    reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
    return r;
}

/// Расширенный вариант: разрешение с унификацией типовых параметров.
/// Возвращает объявленную сигнатуру, инстанцированный return и привязки (для кодогена).
inline OverloadResolution resolveCallOverloadWithTemplates(AnalysisContext& actx, std::span<const TypeId> sigs, std::span<const TypeId> argTypes,
                                                           MapperRange range, std::string what, std::span<const TypeId> charLiterals = {},
                                                           std::span<const CharLiteralArgSite> charSites = {},
                                                           const std::vector<const AstNodeBase*>& argNodes = {}) {
    TypeSystem& reg = actx.registry();
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, adaptedCandidateArgTypes(reg.read(), sig, argTypes, argNodes), 0, true, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen != INVALID_TYPE_ID && r.effectiveSig != INVALID_TYPE_ID) {
        return r;
    }
    if (!r.ambiguous.empty()) {
        DiagnosticEntry* entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, what, r.ambiguous.size());
        attachCharLiteralAmbiguityFixits(actx, entry, sigs, r.ambiguous, charSites);
        reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
        return r;
    }
    if (r.failure == OverloadResolution::Failure::Conflict) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameter, range, what);
    } else if (r.failure == OverloadResolution::Failure::Unbound) {
        const std::string param = r.failedParam != INVALID_TYPE_ID ? std::string(reg.read().store().templateParamName(r.failedParam)) : std::string{};
        if (semantic::isTypeSetParam(reg.read(), r.failedParam)) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceThe, range, what);
        } else if (!param.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameterFor, range, param, what);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParametersFor, range, what);
        }
    } else if (r.failure == OverloadResolution::Failure::BoundViolation) {
        const std::string param = r.failedParam != INVALID_TYPE_ID ? std::string(reg.read().store().templateParamName(r.failedParam)) : std::string{};
        if (!r.failureDetail.empty()) {
            // Причина сгенерирована предикатом границы (какого члена/типа не хватает) — печатаем её.
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, range, what, r.failureDetail);
        } else if (semantic::isTypeSetParam(reg.read(), r.failedParam)) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentType, range, what);
        } else if (!param.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgumentDoes, range, param, what);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgument, range, what);
        }
    } else if (r.failure == OverloadResolution::Failure::ReturnPack) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInstantiate, range, what);
    } else if (r.failure == OverloadResolution::Failure::PackWithoutTemplate) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallToRequires, range, what);
    } else {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, range, what, argTypes.size());
    }
    reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
    return r;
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

/// Диагностика НЕУСПЕХА позиционного разрешения по форме вызова: форменные тексты (ambiguous/noMatch)
/// из `text`; диагностики ВЫВОДА типовых параметров — общие (как у свободных generic-функций).
/// `templateAware` — включена унификация типовых параметров (generic `[]`/`()`); `what` — описание
/// вызываемого для диагностик вывода. ЕДИНЫЙ репортёр для `resolveCallablePositional` и операторного
/// `resolveUserOperator`.
inline void reportPositionalFailure(AnalysisContext& actx, MapperRange range, const OverloadResolution& r, const CallFailureText& text, bool templateAware,
                                    std::string_view what, std::span<const TypeId> sigs = {}, std::span<const CharLiteralArgSite> charSites = {}) {
    TypeSystem& reg = actx.registry();
    if (!r.ambiguous.empty()) {
        DiagnosticEntry* entry = nullptr;
        if (text.ambiguousCount) {
            entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMatching, range, text.ambiguous, r.ambiguous.size());
        } else {
            entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError1, range, text.ambiguous);
        }
        attachCharLiteralAmbiguityFixits(actx, entry, sigs, r.ambiguous, charSites);
        reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
        return;
    }
    if (templateAware && r.failure == OverloadResolution::Failure::Conflict) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameter, range, what);
    } else if (templateAware && r.failure == OverloadResolution::Failure::Unbound) {
        const std::string param = r.failedParam != INVALID_TYPE_ID ? std::string(reg.read().store().templateParamName(r.failedParam)) : std::string{};
        if (!param.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameterFor, range, param, what);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParametersFor, range, what);
        }
    } else if (templateAware && r.failure == OverloadResolution::Failure::BoundViolation) {
        if (!r.failureDetail.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, range, what, r.failureDetail);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgument, range, what);
        }
    } else if (templateAware && r.failure == OverloadResolution::Failure::ReturnPack) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInstantiate, range, what);
    } else {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError2, range, text.noMatch);
    }
    reportOverloadCandidates(actx, range, sigs, what, r.ambiguous);
}

/// ПОЗИЦИОННОЕ разрешение набора сигнатур (без binding) с ЭФФЕКТИВНОЙ сигнатурой результата
/// (для не-generic совпадает с объявленной); nullopt — выбора нет (диагностика выдана).
/// `templateAware` — унификация типовых параметров; `what` — описание для диагностик вывода.
inline std::optional<TypeId> resolveCallablePositional(AnalysisContext& actx, std::span<const TypeId> sigs, std::span<const TypeId> argTypes, MapperRange range,
                                                       const CallFailureText& text, bool templateAware = false, std::string what = {},
                                                       std::span<const TypeId> charLiterals = {}, std::span<const CharLiteralArgSite> charSites = {},
                                                       const std::vector<const AstNodeBase*>& argNodes = {}) {
    TypeSystem& reg = actx.registry();
    if (std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError3, range, text.uninstantiable);
        return std::nullopt;
    }
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, adaptedCandidateArgTypes(reg.read(), sig, argTypes, argNodes), 0, templateAware, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen == INVALID_TYPE_ID) {
        reportPositionalFailure(actx, range, r, text, templateAware, what, sigs, charSites);
        return std::nullopt;
    }
    const TypeId effective = (r.effectiveSig != INVALID_TYPE_ID) ? r.effectiveSig : r.chosen;
    EXPECT(reg.read().store().getTypeDataAs<FunctionTypeData>(effective) != nullptr && "resolveCallablePositional: chosen signature must be a function type");
    return effective;
}

/// Тихий выбор конструктора record-класса по позиционным аргументам: возвращает выбранную
/// ЭФФЕКТИВНУЮ сигнатуру и цели приведения аргументов. Нет подходящего конструктора — пустой
/// результат (диагностику не выдаёт: решение о конструкции/агрегатной инициализации остаётся
/// за вызывающим; при !empty конструкция однозначно является вызовом конструктора).
struct ResolvedRecordConstructor {
    TypeId signature = INVALID_TYPE_ID;
    std::vector<TypeId> argCasts;
    std::vector<TypeId> candidateSignatures;
    bool ambiguous = false;
};

inline ResolvedRecordConstructor resolveRecordConstructorSilent(AnalysisContext& actx, const RecordDecl& rec, std::span<const TypeId> argTypes,
                                                                std::span<const TypeId> charLiterals = {},
                                                                const std::vector<const AstNodeBase*>& argNodes = {}) {
    ResolvedRecordConstructor result;
    const std::vector<AstNodePtr>* members = rec.body();
    if (members == nullptr) {
        return result;
    }
    const std::string_view recName = rec.text();
    TypeSystem& reg = actx.registry();
    std::vector<OverloadCandidate> candidates;
    for (const auto& member : *members) {
        if (!member || member->kind() != ParserToken::Kind::FuncDecl) {
            continue;
        }
        const auto& fn = static_cast<const FuncDecl&>(*member);
        if (fn.text() != recName) {
            continue;
        }
        const TypeId sig = actx.types().buildFuncType(fn);
        if (sig == INVALID_TYPE_ID) {
            continue;
        }
        const TypeId canon = reg.read().store().desugaredTypeId(sig);
        const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(canon);
        if (fd == nullptr || fd->paramTypes.size() != argTypes.size()) {
            continue; // default/named binding конструкторов не поддержан — не подменяем
        }
        candidates.push_back(OverloadCandidate{sig, adaptedCandidateArgTypes(reg.read(), sig, argTypes, argNodes), 0, false, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
        result.candidateSignatures.push_back(sig);
    }
    if (candidates.empty()) {
        return result;
    }
    const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen == INVALID_TYPE_ID) {
        result.ambiguous = !r.ambiguous.empty();
        return result;
    }
    const TypeId effective = (r.effectiveSig != INVALID_TYPE_ID) ? r.effectiveSig : r.chosen;
    const auto* fd = reg.read().store().getTypeDataAs<FunctionTypeData>(reg.read().store().desugaredTypeId(effective));
    if (fd == nullptr) {
        return result;
    }
    result.signature = effective;
    result.argCasts.assign(fd->paramTypes.begin(), fd->paramTypes.end());
    return result;
}

} // namespace trust
