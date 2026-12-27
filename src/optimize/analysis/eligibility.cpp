#include "optimize/analysis/eligibility.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "optimize/analysis/inventory.hpp"
#include "optimize/analysis/report.hpp"
#include "utils/error.hpp"

#include <array>
#include <cstddef>
#include <string_view>
#include <utility>
#include <vector>

namespace trust::optimize {

Ineligibility declarationIneligibility(const FuncDecl& fn, const AttrPool& attrs, const std::set<DeclId>* publishedDecls) noexcept {
    const AstNodeAttr* attrNode = fn.as_attr();
    if (fn.bindsNativeCpp() || (attrNode != nullptr && attrNode->has_attr(attrs, attr::Export))) {
        return Ineligibility::kExternalAbi;
    }
    // Публикуемое заголовком объявление — внешний контракт (раздельная компиляция): факт
    // представления на него не пишется, даже если таблица передана кодогену.
    if (publishedDecls != nullptr && publishedDecls->count(fn.declId()) != 0) {
        return Ineligibility::kInterfacePublished;
    }
    if (fn.m_isOperator) {
        return Ineligibility::kOperator;
    }
    if (fn.m_templateParams.has_value()) {
        return Ineligibility::kTemplate;
    }
    return Ineligibility::kNone;
}

BodyIneligibility bodyIneligibility(const FunctionGroup& group, const std::vector<std::size_t>& positions) {
    EXPECT(group.signature() != nullptr && "body eligibility requires a resolved signature (grouping filters unresolved ones)");
    if (group.body() == nullptr) {
        return {.reason = Ineligibility::kNoDefinition};
    }
    const FunctionTypeData* signature = group.signature();
    if (signature->variadicType != INVALID_TYPE_ID || signature->paramPackType != INVALID_TYPE_ID) {
        return {.reason = Ineligibility::kPackShape};
    }
    // Пак/`...` уже отсечены выше; нерезолвленный обязательный параметр или аннотация без
    // материализованного типа на валидном прогоне — нарушение контракта (ICE).
    const FuncDecl& body = *group.body();
    std::size_t arity = 0;
    if (body.m_params.has_value()) {
        arity = body.m_params->size();
    }
    EXPECT(signature->paramTypes.size() == arity && "canonical signature arity must match the declaration's parameters (pack shapes are ineligible)");
    for (const std::size_t position : positions) {
        const Parameter* arg = ast::parameterAt(body, position);
        EXPECT(arg != nullptr && "untyped position must name a Parameter (AST contract)");
        EXPECT(!isVariadicParamMarker(arg) && !arg->isTypePack && "pack shapes are ineligible before positions are collected");
        EXPECT(arg->m_type == nullptr && "a valid semantic run materializes annotated parameter types");
        if (requiredText(*arg).empty()) {
            return {.reason = Ineligibility::kUnnamedParameter, .position = position};
        }
    }
    return {};
}

std::string_view ineligibilityReason(Ineligibility reason) {
    static constexpr auto kReasons = std::to_array<std::string_view>({
#define INELIGIBILITY_TEXT(name, text) text,
        INELIGIBILITY_LIST(INELIGIBILITY_TEXT)
#undef INELIGIBILITY_TEXT
    });
    const std::size_t index = static_cast<std::size_t>(reason);
    EXPECT(index < kReasons.size() && "unknown ineligibility reason: the enum is the closed set");
    EXPECT(!kReasons[index].empty() && "kNone has no reason text");
    return kReasons[index];
}

namespace {

/// Позиции нетипизированных параметров из канонической сигнатуры — ЕДИНСТВЕННОЕ вычисление.
/// Список строится по владельцу сигнатуры: усечение по AST-арности запрещено — несовпадение арности
/// это нарушение контракта, а не повод молча потерять позиции (`admitDeclaration` проверяет
/// равенство арности EXPECT-ом; для жёстко недопустимых групп отсутствующая AST-позиция просто
/// пропускается в диагностике).
[[nodiscard]] std::vector<std::size_t> untypedPositionsOf(const FunctionGroup& group) {
    EXPECT(group.signature() != nullptr && "grouping filters unresolved signatures");
    const std::vector<TypeId>& paramTypes = group.signature()->paramTypes;
    std::vector<std::size_t> out;
    for (std::size_t k = 0; k < paramTypes.size(); ++k) {
        if (isUntypedPosition(paramTypes[k])) {
            out.push_back(k);
        }
    }
    return out;
}

/// Жёсткое ограничение (ABI/интерфейс/оператор/шаблон/пак/нет тела/нет имени/непрозрачное тело):
/// политика порога к нему НЕ применяется — решение стадия принять не может. Причина — в точке.
void reportHardConstraint(const FunctionGroup& group, const std::vector<std::size_t>& positions, DiagnosticEngine& diag, const Options& options,
                          std::string_view why) {
    const FuncDecl& repr = group.representativeOf();
    for (const std::size_t position : positions) {
        if (const Parameter* arg = ast::parameterAt(repr, position)) {
            reportWidenAudit(diag, options, arg->range(), ReprLevel::Any, why);
        }
    }
}

} // namespace

void admitDeclaration(FunctionGroup& group, const AttrPool& attrs, const std::set<DeclId>* publishedDecls, DiagnosticEngine& diag, const Options& options) {
    // Кандидаты в де-эрэйз считаются ОДИН раз и становятся фактом политики только при допуске:
    // у недопущенной группы состояние «кандидаты есть» не имеет смысла.
    std::vector<std::size_t> positions = untypedPositionsOf(group);
    // Условия объявления действуют на ВСЕ узлы: первая причина — единственная для сообщения.
    for (const FuncDecl* node : group.m_decl.nodes) {
        const Ineligibility reason = declarationIneligibility(*node, attrs, publishedDecls);
        if (reason != Ineligibility::kNone) {
            reportHardConstraint(group, positions, diag, options, ineligibilityReason(reason));
            return;
        }
    }
    const BodyIneligibility shape = bodyIneligibility(group, positions);
    if (shape.reason != Ineligibility::kNone) {
        if (shape.position.has_value()) {
            // Позиционная причина сообщается в своей точке; позиция проверена `bodyIneligibility`.
            EXPECT(group.m_decl.body != nullptr && "a positional body ineligibility requires the group body");
            const Parameter* arg = ast::parameterAt(*group.m_decl.body, *shape.position);
            EXPECT(arg != nullptr && "a positional body ineligibility must name an argument of the body");
            reportWidenAudit(diag, options, arg->range(), ReprLevel::Any, ineligibilityReason(shape.reason));
        } else {
            reportHardConstraint(group, positions, diag, options, ineligibilityReason(shape.reason));
        }
        return;
    }
    // Пустой набор кандидатов — «решать нечего», не отказ: группа допущена, но работы нет.
    group.m_policy.candidatePositions = std::move(positions);
    group.m_policy.admitted = true;
}

void admitUsage(FunctionGroup& group, const std::unordered_set<const AstNodeBase*>& referencedDecls, DiagnosticEngine& diag, const Options& options) {
    if (!group.m_policy.admitted || group.m_policy.candidatePositions.empty()) {
        return;
    }
    const UsageFacts& usage = group.m_usage;
    EXPECT(group.m_decl.body != nullptr && "usage policy requires the group body");
    std::vector<std::size_t> kept;
    for (const std::size_t position : group.m_policy.candidatePositions) {
        bool observed = false;
        bool hasDefault = false;
        for (const FuncDecl* node : group.m_decl.nodes) {
            const Parameter* param = ast::parameterAt(*node, position);
            EXPECT(param != nullptr && "nodes of one function must share parameter positions");
            observed = observed || referencedDecls.count(param) != 0;
            // Значение по умолчанию — тоже наблюдение: default эмитится своим типом, а не
            // представлением, поэтому де-эрэйз мог бы изменить значение или сломать C++.
            hasDefault = hasDefault || param->m_value != nullptr;
        }
        if (!observed && !hasDefault) {
            kept.push_back(position);
            continue;
        }
        const Parameter* arg = ast::parameterAt(*group.m_decl.body, position);
        EXPECT(arg != nullptr && "candidate position must exist in the body");
        if (observed) {
            reportWidenAudit(diag, options, arg->range(), ReprLevel::Any, "the parameter is observed in the body/contract/default value");
        } else {
            reportWidenAudit(diag, options, arg->range(), ReprLevel::Any,
                             "the parameter has a default value; the default is not part of the argument-type set");
        }
    }
    group.m_policy.candidatePositions = std::move(kept);
    if (group.m_policy.candidatePositions.empty()) {
        return; // все позиции выбыли — решать нечего (не отказ)
    }
    // Непрозрачное тело (C++-вставка): имена внутри неё стадия не наблюдает — решение принять
    // нельзя, порог политики не применяется. Предикат вычисляется в точке политики (хранимого
    // «opaque»-факта нет): только для групп, у которых ещё остались кандидаты.
    if (bodyHasCppEmbed(*group.m_decl.body)) {
        group.m_policy.admitted = false;
        reportWidenAudit(diag, options, group.m_decl.body->range(), ReprLevel::Any, ineligibilityReason(Ineligibility::kOpaqueCppBody));
        return;
    }
    // Использование не в позиции callee (адрес, `@[matcher@]`, захват лямбды): сайты вызова
    // ненаблюдаемы; это тоже жёсткое ограничение, а не выбор политики.
    if (usage.firstValueUse != nullptr) {
        const AstNodeBase& use = *usage.firstValueUse;
        group.m_policy.admitted = false;
        reportWidenAudit(diag, options, use.range(), ReprLevel::Any,
                         "the function is used indirectly (address/matcher/capture); call sites are not observable");
    }
}

} // namespace trust::optimize
