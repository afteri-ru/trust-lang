#include "trust_import/extract.hpp"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/AST/RawCommentList.h"
#include "clang/AST/Type.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/ExceptionSpecificationType.h"
#include "clang/Basic/OperatorKinds.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/Job.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"

#include "trust_import/naming.hpp"
#include "trust_import/types.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust_import {
namespace {

/// Диагностическая строка для типа, который язык не может выразить.
std::string unmappable(std::string_view what, std::string_view cpp_type) {
    return "cannot import " + std::string(what) + ": C++ type '" + std::string(cpp_type) + "' has no TrustLang representation";
}

bool isInsideRequestedNamespace(std::string_view qualified_name, const std::vector<std::string>& namespaces) {
    if (namespaces.empty()) {
        return true;
    }
    for (const std::string& entry : namespaces) {
        if (qualified_name == entry) {
            return true;
        }
        if (qualified_name.size() > entry.size() && qualified_name.starts_with(entry) && qualified_name.compare(entry.size(), 2, "::") == 0) {
            return true;
        }
    }
    return false;
}

std::string printedType(clang::QualType type) {
    return type.getAsString();
}

using TypeMapper = std::optional<std::string> (*)(std::string_view);

std::optional<std::string> mapType(clang::QualType type, TypeMapper mapper) {
    const std::string canonical = type.getCanonicalType().getAsString();
    if (const std::optional<std::string> mapped = mapper(canonical)) {
        return mapped;
    }
    return mapper(printedType(type));
}

std::string_view trimmedText(std::string_view text) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

bool isTemplateParameter(std::string_view text, const std::vector<std::string>& parameters) {
    return std::find(parameters.begin(), parameters.end(), text) != parameters.end();
}

std::optional<std::string> mapTemplateText(std::string_view text, const std::vector<std::string>& parameters) {
    std::string_view rest = trimmedText(text);
    if (isTemplateParameter(rest, parameters)) {
        return std::string(rest);
    }
    bool pointee_const = false;
    while (rest.starts_with("const ")) {
        pointee_const = true;
        rest.remove_prefix(6);
        rest = trimmedText(rest);
    }
    if (!rest.empty() && rest.back() == '&') {
        rest.remove_suffix(1);
        rest = trimmedText(rest);
        if (isTemplateParameter(rest, parameters)) {
            return "@[reftype(\"ref\")@] " + std::string(rest);
        }
        return std::nullopt;
    }
    if (!rest.empty() && rest.back() == '*') {
        rest.remove_suffix(1);
        rest = trimmedText(rest);
        if (isTemplateParameter(rest, parameters)) {
            const std::string target = pointee_const ? std::string(rest) + "^" : std::string(rest);
            return "@[reftype(\"ptr\")@] " + target;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<std::string> mapTypeInContext(clang::QualType type, TypeMapper mapper, const std::vector<std::string>& parameters) {
    if (!parameters.empty()) {
        for (const std::string& text : {printedType(type), type.getCanonicalType().getAsString()}) {
            if (const std::optional<std::string> mapped = mapTemplateText(text, parameters)) {
                return mapped;
            }
        }
    }
    return mapType(type, mapper);
}

std::string canonicalPath(std::string_view path) {
    llvm::SmallString<256> resolved;
    if (llvm::sys::fs::real_path(path, resolved)) {
        return std::string(path);
    }
    return resolved.str().str();
}

void collectTypeDecls(clang::QualType type, std::vector<const clang::NamedDecl*>& decls, std::set<const clang::Type*>& visited) {
    if (type.isNull()) {
        return;
    }
    const clang::Type* raw = type.getTypePtr();
    if (raw == nullptr || !visited.insert(raw).second) {
        return;
    }
    const clang::QualType unqualified = type.getUnqualifiedType();
    if (const auto* typedef_type = unqualified->getAs<clang::TypedefType>()) {
        decls.push_back(typedef_type->getDecl());
        collectTypeDecls(typedef_type->getDecl()->getUnderlyingType(), decls, visited);
        return;
    }
    if (const auto* record_type = unqualified->getAs<clang::RecordType>()) {
        decls.push_back(record_type->getDecl());
        return;
    }
    if (const auto* enum_type = unqualified->getAs<clang::EnumType>()) {
        decls.push_back(enum_type->getDecl());
        return;
    }
    if (const auto* specialized = unqualified->getAs<clang::TemplateSpecializationType>()) {
        if (const clang::TemplateDecl* templ = specialized->getTemplateName().getAsTemplateDecl()) {
            decls.push_back(templ);
        }
        for (const clang::TemplateArgument& argument : specialized->template_arguments()) {
            if (argument.getKind() == clang::TemplateArgument::Type) {
                collectTypeDecls(argument.getAsType(), decls, visited);
            }
        }
        return;
    }
    if (const auto* substituted = unqualified->getAs<clang::SubstTemplateTypeParmType>()) {
        collectTypeDecls(substituted->getReplacementType(), decls, visited);
        return;
    }
    if (const auto* pointer = unqualified->getAs<clang::PointerType>()) {
        collectTypeDecls(pointer->getPointeeType(), decls, visited);
        return;
    }
    if (const auto* reference = unqualified->getAs<clang::ReferenceType>()) {
        collectTypeDecls(reference->getPointeeType(), decls, visited);
        return;
    }
    if (const auto* array = unqualified->getAsArrayTypeUnsafe()) {
        collectTypeDecls(array->getElementType(), decls, visited);
        return;
    }
    if (const auto* paren = unqualified->getAs<clang::ParenType>()) {
        collectTypeDecls(paren->getInnerType(), decls, visited);
    }
}

std::string normalizeCommentText(llvm::StringRef raw) {
    std::string result;
    llvm::StringRef text = raw;
    while (!text.empty()) {
        const std::size_t line_end = text.find('\n');
        llvm::StringRef line = line_end == llvm::StringRef::npos ? text : text.substr(0, line_end);
        if (!line.empty() && line.back() == '\r') {
            line = line.drop_back();
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line = line.drop_front();
        }
        if (line.starts_with("///") || line.starts_with("//!")) {
            line = line.drop_front(3);
        } else if (line.starts_with("//")) {
            line = line.drop_front(2);
        } else if (line.starts_with("/**") || line.starts_with("/*!")) {
            line = line.drop_front(3);
        } else if (line.starts_with("/*")) {
            line = line.drop_front(2);
        }
        if (line.starts_with("<")) {
            line = line.drop_front(1);
        }
        if (!line.empty() && line.front() == ' ') {
            line = line.drop_front(1);
        }
        if (line.ends_with("*/")) {
            line = line.drop_back(2);
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
            line = line.drop_back();
        }
        if (line.starts_with("*")) {
            line = line.drop_front(1);
            if (!line.empty() && line.front() == ' ') {
                line = line.drop_front(1);
            }
        }
        if (!line.empty()) {
            if (!result.empty()) {
                result.push_back('\n');
            }
            result.append(line.str());
        }
        if (line_end == llvm::StringRef::npos) {
            break;
        }
        text = text.drop_front(line_end + 1);
    }
    return result;
}

bool hasTrustAttribute(const std::vector<TrustAttribute>& attributes, std::string_view name) {
    return std::any_of(attributes.begin(), attributes.end(), [name](const TrustAttribute& attribute) { return attribute.m_name == name; });
}

void addTrustAttribute(std::vector<TrustAttribute>& attributes, std::string_view name) {
    if (!hasTrustAttribute(attributes, name)) {
        attributes.push_back(TrustAttribute{std::string(name)});
    }
}

std::string_view shortTrustName(std::string_view qualified_name) {
    const std::size_t split = qualified_name.rfind("::");
    return split == std::string_view::npos ? qualified_name : qualified_name.substr(split + 2);
}

std::string lowerAscii(std::string_view text) {
    std::string result(text);
    for (char& character : result) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
    }
    return result;
}

bool looksLikeViewOrIteratorName(std::string_view name) {
    const std::string lower = lowerAscii(name);
    return lower.find("iterator") != std::string::npos || lower.find("cursor") != std::string::npos || lower.find("view") != std::string::npos ||
           lower.find("span") != std::string::npos || lower.starts_with("iter") || lower == "iterator";
}

bool isPointerOrReferenceType(std::string_view trust_type) {
    return trust_type.find("@[reftype(\"ptr\")@]") != std::string::npos || trust_type.find("@[reftype(\"ref\")@]") != std::string::npos ||
           trust_type.find("@[reftype(\"rref\")@]") != std::string::npos || trust_type.find("@[reftype(\"ptrptr\")@]") != std::string::npos;
}

bool isViewProducerName(std::string_view name) {
    const std::string lower = lowerAscii(name);
    return lower == "begin" || lower == "end" || lower == "rbegin" || lower == "rend" || lower == "cbegin" || lower == "cend" || lower == "crbegin" ||
           lower == "crend" || lower == "data" || lower == "c_str" || lower == "chars" || lower == "cursor" || lower == "iter" || lower == "iterator";
}

void inferDependentAttributes(Entity& entity) {
    if (entity.m_kind == EntityKind::Class && looksLikeViewOrIteratorName(shortTrustName(entity.m_cpp_qualified_name))) {
        addTrustAttribute(entity.m_attributes, "dependent");
    }
    if (entity.m_kind == EntityKind::Function &&
        (isPointerOrReferenceType(entity.m_trust_return_type) || looksLikeViewOrIteratorName(shortTrustName(entity.m_trust_return_type)))) {
        addTrustAttribute(entity.m_attributes, "dependent");
    }
    for (MemberDecl& member : entity.m_members) {
        if (member.m_kind != MemberDecl::Kind::Method) {
            continue;
        }
        const bool returns_view = isPointerOrReferenceType(member.m_trust_type) || looksLikeViewOrIteratorName(shortTrustName(member.m_trust_type)) ||
                                  isViewProducerName(member.m_plain_name);
        if (returns_view) {
            addTrustAttribute(member.m_attributes, "dependent");
        }
    }
}

std::string_view trustOperatorSymbol(clang::OverloadedOperatorKind kind) {
    switch (kind) {
    case clang::OO_Subscript:
        return "[]";
    case clang::OO_Call:
        return "()";
    case clang::OO_EqualEqual:
        return "==";
    case clang::OO_ExclaimEqual:
        return "!=";
    case clang::OO_Less:
        return "<";
    case clang::OO_Greater:
        return ">";
    case clang::OO_LessEqual:
        return "<=";
    case clang::OO_GreaterEqual:
        return ">=";
    case clang::OO_Plus:
        return "+";
    case clang::OO_Minus:
        return "-";
    case clang::OO_Star:
        return "*";
    case clang::OO_Slash:
        return "/";
    case clang::OO_Percent:
        return "%";
    case clang::OO_PlusEqual:
        return "+=";
    case clang::OO_MinusEqual:
        return "-=";
    case clang::OO_StarEqual:
        return "*=";
    case clang::OO_SlashEqual:
        return "/=";
    case clang::OO_PercentEqual:
        return "%=";
    case clang::OO_PlusPlus:
        return "++";
    case clang::OO_MinusMinus:
        return "--";
    default:
        return {};
    }
}

std::string_view trustOperatorFunctionName(std::string_view symbol, std::size_t param_count) {
    const bool unary = param_count == 1;
    if (symbol == "==") {
        return "_eq_";
    }
    if (symbol == "!=") {
        return "_ne_";
    }
    if (symbol == "<") {
        return "_lt_";
    }
    if (symbol == ">") {
        return "_gt_";
    }
    if (symbol == "<=") {
        return "_le_";
    }
    if (symbol == ">=") {
        return "_ge_";
    }
    if (symbol == "[]") {
        return "_getitem_";
    }
    if (symbol == "()") {
        return "_call_";
    }
    if (symbol == "++") {
        return "_inc_";
    }
    if (symbol == "--") {
        return "_dec_";
    }
    if (symbol == "+") {
        return unary ? "_pos_" : "_add_";
    }
    if (symbol == "-") {
        return unary ? "_neg_" : "_sub_";
    }
    if (symbol == "*") {
        return unary ? "_deref_" : "_mul_";
    }
    if (symbol == "/") {
        return "_div_";
    }
    if (symbol == "%") {
        return "_mod_";
    }
    if (symbol == "+=") {
        return "_iadd_";
    }
    if (symbol == "-=") {
        return "_isub_";
    }
    if (symbol == "*=") {
        return "_imul_";
    }
    if (symbol == "/=") {
        return "_idiv_";
    }
    if (symbol == "%=") {
        return "_imod_";
    }
    return {};
}

bool isNoexceptFunction(const clang::FunctionDecl& function) {
    return clang::isNoexceptExceptionSpec(function.getExceptionSpecType());
}

/// Собирает параметры функции. Возвращает false, если хоть один параметр невыразим.
bool collectParams(const clang::FunctionDecl& function, std::vector<ParamDecl>& params, std::string& error,
                   const std::vector<std::string>& template_parameters = {}) {
    if (function.isVariadic()) {
        error = "cannot import '" + function.getQualifiedNameAsString() + "': C-variadic function has no TrustLang form";
        return false;
    }
    for (const clang::ParmVarDecl* parameter : function.parameters()) {
        if (parameter->hasDefaultArg()) {
            error = "cannot import '" + function.getQualifiedNameAsString() + "': default argument of parameter '" + parameter->getNameAsString() +
                    "' has no TrustLang representation";
            return false;
        }
        ParamDecl decl;
        decl.m_name = parameter->getNameAsString();
        if (decl.m_name.empty()) {
            decl.m_name = "arg" + std::to_string(params.size());
        }
        decl.m_cpp_type = printedType(parameter->getType());
        const std::optional<std::string> mapped = mapTypeInContext(parameter->getType(), trustParamTypeOf, template_parameters);
        if (!mapped.has_value()) {
            error = unmappable("parameter '" + decl.m_name + "'", decl.m_cpp_type);
            return false;
        }
        decl.m_trust_type = *mapped;
        params.push_back(std::move(decl));
    }
    return true;
}

std::string buildSignature(std::string_view name, const std::vector<ParamDecl>& params, bool is_const) {
    std::string signature(name);
    signature.push_back('(');
    for (std::size_t index = 0; index < params.size(); ++index) {
        if (index != 0) {
            signature += ", ";
        }
        signature += params[index].m_cpp_type;
    }
    signature.push_back(')');
    if (is_const) {
        signature += " const";
    }
    return signature;
}

CppAttribute normalizeAttribute(const clang::Attr& attr) {
    CppAttribute attribute;
    attribute.m_name = attr.getSpelling();
    if (clang::isa<clang::WarnUnusedResultAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::NoDiscard;
    } else if (clang::isa<clang::DeprecatedAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Deprecated;
    } else if (clang::isa<clang::UnusedAttr>(attr) && attribute.m_name == "maybe_unused") {
        attribute.m_kind = CppAttributeKind::MaybeUnused;
    } else if (clang::isa<clang::NoUniqueAddressAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::NoUniqueAddress;
    } else if (clang::isa<clang::NoReturnAttr>(attr) || clang::isa<clang::CXX11NoReturnAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::NoReturn;
    } else if (clang::isa<clang::OverrideAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Override;
    } else if (clang::isa<clang::FinalAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Final;
    } else if (clang::isa<clang::AlwaysInlineAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::AlwaysInline;
    } else if (clang::isa<clang::NoInlineAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::NoInline;
    } else if (clang::isa<clang::FlattenAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Flatten;
    } else if (clang::isa<clang::HotAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Hot;
    } else if (clang::isa<clang::ColdAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Cold;
    } else if (clang::isa<clang::UsedAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Used;
    } else if (clang::isa<clang::UnusedAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Unused;
    } else if (clang::isa<clang::VisibilityAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Visibility;
    } else if (clang::isa<clang::AlignedAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Aligned;
    } else if (clang::isa<clang::PackedAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Packed;
    } else if (clang::isa<clang::SectionAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Section;
    } else if (clang::isa<clang::FallThroughAttr>(attr) || attribute.m_name == "fallthrough") {
        attribute.m_kind = CppAttributeKind::Fallthrough;
    } else if (attribute.m_name == "assume") {
        attribute.m_kind = CppAttributeKind::Assume;
    } else if (attribute.m_name == "carries_dependency") {
        attribute.m_kind = CppAttributeKind::CarriesDependency;
    } else if (attribute.m_name == "indeterminate") {
        attribute.m_kind = CppAttributeKind::Indeterminate;
    } else if (clang::isa<clang::LikelyAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Likely;
    } else if (clang::isa<clang::UnlikelyAttr>(attr)) {
        attribute.m_kind = CppAttributeKind::Unlikely;
    }
    return attribute;
}

/// Обход AST одного прогона: отбирает объявления входного файла и строит сущности модели.
class ImportConsumer : public clang::ASTConsumer {
  public:
    ImportConsumer(const clang::SourceManager& sources, std::vector<std::string> namespaces, std::vector<Entity>& entities,
                   std::vector<AttributeFinding>& findings, std::vector<std::string> roots, std::string current_header)
    : m_sources(sources)
    , m_namespaces(std::move(namespaces))
    , m_entities(entities)
    , m_findings(findings)
    , m_current_header(std::move(current_header)) {
        if (roots.empty()) {
            roots.push_back(m_current_header);
        }
        for (const std::string& root : roots) {
            m_root_by_canonical.emplace(canonicalPath(root), root);
        }
    }

    void HandleTranslationUnit(clang::ASTContext& context) override {
        m_context = &context;
        for (const clang::Decl* decl : context.getTranslationUnitDecl()->decls()) {
            visitTopLevel(decl);
        }
    }

  private:
    void attachDocumentation(const clang::Decl& decl, std::string& leading, std::string& trailing) const {
        if (m_context == nullptr) {
            return;
        }
        const clang::RawComment* raw = m_context->getRawCommentForAnyRedecl(&decl);
        if (raw == nullptr) {
            return;
        }
        const std::string text = normalizeCommentText(raw->getRawText(m_sources));
        if (text.empty()) {
            return;
        }
        if (raw->isTrailingComment()) {
            trailing = text;
        } else {
            leading = text;
        }
    }
    bool isFromMainFile(const clang::Decl& decl) const {
        const clang::SourceLocation location = decl.getLocation();
        if (location.isInvalid()) {
            return false;
        }
        return m_sources.isInMainFile(m_sources.getExpansionLoc(location));
    }

    void addRequiredHeader(const std::string& header, Entity& entity) const {
        if (header.empty()) {
            return;
        }
        const bool present = std::any_of(entity.m_required_headers.begin(), entity.m_required_headers.end(),
                                         [&header](const HeaderRequirement& requirement) { return requirement.m_path == header; });
        if (!present) {
            entity.m_required_headers.push_back(HeaderRequirement{header, StandardRange{}});
        }
    }

    std::string rootHeaderOf(const clang::Decl& decl) const {
        const clang::SourceLocation location = m_sources.getExpansionLoc(decl.getLocation());
        if (location.isInvalid()) {
            return {};
        }
        const clang::FileID file = m_sources.getFileID(location);
        const auto entry = m_sources.getFileEntryRefForID(file);
        if (!entry) {
            return {};
        }
        const auto found = m_root_by_canonical.find(canonicalPath(entry->getName().str()));
        return found == m_root_by_canonical.end() ? std::string() : found->second;
    }

    void addHeadersForType(clang::QualType type, Entity& entity) const {
        std::vector<const clang::NamedDecl*> declarations;
        std::set<const clang::Type*> visited;
        collectTypeDecls(type, declarations, visited);
        for (const clang::NamedDecl* declaration : declarations) {
            if (declaration != nullptr) {
                addRequiredHeader(rootHeaderOf(*declaration), entity);
            }
        }
    }

    void addHeadersForFunction(const clang::FunctionDecl& function, Entity& entity) const {
        addHeadersForType(function.getReturnType(), entity);
        for (const clang::ParmVarDecl* parameter : function.parameters()) {
            addHeadersForType(parameter->getType(), entity);
        }
    }

    void appendAttribute(const CppAttribute& attribute, AttributeCarrier carrier, const clang::Decl& decl, const std::string& owner,
                         std::vector<TrustAttribute>* attributes) const {
        const AttributeDecision decision = decideAttribute(attribute, carrier);
        if (decision.m_support == AttributeSupport::Supported) {
            if (attributes != nullptr) {
                attributes->push_back(TrustAttribute{decision.m_trust_attribute});
            }
            return;
        }
        const clang::SourceLocation location = m_sources.getExpansionLoc(decl.getLocation());
        const clang::PresumedLoc presumed = location.isInvalid() ? clang::PresumedLoc() : m_sources.getPresumedLoc(location);
        AttributeFinding finding;
        finding.m_file = presumed.isValid() ? presumed.getFilename() : "<unknown>";
        finding.m_line = presumed.isValid() ? presumed.getLine() : 0;
        finding.m_column = presumed.isValid() ? presumed.getColumn() : 0;
        finding.m_entity = owner;
        finding.m_attribute = attribute.m_name;
        finding.m_reason = decision.m_reason;
        m_findings.push_back(std::move(finding));
    }

    void recordParameterAttributes(const clang::FunctionDecl& function, const std::string& owner) const {
        for (const clang::ParmVarDecl* parameter : function.parameters()) {
            recordAttributes(*parameter, AttributeCarrier::Parameter, owner + "::" + parameter->getNameAsString(), nullptr);
        }
    }

    void recordAttributes(const clang::Decl& decl, AttributeCarrier carrier, const std::string& owner, std::vector<TrustAttribute>* attributes) const {
        for (const clang::Attr* attribute : decl.attrs()) {
            if (attribute != nullptr) {
                appendAttribute(normalizeAttribute(*attribute), carrier, decl, owner, attributes);
            }
        }
        if (const auto* function = clang::dyn_cast<clang::FunctionDecl>(&decl)) {
            if (isNoexceptFunction(*function)) {
                CppAttribute no_except;
                no_except.m_kind = CppAttributeKind::NoExcept;
                no_except.m_name = "noexcept";
                appendAttribute(no_except, carrier, decl, owner, attributes);
            }
        }
        if (carrier == AttributeCarrier::NativeClassMethod) {
            if (const auto* method = clang::dyn_cast<clang::CXXMethodDecl>(&decl)) {
                if (method->isVirtual()) {
                    CppAttribute virtual_attribute;
                    virtual_attribute.m_kind = CppAttributeKind::Virtual;
                    virtual_attribute.m_name = "virtual";
                    appendAttribute(virtual_attribute, carrier, decl, owner, attributes);
                }
            }
        }
    }

    void visitTopLevel(const clang::Decl* decl) {
        if (decl == nullptr || !isFromMainFile(*decl)) {
            return;
        }
        switch (decl->getKind()) {
        case clang::Decl::Namespace:
            visitNamespace(*static_cast<const clang::NamespaceDecl*>(decl));
            return;
        case clang::Decl::CXXRecord:
            visitRecord(*static_cast<const clang::CXXRecordDecl*>(decl));
            return;
        case clang::Decl::Enum:
            visitEnum(*static_cast<const clang::EnumDecl*>(decl));
            return;
        case clang::Decl::Typedef:
        case clang::Decl::TypeAlias:
            visitTypedef(*static_cast<const clang::TypedefNameDecl*>(decl));
            return;
        case clang::Decl::Function:
        case clang::Decl::CXXMethod:
            visitFunction(*static_cast<const clang::FunctionDecl*>(decl));
            return;
        case clang::Decl::Var:
            visitVariable(*static_cast<const clang::VarDecl*>(decl));
            return;
        case clang::Decl::ClassTemplate:
            visitClassTemplate(*static_cast<const clang::ClassTemplateDecl*>(decl));
            return;
        case clang::Decl::FunctionTemplate:
            visitFunctionTemplate(*static_cast<const clang::FunctionTemplateDecl*>(decl));
            return;
        default:
            return;
        }
    }

    void visitNamespace(const clang::NamespaceDecl& namespace_decl) {
        if (namespace_decl.isAnonymousNamespace()) {
            return;
        }
        for (const clang::Decl* nested : namespace_decl.decls()) {
            if (nested == nullptr || !isFromMainFile(*nested)) {
                continue;
            }
            const auto* record = clang::dyn_cast<clang::CXXRecordDecl>(nested);
            if (record != nullptr) {
                visitRecord(*record);
                continue;
            }
            const auto* enum_decl = clang::dyn_cast<clang::EnumDecl>(nested);
            if (enum_decl != nullptr) {
                visitEnum(*enum_decl);
                continue;
            }
            const auto* typedef_decl = clang::dyn_cast<clang::TypedefNameDecl>(nested);
            if (typedef_decl != nullptr) {
                visitTypedef(*typedef_decl);
                continue;
            }
            const auto* function = clang::dyn_cast<clang::FunctionDecl>(nested);
            if (function != nullptr) {
                visitFunction(*function);
                continue;
            }
            const auto* variable = clang::dyn_cast<clang::VarDecl>(nested);
            if (variable != nullptr) {
                visitVariable(*variable);
                continue;
            }
            const auto* class_template = clang::dyn_cast<clang::ClassTemplateDecl>(nested);
            if (class_template != nullptr) {
                visitClassTemplate(*class_template);
                continue;
            }
            const auto* function_template = clang::dyn_cast<clang::FunctionTemplateDecl>(nested);
            if (function_template != nullptr) {
                visitFunctionTemplate(*function_template);
                continue;
            }
            const auto* sub_namespace = clang::dyn_cast<clang::NamespaceDecl>(nested);
            if (sub_namespace != nullptr) {
                visitNamespace(*sub_namespace);
            }
        }
    }

    void visitRecord(const clang::CXXRecordDecl& record) {
        if (!record.isCompleteDefinition() || record.isImplicit() || record.isTemplated()) {
            return;
        }
        if (record.getDescribedClassTemplate() != nullptr) {
            return; // шаблон обрабатывается отдельной веткой
        }
        const std::string qualified_name = record.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Class;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        entity.m_signature = qualified_name;
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(record, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(record, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        for (const clang::Decl* member : record.decls()) {
            if (member == nullptr) {
                continue;
            }
            collectMember(*member, entity);
        }
        std::set<const clang::CXXRecordDecl*> inherited_visited;
        collectInheritedMembers(record, entity, inherited_visited);
        entity.m_signature += "{}";
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    static std::string memberSignatureKey(const MemberDecl& decl, bool include_return) {
        std::string key = std::to_string(static_cast<int>(decl.m_kind)) + "|" + decl.m_name;
        for (const ParamDecl& param : decl.m_params) {
            key += "|" + param.m_cpp_type;
        }
        if (decl.m_is_const) {
            key += "|const";
        }
        if (include_return) {
            key += "|" + decl.m_trust_type + "|" + decl.m_cpp_type;
        }
        return key;
    }

    void addMember(Entity& owner, MemberDecl&& decl, bool inherited) {
        const std::string full_key = memberSignatureKey(decl, /*include_return=*/true);
        const std::string shape_key = memberSignatureKey(decl, /*include_return=*/false);
        for (const MemberDecl& existing : owner.m_members) {
            if (memberSignatureKey(existing, /*include_return=*/true) == full_key) {
                return;
            }
            if (memberSignatureKey(existing, /*include_return=*/false) == shape_key) {
                if (inherited) {
                    reportDiagnostic("inherited member '" + decl.m_name + "' of '" + owner.m_cpp_qualified_name +
                                     "' conflicts with an already imported member; inherited declaration skipped");
                }
                return;
            }
        }
        owner.m_members.push_back(std::move(decl));
    }

    void collectInheritedMembers(const clang::CXXRecordDecl& record, Entity& owner, std::set<const clang::CXXRecordDecl*>& visited) {
        if (!visited.insert(&record).second) {
            return;
        }
        for (const clang::CXXBaseSpecifier& base : record.bases()) {
            if (base.getAccessSpecifier() != clang::AS_public) {
                continue;
            }
            const clang::CXXRecordDecl* base_decl = base.getType()->getAsCXXRecordDecl();
            if (base_decl == nullptr || !base_decl->hasDefinition()) {
                reportDiagnostic("cannot import inherited members of '" + owner.m_cpp_qualified_name + "': definition of base class '" +
                                 printedType(base.getType()) + "' is not available");
                continue;
            }
            addRequiredHeader(rootHeaderOf(*base_decl), owner);
            for (const clang::Decl* member : base_decl->decls()) {
                if (member == nullptr || member->isImplicit()) {
                    continue;
                }
                if (const auto* named = clang::dyn_cast<clang::NamedDecl>(member)) {
                    if (named->getAccess() != clang::AS_public) {
                        continue;
                    }
                }
                collectMember(*member, owner, /*inherited=*/true);
            }
            collectInheritedMembers(*base_decl, owner, visited);
        }
    }

    void collectMember(const clang::Decl& member, Entity& owner, bool inherited = false) {
        if (const auto* nested_record = clang::dyn_cast<clang::CXXRecordDecl>(&member)) {
            if (!nested_record->isImplicit() && nested_record->isCompleteDefinition()) {
                reportDiagnostic("nested type '" + owner.m_cpp_qualified_name + "::" + nested_record->getNameAsString() +
                                 "' is not importable: only member type aliases are supported");
            }
            return;
        }
        if (const auto* nested_enum = clang::dyn_cast<clang::EnumDecl>(&member)) {
            if (!nested_enum->isImplicit()) {
                reportDiagnostic("nested enum '" + owner.m_cpp_qualified_name + "::" + nested_enum->getNameAsString() +
                                 "' is not importable: only member type aliases are supported");
            }
            return;
        }
        if (const auto* constructor = clang::dyn_cast<clang::CXXConstructorDecl>(&member)) {
            if (constructor->isImplicit() || constructor->isDeleted() || constructor->isCopyOrMoveConstructor()) {
                return;
            }
            MemberDecl decl;
            decl.m_kind = MemberDecl::Kind::Constructor;
            decl.m_name = shortName(owner.m_cpp_qualified_name);
            decl.m_plain_name = decl.m_name;
            std::string error;
            if (!collectParams(*constructor, decl.m_params, error, m_template_parameters)) {
                reportDiagnostic(error);
                return;
            }
            recordAttributes(*constructor, AttributeCarrier::NativeClassMethod, owner.m_cpp_qualified_name + "::" + decl.m_name, &decl.m_attributes);
            recordParameterAttributes(*constructor, owner.m_cpp_qualified_name + "::" + decl.m_name);
            addHeadersForFunction(*constructor, owner);
            decl.m_cpp_type = "void";
            decl.m_trust_type = "Void";
            attachDocumentation(*constructor, decl.m_documentation, decl.m_trailing_documentation);
            addMember(owner, std::move(decl), inherited);
            return;
        }
        if (const auto* destructor = clang::dyn_cast<clang::CXXDestructorDecl>(&member)) {
            (void)destructor;
            reportDiagnostic("destructor of '" + owner.m_cpp_qualified_name +
                             "' is not importable: TrustLang has no destructor form in a native class interface");
            return;
        }
        if (const auto* method = clang::dyn_cast<clang::CXXMethodDecl>(&member)) {
            if (method->isImplicit() || method->isDeleted()) {
                return;
            }
            std::string operator_name;
            if (const auto* conversion = clang::dyn_cast<clang::CXXConversionDecl>(method)) {
                const clang::QualType target = conversion->getConversionType();
                if (const std::optional<std::string> mapped_target = mapTypeInContext(target, trustTypeOf, m_template_parameters)) {
                    operator_name = *mapped_target;
                } else {
                    reportDiagnostic("conversion operator of '" + owner.m_cpp_qualified_name + "' to '" + printedType(target) +
                                     "' is not importable: target type has no TrustLang representation");
                    return;
                }
            } else if (method->isOverloadedOperator()) {
                const std::string_view symbol = trustOperatorSymbol(method->getOverloadedOperator());
                if (symbol.empty()) {
                    reportDiagnostic("operator '" + method->getNameAsString() + "' of '" + owner.m_cpp_qualified_name +
                                     "' is not importable: no TrustLang operator form");
                    return;
                }
                operator_name = "`" + std::string(symbol) + "`";
            }
            MemberDecl decl;
            decl.m_kind = MemberDecl::Kind::Method;
            decl.m_name = operator_name.empty() ? method->getNameAsString() : operator_name;
            decl.m_plain_name = decl.m_name;
            decl.m_is_const = method->isConst();
            decl.m_is_static = method->isStatic();
            decl.m_cpp_type = printedType(method->getReturnType());
            const std::optional<std::string> return_type = mapTypeInContext(method->getReturnType(), trustTypeOf, m_template_parameters);
            if (!return_type.has_value()) {
                reportDiagnostic(unmappable("return type of method '" + decl.m_name + "'", decl.m_cpp_type));
                return;
            }
            decl.m_trust_type = *return_type;
            std::string error;
            if (!collectParams(*method, decl.m_params, error, m_template_parameters)) {
                reportDiagnostic(error);
                return;
            }
            recordAttributes(*method, AttributeCarrier::NativeClassMethod, owner.m_cpp_qualified_name + "::" + decl.m_name, &decl.m_attributes);
            recordParameterAttributes(*method, owner.m_cpp_qualified_name + "::" + decl.m_name);
            addHeadersForFunction(*method, owner);
            attachDocumentation(*method, decl.m_documentation, decl.m_trailing_documentation);
            addMember(owner, std::move(decl), inherited);
            return;
        }
        if (const auto* alias = clang::dyn_cast<clang::TypedefNameDecl>(&member)) {
            if (alias->isImplicit()) {
                return;
            }
            MemberDecl decl;
            decl.m_kind = MemberDecl::Kind::MemberType;
            decl.m_name = alias->getNameAsString();
            decl.m_plain_name = decl.m_name;
            decl.m_cpp_type = printedType(alias->getUnderlyingType());
            const std::optional<std::string> target = mapTypeInContext(alias->getUnderlyingType(), trustTypeOf, m_template_parameters);
            if (!target.has_value()) {
                reportDiagnostic(unmappable("member type '" + decl.m_name + "'", decl.m_cpp_type));
                return;
            }
            decl.m_trust_type = *target;
            attachDocumentation(*alias, decl.m_documentation, decl.m_trailing_documentation);
            addHeadersForType(alias->getUnderlyingType(), owner);
            addMember(owner, std::move(decl), inherited);
            return;
        }
        if (const auto* field = clang::dyn_cast<clang::FieldDecl>(&member)) {
            if (field->isImplicit() || field->isAnonymousStructOrUnion()) {
                return;
            }
            if (field->isBitField()) {
                reportDiagnostic("bit-field '" + owner.m_cpp_qualified_name + "::" + field->getNameAsString() +
                                 "' is not importable: TrustLang has no bit-field declaration");
                return;
            }
            MemberDecl decl;
            decl.m_kind = MemberDecl::Kind::Field;
            decl.m_name = field->getNameAsString();
            decl.m_plain_name = decl.m_name;
            decl.m_cpp_type = printedType(field->getType());
            const std::optional<std::string> field_type = mapTypeInContext(field->getType(), trustFieldTypeOf, m_template_parameters);
            if (!field_type.has_value()) {
                reportDiagnostic(unmappable("field '" + decl.m_name + "'", decl.m_cpp_type));
                return;
            }
            decl.m_trust_type = *field_type;
            recordAttributes(*field, AttributeCarrier::NativeClassField, owner.m_cpp_qualified_name + "::" + decl.m_name, &decl.m_attributes);
            addHeadersForType(field->getType(), owner);
            attachDocumentation(*field, decl.m_documentation, decl.m_trailing_documentation);
            addMember(owner, std::move(decl), inherited);
            return;
        }
        if (const auto* variable = clang::dyn_cast<clang::VarDecl>(&member)) {
            if (variable->isImplicit()) {
                return;
            }
            MemberDecl decl;
            decl.m_kind = MemberDecl::Kind::StaticField;
            decl.m_is_static = true;
            decl.m_name = variable->getNameAsString();
            decl.m_plain_name = decl.m_name;
            decl.m_cpp_type = printedType(variable->getType());
            const std::optional<std::string> field_type = mapType(variable->getType(), trustFieldTypeOf);
            if (!field_type.has_value()) {
                reportDiagnostic(unmappable("static field '" + decl.m_name + "'", decl.m_cpp_type));
                return;
            }
            decl.m_trust_type = *field_type;
            recordAttributes(*variable, AttributeCarrier::NativeClassStaticField, owner.m_cpp_qualified_name + "::" + decl.m_name, &decl.m_attributes);
            addHeadersForType(variable->getType(), owner);
            attachDocumentation(*variable, decl.m_documentation, decl.m_trailing_documentation);
            addMember(owner, std::move(decl), inherited);
        }
    }

    void visitEnum(const clang::EnumDecl& enum_decl) {
        if (enum_decl.isImplicit() || enum_decl.isTemplated()) {
            return;
        }
        const std::string qualified_name = enum_decl.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Enum;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        entity.m_signature = qualified_name;
        entity.m_cpp_underlying_type = printedType(enum_decl.getIntegerType());
        const std::optional<std::string> underlying = mapType(enum_decl.getIntegerType(), trustTypeOf);
        if (!underlying.has_value()) {
            reportDiagnostic(unmappable("enum '" + qualified_name + "'", entity.m_cpp_underlying_type));
            return;
        }
        entity.m_trust_underlying_type = *underlying;
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(enum_decl, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(enum_decl, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        addHeadersForType(enum_decl.getIntegerType(), entity);
        for (const clang::EnumConstantDecl* item : enum_decl.enumerators()) {
            MemberDecl member;
            member.m_kind = MemberDecl::Kind::Field;
            member.m_name = item->getNameAsString();
            member.m_plain_name = member.m_name;
            member.m_cpp_type = entity.m_cpp_underlying_type;
            member.m_trust_type = entity.m_trust_underlying_type;
            attachDocumentation(*item, member.m_documentation, member.m_trailing_documentation);
            recordAttributes(*item, AttributeCarrier::NativeEnumMember, qualified_name + "::" + member.m_name, &member.m_attributes);
            entity.m_members.push_back(std::move(member));
        }
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    void visitTypedef(const clang::TypedefNameDecl& typedef_decl) {
        const std::string qualified_name = typedef_decl.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Typedef;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        entity.m_signature = qualified_name;
        entity.m_cpp_underlying_type = printedType(typedef_decl.getUnderlyingType());
        const std::optional<std::string> underlying = mapType(typedef_decl.getUnderlyingType(), trustTypeOf);
        if (!underlying.has_value()) {
            reportDiagnostic(unmappable("type alias '" + qualified_name + "'", entity.m_cpp_underlying_type));
            return;
        }
        entity.m_trust_underlying_type = *underlying;
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(typedef_decl, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(typedef_decl, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        addHeadersForType(typedef_decl.getUnderlyingType(), entity);
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    void visitFunction(const clang::FunctionDecl& function) {
        if (function.isImplicit() || function.isDeleted()) {
            return;
        }
        if (function.getDescribedFunctionTemplate() != nullptr) {
            return; // шаблон обрабатывается отдельной веткой
        }
        std::string operator_name;
        std::string operator_function_name;
        if (function.isOverloadedOperator()) {
            const std::string_view symbol = trustOperatorSymbol(function.getOverloadedOperator());
            operator_function_name = symbol.empty() ? std::string() : std::string(trustOperatorFunctionName(symbol, function.param_size()));
            if (symbol.empty() || operator_function_name.empty()) {
                const std::string qualified = function.getQualifiedNameAsString();
                if (isInsideRequestedNamespace(qualified, m_namespaces)) {
                    reportDiagnostic("operator '" + function.getNameAsString() + "' of '" + qualified + "' is not importable: no TrustLang operator form");
                }
                return;
            }
            operator_name = operator_function_name;
        }
        const std::string qualified_name = function.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Function;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = operator_name.empty() ? qualified_name : operator_name;
        entity.m_is_operator = function.isOverloadedOperator();
        entity.m_signature = entity.m_trust_name;
        entity.m_cpp_return_type = printedType(function.getReturnType());
        const std::optional<std::string> return_type = mapType(function.getReturnType(), trustTypeOf);
        if (!return_type.has_value()) {
            reportDiagnostic(unmappable("return type of '" + qualified_name + "'", entity.m_cpp_return_type));
            return;
        }
        entity.m_trust_return_type = *return_type;
        std::string error;
        if (!collectParams(function, entity.m_params, error)) {
            reportDiagnostic(error);
            return;
        }
        entity.m_signature = buildSignature(qualified_name, entity.m_params, /*is_const=*/false);
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(function, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(function, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        recordParameterAttributes(function, qualified_name);
        addHeadersForFunction(function, entity);
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    void visitVariable(const clang::VarDecl& variable) {
        if (variable.isImplicit()) {
            return;
        }
        if (variable.getDeclContext() != nullptr && variable.getDeclContext()->isFunctionOrMethod()) {
            return;
        }
        const std::string qualified_name = variable.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Variable;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        entity.m_cpp_underlying_type = printedType(variable.getType());
        const std::optional<std::string> variable_type = mapType(variable.getType(), trustFieldTypeOf);
        if (!variable_type.has_value()) {
            reportDiagnostic(unmappable("variable '" + qualified_name + "'", entity.m_cpp_underlying_type));
            return;
        }
        entity.m_trust_underlying_type = *variable_type;
        entity.m_signature = qualified_name;
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(variable, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(variable, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        addHeadersForType(variable.getType(), entity);
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    bool collectTemplateParameters(const clang::TemplateParameterList& list, Entity& entity, const std::string& owner) {
        for (const clang::NamedDecl* parameter : list) {
            const auto* type_parameter = clang::dyn_cast<clang::TemplateTypeParmDecl>(parameter);
            if (type_parameter == nullptr) {
                reportDiagnostic("template '" + owner + "' is not importable: non-type/variadic template parameters are not supported");
                return false;
            }
            if (type_parameter->isParameterPack()) {
                reportDiagnostic("template '" + owner + "' is not importable: variadic template parameters are not supported");
                return false;
            }
            entity.m_template_params.push_back(type_parameter->getNameAsString());
        }
        return true;
    }

    void visitClassTemplate(const clang::ClassTemplateDecl& templ) {
        const clang::CXXRecordDecl* record = templ.getTemplatedDecl();
        if (record == nullptr || !record->isCompleteDefinition()) {
            return;
        }
        const std::string qualified_name = templ.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Class;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        if (!collectTemplateParameters(*templ.getTemplateParameters(), entity, qualified_name)) {
            return;
        }
        const std::vector<std::string> saved_template_parameters = m_template_parameters;
        m_template_parameters = entity.m_template_params;
        for (const clang::Decl* member : record->decls()) {
            if (member != nullptr) {
                collectMember(*member, entity);
            }
        }
        std::set<const clang::CXXRecordDecl*> inherited_visited;
        collectInheritedMembers(*record, entity, inherited_visited);
        m_template_parameters = saved_template_parameters;
        entity.m_signature = qualified_name + "<template>";
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(*templ.getTemplatedDecl(), entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(*templ.getTemplatedDecl(), AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    void visitFunctionTemplate(const clang::FunctionTemplateDecl& templ) {
        const clang::FunctionDecl* function = templ.getTemplatedDecl();
        if (function == nullptr) {
            return;
        }
        const std::string qualified_name = templ.getQualifiedNameAsString();
        if (!isInsideRequestedNamespace(qualified_name, m_namespaces) || !isImportableName(qualified_name)) {
            return;
        }
        Entity entity;
        entity.m_kind = EntityKind::Function;
        entity.m_cpp_qualified_name = qualified_name;
        entity.m_trust_name = qualified_name;
        if (!collectTemplateParameters(*templ.getTemplateParameters(), entity, qualified_name)) {
            return;
        }
        entity.m_cpp_return_type = printedType(function->getReturnType());
        const std::optional<std::string> return_type = mapTypeInContext(function->getReturnType(), trustTypeOf, entity.m_template_params);
        if (!return_type.has_value()) {
            reportDiagnostic(unmappable("return type of template '" + qualified_name + "'", entity.m_cpp_return_type));
            return;
        }
        entity.m_trust_return_type = *return_type;
        std::string error;
        if (!collectParams(*function, entity.m_params, error, entity.m_template_params)) {
            reportDiagnostic(error);
            return;
        }
        entity.m_signature = qualified_name + "<template>" + buildSignature("", entity.m_params, false);
        addRequiredHeader(m_current_header, entity);
        attachDocumentation(*function, entity.m_documentation, entity.m_trailing_documentation);
        recordAttributes(*function, AttributeCarrier::NativeEntity, qualified_name, &entity.m_attributes);
        recordParameterAttributes(*function, qualified_name);
        addHeadersForFunction(*function, entity);
        inferDependentAttributes(entity);
        m_entities.push_back(std::move(entity));
    }

    void reportDiagnostic(const std::string& text) const { llvm::errs() << "trust-import: warning: " << text << "\n"; }

    const clang::SourceManager& m_sources;
    std::vector<std::string> m_namespaces;
    std::vector<Entity>& m_entities;
    std::vector<AttributeFinding>& m_findings;
    std::string m_current_header;
    std::map<std::string, std::string> m_root_by_canonical;
    std::vector<std::string> m_template_parameters;
    const clang::ASTContext* m_context = nullptr;
};

class ImportAction : public clang::ASTFrontendAction {
  public:
    ImportAction(const clang::SourceManager*& sources_out, std::vector<std::string> namespaces, std::vector<Entity>& entities,
                 std::vector<AttributeFinding>& findings, std::vector<std::string> roots, std::string current_header)
    : m_sources_out(sources_out)
    , m_namespaces(std::move(namespaces))
    , m_entities(entities)
    , m_findings(findings)
    , m_roots(std::move(roots))
    , m_current_header(std::move(current_header)) {}

  protected:
    std::unique_ptr<clang::ASTConsumer> CreateASTConsumer(clang::CompilerInstance& compiler, llvm::StringRef /*in_file*/) override {
        m_sources_out = &compiler.getSourceManager();
        return std::make_unique<ImportConsumer>(compiler.getSourceManager(), m_namespaces, m_entities, m_findings, m_roots, m_current_header);
    }

  private:
    const clang::SourceManager*& m_sources_out;
    std::vector<std::string> m_namespaces;
    std::vector<Entity>& m_entities;
    std::vector<AttributeFinding>& m_findings;
    std::vector<std::string> m_roots;
    std::string m_current_header;
};

/// Аргументы cc1 для одного стандарта: драйвер разрешает системные пути и resource-dir.
std::vector<std::string> buildCc1Arguments(const ExtractRequest& request, const std::string& resource_dir) {
    clang::DiagnosticOptions diagnostic_options;
    const auto vfs = llvm::vfs::getRealFileSystem();
    llvm::IntrusiveRefCntPtr<clang::DiagnosticsEngine> diagnostics = clang::CompilerInstance::createDiagnostics(*vfs, diagnostic_options);

    const std::string driver_path = "clang";
    clang::driver::Driver driver(driver_path, "x86_64-unknown-linux-gnu", *diagnostics);
    driver.setTitle("trust-import");
    driver.ResourceDir = resource_dir;

    const std::string std_flag = "-std=" + request.m_standard.name();
    std::vector<std::string> storage;
    storage.push_back("clang");
    storage.push_back(std_flag);
    storage.push_back("-fsyntax-only");
    storage.push_back("-x");
    storage.push_back("c++-header");
    for (const std::string& arg : request.m_clang_args) {
        storage.push_back(arg);
    }
    storage.push_back(request.m_header_path);

    std::vector<const char*> argv;
    argv.reserve(storage.size());
    for (const std::string& value : storage) {
        argv.push_back(value.c_str());
    }
    std::unique_ptr<clang::driver::Compilation> compilation(driver.BuildCompilation(argv));
    if (!compilation) {
        return {};
    }
    for (const auto& job : compilation->getJobs()) {
        std::vector<std::string> cc1;
        for (const char* value : job.getArguments()) {
            cc1.emplace_back(value);
        }
        return cc1;
    }
    return {};
}

} // namespace

std::string findClangResourceDir() {
    // В корневой сборке CMake передаёт точный resource-dir, вычисленный из llvm-config.
#ifdef TRUST_IMPORT_CLANG_RESOURCE_DIR
    if (llvm::sys::fs::is_directory(TRUST_IMPORT_CLANG_RESOURCE_DIR)) {
        return TRUST_IMPORT_CLANG_RESOURCE_DIR;
    }
#endif
    // Standalone fallback: каталог ресурсов строится рядом с установленными заголовками clang.
    static constexpr const char* candidates[] = {
        "/usr/lib/llvm-24/lib/clang/24",
        "/usr/lib/llvm-23/lib/clang/23",
        "/usr/lib/llvm-22/lib/clang/22",
        "/usr/lib/llvm-21/lib/clang/21",
    };
    for (const char* candidate : candidates) {
        if (llvm::sys::fs::is_directory(candidate)) {
            return candidate;
        }
    }
    return {};
}

ExtractResult extractEntities(const ExtractRequest& request) {
    ExtractResult result;
    const std::string resource_dir = findClangResourceDir();
    if (resource_dir.empty()) {
        llvm::errs() << "trust-import: error: clang resource directory not found (expected <llvm>/lib/clang/<version>)\n";
        return result;
    }
    std::vector<std::string> cc1 = buildCc1Arguments(request, resource_dir);
    if (cc1.size() < 2) {
        llvm::errs() << "trust-import: error: cannot build compiler arguments for " << request.m_header_path << "\n";
        return result;
    }

    // CreateFromArgs ожидает cc1-аргументы без имени программы.
    std::vector<const char*> argv;
    argv.reserve(cc1.size() - 1);
    for (std::size_t index = 1; index < cc1.size(); ++index) {
        argv.push_back(cc1[index].c_str());
    }

    clang::DiagnosticOptions diagnostic_options;
    auto compiler = std::make_unique<clang::CompilerInstance>();
    compiler->createDiagnostics(new clang::TextDiagnosticPrinter(llvm::errs(), diagnostic_options), /*ShouldOwnClient=*/true);
    if (!clang::CompilerInvocation::CreateFromArgs(compiler->getInvocation(), llvm::ArrayRef<const char*>(argv.data(), argv.size()),
                                                   compiler->getDiagnostics())) {
        llvm::errs() << "trust-import: error: invalid compiler arguments for standard " << request.m_standard.name() << "\n";
        return result;
    }

    const clang::SourceManager* sources = nullptr;
    ImportAction action(sources, request.namespaces, result.m_entities, result.m_findings, request.m_import_roots, request.m_header_path);
    if (!compiler->ExecuteAction(action)) {
        llvm::errs() << "trust-import: error: " << request.m_header_path << " does not compile under " << request.m_standard.name() << "\n";
        return result;
    }
    result.parsed = sources != nullptr;
    return result;
}

} // namespace trust_import