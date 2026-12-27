#include "semantic/diag.hpp"

#include "semantic/decl/attr_applicability.hpp"

#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "ast/enum_variant_decl.hpp"
#include "ast/token_base.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "target/cpp_standard.hpp"
#include "target/cpp_include.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace trust {
namespace semantic {

namespace {

constexpr std::uint64_t bit(AttrCarrier carrier) noexcept {
    return attrCarrierBit(carrier);
}

/// Максимальное выравнивание `@[aligned(N)@]`: 2^28 — предел объектного файла g++ из целевой
/// матрицы (clang допускает 2^32); большее значение даёт невалидный целевой C++.
constexpr std::uint64_t kMaxAlignment = std::uint64_t{1} << 28;

using Bits = std::uint64_t;

bool carrierAllowed(std::string_view name, AttrCarrier carrier) noexcept {
    const BuiltinAttrRule* rule = builtinAttrRule(name);
    return rule != nullptr && (rule->m_carriers & bit(carrier)) != 0;
}

const AstNodeAttr* firstCarrierWith(const AttrPool& pool, const AstNodeBase* const* carriers, std::size_t count, std::string_view name) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        const AstNodeBase* node = carriers[i];
        if (node == nullptr) {
            continue;
        }
        const AstNodeAttr* attr_node = node->as_attr();
        if (attr_node == nullptr) {
            continue;
        }
        auto attr_id = pool.lookup(name);
        if (attr_id.has_value() && attr_node->has_attr(*attr_id)) {
            return attr_node;
        }
    }
    return nullptr;
}

bool parsePositivePowerOfTwo(std::string_view text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t parsed = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (ec != std::errc{} || end != text.data() + text.size() || parsed == 0) {
        return false;
    }
    if ((parsed & (parsed - 1)) != 0) {
        return false;
    }
    value = parsed;
    return true;
}

bool validVisibility(std::string_view value) {
    return value == "default" || value == "hidden" || value == "protected" || value == "internal";
}

void checkArgument(Context& ctx, const BuiltinAttrRule& rule, const AstNodeAttr& node) {
    if (rule.m_argKind == AttrArgKind::None) {
        return;
    }
    const std::string* arg = firstAttrArg(ctx.attrs(), node, rule.m_name);
    const auto kReportMissing = [&](std::string_view what) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeRequires, node.range(), rule.m_name, what);
    };
    switch (rule.m_argKind) {
    case AttrArgKind::Section:
        if (arg == nullptr || arg->empty()) {
            kReportMissing("non-empty string argument");
        }
        break;
    case AttrArgKind::Visibility:
        if (arg == nullptr || arg->empty()) {
            kReportMissing("visibility argument ('default'|'hidden'|'protected'|'internal')");
        } else if (!validVisibility(*arg)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeArgument, node.range(), rule.m_name, *arg);
        }
        break;
    case AttrArgKind::Alignment: {
        if (arg == nullptr || arg->empty()) {
            kReportMissing("positive power-of-two byte count");
            break;
        }
        std::uint64_t value = 0;
        if (!parsePositivePowerOfTwo(*arg, value)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeRequiresPositive, node.range(), rule.m_name, *arg);
        } else if (value > kMaxAlignment) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttribute, node.range(), rule.m_name, *arg, kMaxAlignment);
        }
        break;
    }
    case AttrArgKind::CppStandard: {
        const std::optional<AttrId> id = ctx.attrs().lookup(rule.m_name);
        const std::vector<std::string>* args = id.has_value() ? node.attr_args(*id) : nullptr;
        if (args == nullptr || args->empty() || args->at(0).empty()) {
            const std::string expected = "C++ standard argument (" + cppStandardSpellingList() + ")";
            kReportMissing(expected);
            break;
        }
        for (const std::string& value : *args) {
            if (!value.empty() && !parseCppStandard(value).has_value()) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeArgument, node.range(), rule.m_name, value);
                break;
            }
        }
        break;
    }
    case AttrArgKind::None:
        break;
    }
}

void reportConflict(Context& ctx, const AstNodeAttr& node, std::string_view first, std::string_view second) {
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributes, node.range(), first, second);
}

} // namespace

const char* attrCarrierName(AttrCarrier carrier) noexcept {
    return ::trust::attrCarrierName(carrier);
}

std::optional<std::string_view> functionalAttributeOf(const AttrPool& pool, const AstNodeBase& node) {
    const auto* attrNode = node.as_attr();
    if (attrNode == nullptr) {
        return std::nullopt;
    }
    for (const BuiltinAttrRule& rule : builtinAttrRules()) {
        if (!rule.m_functional) {
            continue;
        }
        if (const auto id = pool.lookup(rule.m_name); id.has_value() && attrNode->has_attr(*id)) {
            return rule.m_name;
        }
    }
    return std::nullopt;
}

void checkFunctionalAttributeCarrier(Context& ctx, const AstNodeBase& node) {
    const std::optional<std::string_view> name = functionalAttributeOf(ctx.attrs(), node);
    if (!name.has_value()) {
        return;
    }
    // Носитель может быть лямбдой/переменной/параметром/типом/захватом: все они не являются
    // именованной функцией и не имеют C++-носителя для функционального атрибута.
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeApplies, node.range(), *name);
}

void checkAttrApplicability(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, AttrCarrier carrier) {
    const AttrPool& pool = ctx.attrs();
    std::vector<const AstNodeBase*> nodes;
    nodes.reserve(carriers.size());
    for (const AstNodeBase* node : carriers) {
        if (node != nullptr) {
            nodes.push_back(node);
        }
    }
    if (nodes.empty()) {
        return;
    }
    bool any_attrs = false;
    for (const AstNodeBase* node : nodes) {
        const AstNodeAttr* attr_node = node->as_attr();
        if (attr_node != nullptr && !attr_node->attrs().empty()) {
            any_attrs = true;
            break;
        }
    }
    if (!any_attrs) {
        return;
    }
    const Bits kAllowedForCarrier = bit(carrier);
    // Атрибуты одной позиции могут лежать на нескольких узлах-носителях; проверка и
    // диагностика — ОДИН раз на атрибут (первый носитель).
    for (const BuiltinAttrRule& rule : builtinAttrRules()) {
        const AstNodeAttr* carrier_node = firstCarrierWith(pool, nodes.data(), nodes.size(), rule.m_name);
        if (carrier_node == nullptr) {
            continue;
        }
        // `@[export("TAG")@]` на объявлении enum задаёт C-тег типа (не символ) — допустимо
        // (у enum C-представление выводится из типа значений; нецелый valueType отвергает анализатор).
        if (rule.m_name == attr::Export && carrier == AttrCarrier::Type) {
            bool isEnumDecl = false;
            for (const AstNodeBase* node : nodes) {
                if (node != nullptr && node->kind() == ParserToken::Kind::DictLiteral) {
                    if (enumVariantDeclKindOf(static_cast<const DictLiteralNode&>(*node)) == EnumVariantDeclKind::Enum) {
                        isEnumDecl = true;
                        break;
                    }
                }
            }
            if (isEnumDecl) {
                continue;
            }
        }
        // Синтетический узел (`$^`-capture и подобные) не является пользовательским объявлением:
        // перенесённый на него `Const` — внутренний маркер, а не атрибут исходного текста.
        if (carrier == AttrCarrier::LiteralElement && rule.m_name == attr::Const && carrier_node->range().isInvalid()) {
            continue;
        }
        if ((rule.m_carriers & kAllowedForCarrier) == 0) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDoes, carrier_node->range(), rule.m_name, ::trust::attrCarrierName(carrier));
            continue;
        }
        checkArgument(ctx, rule, *carrier_node);
    }

    // Взаимоисключающие пары — только когда обе стороны применимы к носителю: иначе уже выдана
    // диагностика неприменимости и конфликт был бы дублем.
    const auto kConflict = [&](std::string_view first, std::string_view second) {
        if (!carrierAllowed(first, carrier) || !carrierAllowed(second, carrier)) {
            return;
        }
        const AstNodeAttr* any = firstCarrierWith(pool, nodes.data(), nodes.size(), first);
        if (any != nullptr && firstCarrierWith(pool, nodes.data(), nodes.size(), second) != nullptr) {
            reportConflict(ctx, *any, first, second);
        }
    };
    kConflict(attr::Likely, attr::Unlikely);
    kConflict(attr::AlwaysInline, attr::NoInline);
    kConflict(attr::Inline, attr::NoInline);
    kConflict(attr::Packed, attr::Aligned);
    kConflict(attr::Hot, attr::Cold);

    // `@[include@]` валидируется по аргументу здесь (единая точка для всех носителей):
    // единая точка для ВСЕХ носителей (функция/переменная/нативный класс/область имён). Открытый
    // разделитель без закрывающего (`<vector`, `"foo`) - ошибка ввода, а не «голое имя».
    if (const std::optional<AttrId> includeId = pool.lookup(attr::Include); includeId.has_value()) {
        for (const AstNodeBase* node : nodes) {
            const AstNodeAttr* attr_node = node != nullptr ? node->as_attr() : nullptr;
            if (attr_node == nullptr || !attr_node->has_attr(*includeId)) {
                continue;
            }
            const std::vector<std::string>* args = attr_node->attr_args(*includeId);
            if (args == nullptr) {
                continue;
            }
            for (const std::string& header : *args) {
                if (includeArgumentIsMalformed(header)) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticInclude, node->range(), header);
                } else if (looksLikeCppStandard(header) && !parseCppStandard(header).has_value()) {
                    // Спецификатор окна стандарта с НЕизвестным написанием (`c++99`) — ошибка, а не
                    // молчаливое имя заголовка (`#include "c++99"`).
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticInclude, node->range(), header);
                }
            }
        }
    }
}

bool isScopeLevelAttribute(std::string_view name) noexcept {
    const BuiltinAttrRule* rule = builtinAttrRule(name);
    return rule != nullptr && rule->m_scopeLevel;
}

void checkScopeAttributes(Context& ctx, const AstNodeBase& scopeNode, bool namespaceScope) {
    const AstNodeAttr* node = scopeNode.as_attr();
    if (node == nullptr || node->attrs().empty()) {
        return;
    }
    const AttrPool& pool = ctx.attrs();
    for (const AttrId id : node->attrs()) {
        const std::string_view name = pool.get_name(id);
        if (namespaceScope && isScopeLevelAttribute(name)) {
            continue;
        }
        // Атрибуты уровня области — include/link/cpp_std; всё прочее описывает конкретное
        // объявление. На не-namespace блоке (label `ns { ... }`) запрещены и они.
        const char* carrier = namespaceScope ? "a namespace scope (only @[include@], @[link@] and @[cpp_std@] apply there)"
                                             : "a non-namespace block scope (place @[include@]/@[link@]/@[cpp_std@] before a namespace block 'ns:: { ... }')";
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDoes, scopeNode.range(), name, carrier);
    }
}

bool methodDeclaresVirtual(const AttrPool& attrs, const AstNodeAttr& node) {
    return node.has_attr(attrs, attr::Virtual) || node.has_attr(attrs, attr::Override) || node.has_attr(attrs, attr::Final);
}

} // namespace semantic
} // namespace trust