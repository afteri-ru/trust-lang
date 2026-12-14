#include "semantic/diag.hpp"

#pragma once

// Единые хелперы РАЗРЕШЕНИЯ ПЕРЕГРУЗКИ ВЫЗОВА: сбор типов аргументов и разрешение с
// диагностикой для свободных функций, методов и operator().

#include "ast/ast_nodes.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/typer/template_param.hpp"
#include "types/call.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Типы аргументов вызова ПОЗИЦИОННО: `ArgNode` → тип его значения (named-аргумент), прочий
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
        } else if (a->kind() == ParserToken::Kind::ArgNode) {
            const auto& an = static_cast<const ArgNode&>(*a);
            argTypes.push_back(an.m_value ? actx.facts().exprType(*an.m_value) : INVALID_TYPE_ID);
        } else {
            argTypes.push_back(actx.facts().exprType(*a));
        }
    }
    return argTypes;
}

/// Элемент-тип односимвольного строкового литерала в позиции аргумента (INVALID — не такой литерал).
/// Единый владелец факта для tie-break'а Char/StrChar в ранжировании перегрузки; узел `ArgNode`
/// разворачивается в значение (как `callArgTypes`).
inline TypeId singleCharLiteralElementOfArg(AnalysisContext& actx, const AstNodeBase* node) {
    if (node == nullptr) {
        return INVALID_TYPE_ID;
    }
    const AstNodeBase* value = node;
    if (value->kind() == ParserToken::Kind::ArgNode) {
        value = static_cast<const ArgNode&>(*value).m_value.get();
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
                                              std::string what, std::span<const TypeId> charLiterals = {}) {
    TypeSystem& reg = actx.registry();
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, std::vector<TypeId>(argTypes.begin(), argTypes.end()), 0, false, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen != INVALID_TYPE_ID) {
        return r;
    }
    if (!r.ambiguous.empty()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, what, r.ambiguous.size());
    } else if (r.failure == OverloadResolution::Failure::PackWithoutTemplate) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallToRequires, range, what);
    } else {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, range, what, argTypes.size());
    }
    return r;
}

/// Расширенный вариант: разрешение с унификацией типовых параметров.
/// Возвращает объявленную сигнатуру, инстанцированный return и привязки (для кодогена).
inline OverloadResolution resolveCallOverloadWithTemplates(AnalysisContext& actx, std::span<const TypeId> sigs, std::span<const TypeId> argTypes,
                                                           MapperRange range, std::string what, std::span<const TypeId> charLiterals = {}) {
    TypeSystem& reg = actx.registry();
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, std::vector<TypeId>(argTypes.begin(), argTypes.end()), 0, true, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen != INVALID_TYPE_ID && r.effectiveSig != INVALID_TYPE_ID) {
        return r;
    }
    if (!r.ambiguous.empty()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, range, what, r.ambiguous.size());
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
                                    std::string_view what) {
    TypeSystem& reg = actx.registry();
    if (!r.ambiguous.empty()) {
        if (text.ambiguousCount) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMatching, range, text.ambiguous, r.ambiguous.size());
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError1, range, text.ambiguous);
        }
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
}

/// ПОЗИЦИОННОЕ разрешение набора сигнатур (без binding) с ЭФФЕКТИВНОЙ сигнатурой результата
/// (для не-generic совпадает с объявленной); nullopt — выбора нет (диагностика выдана).
/// `templateAware` — унификация типовых параметров; `what` — описание для диагностик вывода.
inline std::optional<TypeId> resolveCallablePositional(AnalysisContext& actx, std::span<const TypeId> sigs, std::span<const TypeId> argTypes, MapperRange range,
                                                       const CallFailureText& text, bool templateAware = false, std::string what = {},
                                                       std::span<const TypeId> charLiterals = {}) {
    TypeSystem& reg = actx.registry();
    if (std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError3, range, text.uninstantiable);
        return std::nullopt;
    }
    std::vector<OverloadCandidate> candidates;
    candidates.reserve(sigs.size());
    for (const TypeId sig : sigs) {
        candidates.push_back(OverloadCandidate{sig, std::vector<TypeId>(argTypes.begin(), argTypes.end()), 0, templateAware, false});
        applyCharLiteralFlags(candidates.back(), charLiterals);
    }
    const OverloadResolution r = resolveCall({reg.read(), reg.interner()}, candidates);
    if (r.chosen == INVALID_TYPE_ID) {
        reportPositionalFailure(actx, range, r, text, templateAware, what);
        return std::nullopt;
    }
    const TypeId effective = (r.effectiveSig != INVALID_TYPE_ID) ? r.effectiveSig : r.chosen;
    EXPECT(reg.read().store().getTypeDataAs<FunctionTypeData>(effective) != nullptr && "resolveCallablePositional: chosen signature must be a function type");
    return effective;
}

} // namespace trust
