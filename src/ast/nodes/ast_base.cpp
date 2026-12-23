#include "ast/nodes/diag.hpp"

// Out-of-line часть иерархии AstNodeBase: базовые классы узла (AstNodeBase/AstNodeAttr/HasText),
// коллекционные узлы (Sequence/ScopeBlock/ModuleNode), trust-контракты
// (TrustContract/TrustElem) и разбор атрибута @[...@]. Один TU: "база + базовые узлы".
#include "ast/ast_nodes.hpp"
#include "ast/nodes/ast_helpers.hpp"
#include "ast/nodes/attr_parser.hpp"
#include "ast/term_to_ast.hpp"
#include "ast/token_type.hpp"
#include "ast/trust_prop.hpp"
#include "ast/nodes/contract_term.hpp"
#include "attrs/attr_pool.hpp"
#include "diag/base_diags.hpp"
#include "diag/diag.hpp"
#include "syntax/term/term.h"
#include "utils/error.hpp"
#include <string>
namespace trust {

Sequence::Sequence(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: AstNodeAttr(k, term) {
    EXPECT(term && "Sequence term-constructor requires a source Term");
    isConjunctGroup = term->m_isConjunctGroup;
    if (ctx) {
        convertChildren(*ctx, term, m_body);
    }
}

ScopeBlock::ScopeBlock(TermPtr term, ConvertServices* ctx)
: WithText<Sequence>(ParserToken::Kind::ScopeBlock, term, ctx) {
}

ArgRefExpr::ArgRefExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, ctx) {
    EXPECT(term && "ArgRefExpr term-constructor requires a source Term");
    EXPECT(k == ParserToken::Kind::ArgRefExpr && "ArgRefExpr must have Kind::ArgRefExpr");
    if (ctx != nullptr) {
        assignNameFromRaw(*this, *this, k, term->getText(), &ctx->attrs());
    }
    const std::string_view spelling = text();
    EXPECT(spelling.size() >= 2 && spelling.front() == '$' && spelling[1] >= '0' && spelling[1] <= '9' && "ArgRefExpr: system argument must be '$N'");
    uint32_t value = 0;
    for (std::size_t i = 1; i < spelling.size(); ++i) {
        EXPECT(spelling[i] >= '0' && spelling[i] <= '9' && "ArgRefExpr: '$N' must contain digits only");
        value = value * 10u + static_cast<uint32_t>(spelling[i] - '0');
    }
    argIndex = value;
}

void Sequence::dumpBody(std::string& result, const std::vector<AstNodePtr>& body, size_t indent, size_t child_indent) {
    if (body.empty()) {
        return;
    }
    result += "\n";
    for (size_t i = 0; i < body.size(); i++) {
        result += std::string(indent, ' ');
        if (body[i]) {
            result += body[i]->dump(child_indent);
        }
        if (i + 1 < body.size()) {
            result += "\n";
        }
    }
}

Parameter::Parameter(TermPtr term, AstNodePtr type, AstNodePtr value, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::Parameter, term, NoTextTag{})
, m_type(std::move(type))
, m_value(std::move(value)) {
    EXPECT(term && "Parameter term-constructor requires a source Term");
    assignNameFromRaw(*this, *this, ParserToken::Kind::Parameter, declNameFromTerm(term), pool);
    isTypePack = term->m_isPack;
}

Parameter::Parameter(ParserToken::Kind /*k*/, TermPtr term, ConvertServices* ctx)
: Parameter(term, nullptr, nullptr, ctx ? &ctx->attrs() : nullptr) {
    if (ctx && term) {
        if (term->m_type) {
            m_type = convertChild(*ctx, term->m_type);
        } else if (term->m_right && term->m_right->m_type) {
            m_type = convertChild(*ctx, term->m_right->m_type);
        }
        if (term->getTermID() == trust::TermID::ARGUMENT && term->m_right) {
            m_value = convertChild(*ctx, term->m_right);
        }
    }
}

Parameter::Parameter(std::string name, AstNodePtr type, AstNodePtr value, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::Parameter)
, m_type(std::move(type))
, m_value(std::move(value)) {
    const std::string_view raw = name;
    EXPECT((pool != nullptr || raw.empty() || raw.back() != '^' || raw == "$^") && "manual Parameter name with '^' requires AttrPool to apply attr::Const");
    assignNameFromRaw(*this, *this, ParserToken::Kind::Parameter, raw, pool);
}

std::string Parameter::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    if (isTypePack) {
        result += "...";
    }
    dumpLabeled(result, indent, "type", m_type);
    dumpLabeled(result, indent, "value", m_value);
    return result;
}

TemplateParam::TemplateParam(TermPtr term, AstNodePtr type, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::TemplateParam, term, NoTextTag{})
, m_type(std::move(type)) {
    EXPECT(term && "TemplateParam term-constructor requires a source Term");
    assignNameFromRaw(*this, *this, ParserToken::Kind::TemplateParam, declNameFromTerm(term), pool);
    isTypePack = term->m_isPack;
}

TemplateParam::TemplateParam(ParserToken::Kind /*k*/, TermPtr term, ConvertServices* ctx)
: TemplateParam(term, nullptr, ctx ? &ctx->attrs() : nullptr) {
    if (ctx && term && term->m_type) {
        m_type = convertChild(*ctx, term->m_type);
    }
}

TemplateParam::TemplateParam(std::string name, AstNodePtr type, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::TemplateParam)
, m_type(std::move(type)) {
    const std::string_view raw = name;
    EXPECT((pool != nullptr || raw.empty() || raw.back() != '^' || raw == "$^") && "manual TemplateParam name with '^' requires AttrPool to apply attr::Const");
    assignNameFromRaw(*this, *this, ParserToken::Kind::TemplateParam, raw, pool);
}

std::string TemplateParam::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    if (isTypePack) {
        result += "...";
    }
    dumpLabeled(result, indent, "type", m_type);
    return result;
}

Capture::Capture(TermPtr term, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::Capture, term, NoTextTag{}) {
    EXPECT(term && "Capture term-constructor requires a source Term");
    assignNameFromRaw(*this, *this, ParserToken::Kind::Capture, declNameFromTerm(term), pool);
}

Capture::Capture(ParserToken::Kind /*k*/, TermPtr term, ConvertServices* ctx)
: Capture(term, ctx ? &ctx->attrs() : nullptr) {
}

Capture::Capture(std::string name, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::Capture) {
    assignNameFromRaw(*this, *this, ParserToken::Kind::Capture, name, pool);
}

std::string Capture::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    if (m_refCapture) {
        result += " &";
    }
    return result;
}

CallArgument::CallArgument(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, NoTextTag{}) {
    EXPECT(term && "CallArgument term-constructor requires a source Term");
    EXPECT((k == ParserToken::Kind::PositionalArgument || k == ParserToken::Kind::NamedArgument) &&
           "CallArgument must have PositionalArgument/NamedArgument kind");
    assignNameFromRaw(*this, *this, k, declNameFromTerm(term), ctx ? &ctx->attrs() : nullptr);
    if (ctx && term) {
        if (term->m_type) {
            m_type = convertChild(*ctx, term->m_type);
        } else if (term->m_right && term->m_right->m_type) {
            m_type = convertChild(*ctx, term->m_right->m_type);
        }
        if (term->getTermID() == trust::TermID::ARGUMENT && term->m_right) {
            m_value = convertChild(*ctx, term->m_right);
        }
    }
}

CallArgument::CallArgument(std::string name, AstNodePtr value, AttrPool* pool)
: WithText<AstNodeAttr>(name.empty() ? ParserToken::Kind::PositionalArgument : ParserToken::Kind::NamedArgument)
, m_value(std::move(value)) {
    const std::string_view raw = name;
    EXPECT((pool != nullptr || raw.empty() || raw.back() != '^' || raw == "$^") && "manual CallArgument name with '^' requires AttrPool to apply attr::Const");
    assignNameFromRaw(*this, *this, kind(), raw, pool);
}

std::string CallArgument::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    dumpLabeled(result, indent, "type", m_type);
    dumpLabeled(result, indent, "value", m_value);
    return result;
}

ElementMember::ElementMember(TermPtr term, AstNodePtr type, AstNodePtr value, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::DictElement, term, NoTextTag{})
, m_type(std::move(type))
, m_value(std::move(value)) {
    EXPECT(term && "ElementMember term-constructor requires a source Term");
    assignNameFromRaw(*this, *this, ParserToken::Kind::DictElement, declNameFromTerm(term), pool);
}

ElementMember::ElementMember(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, NoTextTag{})
, m_type(nullptr)
, m_value(nullptr) {
    EXPECT(term && "ElementMember term-constructor requires a source Term");
    EXPECT((k == ParserToken::Kind::DictElement || k == ParserToken::Kind::EnumMember || k == ParserToken::Kind::VariantMember) &&
           "ElementMember must have DictElement/EnumMember/VariantMember kind");
    assignNameFromRaw(*this, *this, k, declNameFromTerm(term), ctx ? &ctx->attrs() : nullptr);
    if (ctx && term) {
        if (term->m_type) {
            m_type = convertChild(*ctx, term->m_type);
        } else if (term->m_right && term->m_right->m_type) {
            m_type = convertChild(*ctx, term->m_right->m_type);
        }
        if (term->getTermID() == trust::TermID::ARGUMENT && term->m_right) {
            m_value = convertChild(*ctx, term->m_right);
        }
    }
}

ElementMember::ElementMember(std::string name, AstNodePtr type, AstNodePtr value, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::DictElement)
, m_type(std::move(type))
, m_value(std::move(value)) {
    const std::string_view raw = name;
    EXPECT((pool != nullptr || raw.empty() || raw.back() != '^' || raw == "$^") && "manual ElementMember name with '^' requires AttrPool to apply attr::Const");
    assignNameFromRaw(*this, *this, kind(), raw, pool);
}

std::string ElementMember::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    dumpLabeled(result, indent, "type", m_type);
    dumpLabeled(result, indent, "value", m_value);
    return result;
}

TypeSetMember::TypeSetMember(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, NoTextTag{}) {
    EXPECT(term && "TypeSetMember term-constructor requires a source Term");
    EXPECT((k == ParserToken::Kind::TypeSetMember) && "TypeSetMember must have kind TypeSetMember");
    assignNameFromRaw(*this, *this, k, declNameFromTerm(term), ctx ? &ctx->attrs() : nullptr);
    if (ctx && term) {
        m_type = term->m_type ? convertChild(*ctx, term->m_type) : (term->m_right ? convertChild(*ctx, term->m_right) : nullptr);
    }
}

TypeSetMember::TypeSetMember(std::string sign, AstNodePtr type, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::TypeSetMember, std::string_view{sign})
, m_type(std::move(type)) {
    (void)pool;
}

std::string TypeSetMember::dump(size_t indent) const {
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    dumpLabeled(result, indent, "type", m_type);
    return result;
}

TypeInfoExpr::TypeInfoExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, ctx) {
    EXPECT((k == ParserToken::Kind::TypeInfoRef) && "TypeInfoExpr must have kind TypeInfoRef");
}

TypeInfoExpr::TypeInfoExpr(std::string name, TypeId refType, AttrPool* pool)
: WithText<AstNodeAttr>(ParserToken::Kind::TypeInfoRef)
, referentTypeId(refType) {
    (void)pool;
    setTextInterned(name);
}

std::string TypeInfoExpr::dump(size_t indent) const {
    return detail::dumpQuotedName(kind(), text(), indent);
}

ContextTypeValue::ContextTypeValue(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, ctx) {
    EXPECT((k == ParserToken::Kind::ContextTypeValue) && "ContextTypeValue must have kind ContextTypeValue");
}

std::string ContextTypeValue::dump(size_t indent) const {
    return detail::dumpQuotedName(kind(), text(), indent);
}

SystemRefExpr::SystemRefExpr(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: WithText<AstNodeAttr>(k, term, ctx) {
    EXPECT((k == ParserToken::Kind::LastResultRef || k == ParserToken::Kind::ParentRef || k == ParserToken::Kind::ArgsDictRef) &&
           "SystemRefExpr must have LastResultRef/ParentRef/ArgsDictRef kind");
}

std::string SystemRefExpr::dump(size_t indent) const {
    return detail::dumpQuotedName(kind(), text(), indent);
}

std::string Sequence::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpBody(result, m_body, indent, indent + 2);
    return result;
}

std::string ScopeBlock::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    if (!text().empty()) {
        result += text();
    }
    dumpBody(result, m_body, indent, indent + 2);
    return result;
}

std::string ModuleNode::dump(size_t indent) const {
    // Паттерн ScopeBlock::dump: заголовок (kind) + имя, затем дети ОДИН раз.
    // НЕ используем Sequence::dump - он уже печатает m_body (иначе было бы дважды).
    std::string result = detail::dumpQuotedName(kind(), text(), indent);
    dumpBody(result, m_body, indent, indent + 2);
    return result;
}

// Поля узла: из Term извлекается ТОЛЬКО range (текст читает WithText/HasText).
AstNodeBase::AstNodeBase(ParserToken::Kind k, TermPtr term)
: m_kind(k)
, m_range(term ? term->m_mapperRange : MapperRange{}) {
}

// HasText: единственная точка чтения текста Term (как есть, без нормализации).
// Терм обязателен: узел-носитель без источника текста - нарушение инварианта kind->класс
// (написание задаётся либо Term, либо явным текстом/manual-конструктором, см. WithText).
HasText::HasText(TermPtr term) {
    EXPECT(term && "text carrier requires a source Term (use an explicit-text ctor instead)");
    setTextInterned(term->getText());
}

std::string AstNodeBase::dump(size_t indent) const {
    std::string result(indent, ' ');
    result += ParserToken::name(kind());
    dumpContractList(result, indent, m_trust);
    return result;
}

bool AstNodeAttr::has_attr(const AttrPool& pool, std::string_view name) const {
    auto id = pool.lookup(name);
    if (!id.has_value()) {
        return false;
    }
    return has_attr(id.value());
}

// AstNodeAttr::setAttrArgs / attr_args - аргументы атрибута (напр. @[link("m")@] → ["m"]).
// Хранятся по индексу атрибута в пуле (id & kAttrIndexMask).

void AstNodeAttr::setAttrArgs(AttrId id, std::vector<std::string> args) {
    const AttrId key = id & detail::kAttrIndexMask;
    m_attrArgs[key] = std::move(args);
}

const std::vector<std::string>* AstNodeAttr::attr_args(AttrId id) const noexcept {
    const AttrId key = id & detail::kAttrIndexMask;
    auto it = m_attrArgs.find(key);
    if (it == m_attrArgs.end()) {
        return nullptr;
    }
    return &it->second;
}

std::string AstNodeAttr::dump(size_t indent) const {
    return AstNodeBase::dump(indent);
}

// AstNodeBase::trustContracts / hasTrustProperty - типизированный доступ к m_trust ([fact.owner]).
// Фильтрация только TrustContract-узлов (без RTTI) - единый источник для потребителей.

std::vector<const TrustContract*> AstNodeBase::trustContracts() const {
    std::vector<const TrustContract*> result;
    result.reserve(m_trust.size());
    for (const auto& t : m_trust) {
        EXPECT(t && "AstNodeBase::m_trust must not contain null entries");
        EXPECT(t->is<TrustContract>() && "AstNodeBase::m_trust must contain only TrustContract nodes");
        result.push_back(t->as<TrustContract>());
    }
    return result;
}

std::vector<TrustContract*> AstNodeBase::trustContracts() {
    std::vector<TrustContract*> result;
    result.reserve(m_trust.size());
    for (const auto& t : m_trust) {
        EXPECT(t && "AstNodeBase::m_trust must not contain null entries");
        EXPECT(t->is<TrustContract>() && "AstNodeBase::m_trust must contain only TrustContract nodes");
        result.push_back(t->as<TrustContract>());
    }
    return result;
}

bool AstNodeBase::hasTrustProperty(PropertyKind kind) const {
    for (const auto& t : m_trust) {
        EXPECT(t && "AstNodeBase::m_trust must not contain null entries");
        EXPECT(t->is<TrustContract>() && "AstNodeBase::m_trust must contain only TrustContract nodes");
        if (t->as<TrustContract>()->kind == kind) {
            return true;
        }
    }
    return false;
}

std::optional<AttrId> parseAttr(ConvertServices& ctx, MapperRange range, std::string_view name, std::optional<std::vector<std::string_view>> params) {

    if (name.empty()) {
        ctx.diag().reportError(trust::ast::ErrorId::AstExpected, range);
        return std::nullopt;
    }

    // Look up existing attribute
    auto existing_id = ctx.attrs().lookup(name);
    if (existing_id.has_value()) {
        // If parameters are supplied, validate them against the registered defaults.
        if (params.has_value()) {
            const Attr& attr = ctx.attrs().get(*existing_id);
            if (!attr.matches_params(*params)) {
                ctx.diag().reportError(trust::ast::ErrorId::AstAttribute, range, name);
                return std::nullopt;
            }
        }
        return existing_id;
    }

    // Attribute not found - do NOT register a new one. Severity-controlled diagnostic:
    // -Wunknown-attributes (default Error; silence with =ignore). Если опция не зарегистрирована
    // (например parse-only путь без регистрации базовых диагностик) - жёсткий Error.
    if (ctx.opts().isRegisteredByName(diagName(diag::DiagId::UnknownAttribute))) {
        ctx.report(range, diag::DiagId::UnknownAttribute, "unknown attribute '{}'", name);
    } else {
        ctx.diag().reportError(trust::ast::ErrorId::AstUnknown, range, name);
    }
    return std::nullopt;
}

TrustContract::TrustContract(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: AstNodeBase(k, term) {
    if (term && term->m_left && !term->m_left->getText().empty()) {
        // `@{ kind --> expr @}`: m_left = идентификатор kind (резолв из фиксированного набора).
        kind = parsePropertyKind(term->m_left->getText()).value_or(PropertyKind::kUnknown);
    }
    if (ctx && term && term->m_right) {
        m_expr = convertChild(*ctx, term->m_right);
    }
}

std::string TrustContract::dump(size_t indent) const {
    std::string result = AstNodeBase::dump(indent);
    if (kind != PropertyKind::kUnknown) {
        result += " kind=";
        result += propertyKindName(kind);
    }
    dumpLabeled(result, indent, "expr", m_expr);
    return result;
}

TrustElem::TrustElem(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: AstNodeBase(k, term) {
    if (term && term->m_left && !term->m_left->getText().empty()) {
        kind = parseContractTerm(term->m_left->getText()).value_or(ContractTermKind::kUnknown);
    }
    if (ctx && term) {
        // Аргументы `@( term, args... @)` хранятся в m_args (ArgsList, из args-терма грамматики).
        if (term->m_args) {
            for (const auto& a : *term->m_args) {
                if (a.second) {
                    m_args.push_back(convertChild(*ctx, a.second));
                }
            }
        }
    }
}

std::string TrustElem::dump(size_t indent) const {
    std::string result = AstNodeBase::dump(indent);
    result += " term=";
    result += contractTermName(kind);
    for (const auto& a : m_args) {
        result += "\n";
        result += std::string(indent + 1, ' ');
        result += "arg: ";
        result += a ? a->dump(indent + 1) : "<null>";
    }
    return result;
}
} // namespace trust
