#include "trust_import/emit.hpp"

#include "trust_import/naming.hpp"
#include "trust_import/standards.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace trust_import {
namespace {

const char* entityKindComment(EntityKind kind) {
    switch (kind) {
    case EntityKind::Class:
        return "native class";
    case EntityKind::Enum:
        return "native enum";
    case EntityKind::Typedef:
        return "native type alias";
    case EntityKind::Function:
        return "native function";
    case EntityKind::Variable:
        return "native variable";
    }
    return "native entity";
}

std::string docLines(const std::string& text, const std::string& indent) {
    if (text.empty()) {
        return {};
    }
    std::string out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        out += indent + "## " + line + "\n";
        if (nl == std::string::npos) {
            break;
        }
        pos = nl + 1;
    }
    return out;
}

std::string plainLines(const std::string& text, const std::string& indent) {
    if (text.empty()) {
        return {};
    }
    std::string out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        out += indent + "# " + line + "\n";
        if (nl == std::string::npos) {
            break;
        }
        pos = nl + 1;
    }
    return out;
}

std::string trailingDocSuffix(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    if (text.find('\n') != std::string::npos) {
        return {};
    }
    return " ##< " + text;
}

std::string trailingDocLeadingLines(const std::string& text, const std::string& indent) {
    if (text.empty() || text.find('\n') == std::string::npos) {
        return {};
    }
    return docLines(text, indent);
}

std::string includeAttribute(const ImportModule& module, const HeaderRequirement& header) {
    std::string attribute = "@[include(\"" + header.m_path + "\"";
    if (!coversAll(header.m_range, module.m_requested_standards)) {
        attribute += ", " + rangeArguments(header.m_range);
    }
    attribute += ")@]\n";
    return attribute;
}

std::string attributeList(const ImportModule& module, const Entity& entity, const EmitOptions& options) {
    std::string attributes;
    for (const HeaderRequirement& header : entity.m_required_headers) {
        attributes += includeAttribute(module, header);
    }
    for (const std::string& library : module.m_links) {
        attributes += "@[link(\"" + library + "\")@]\n";
    }
    for (const TrustAttribute& attribute : entity.m_attributes) {
        attributes += "@[" + attribute.m_name + "@]\n";
    }
    bool owner_include_gives_window = false;
    if (!entity.m_required_headers.empty()) {
        const StandardRange& header_range = entity.m_required_headers.front().m_range;
        owner_include_gives_window = header_range.first == entity.m_range.first && header_range.last == entity.m_range.last;
    }
    const bool is_full_coverage = coversAll(entity.m_range, module.m_requested_standards);
    if (options.m_emit_full_ranges || (!is_full_coverage && !owner_include_gives_window)) {
        attributes += "@[cpp_std(" + rangeArguments(entity.m_range) + ")@]\n";
    }
    return attributes;
}

std::string templatePrefix(const Entity& entity) {
    if (entity.m_template_params.empty()) {
        return {};
    }
    std::string prefix = "<";
    for (std::size_t index = 0; index < entity.m_template_params.size(); ++index) {
        if (index != 0) {
            prefix += ", ";
        }
        prefix += entity.m_template_params[index];
    }
    return prefix + "> ";
}

std::string paramList(const std::vector<ParamDecl>& params) {
    std::string text;
    for (std::size_t index = 0; index < params.size(); ++index) {
        if (index != 0) {
            text += ", ";
        }
        text += params[index].m_name + ": " + params[index].m_trust_type;
    }
    return text;
}

std::string memberAttributes(const ImportModule& module, const MemberDecl& member, const EmitOptions& options) {
    std::string attributes;
    for (const TrustAttribute& attribute : member.m_attributes) {
        attributes += "@[" + attribute.m_name + "@] ";
    }
    if (options.m_emit_full_ranges || !coversAll(member.m_range, module.m_requested_standards)) {
        attributes += "@[cpp_std(" + rangeArguments(member.m_range) + ")@] ";
    }
    return attributes;
}

std::string memberLine(const std::string& indent, const MemberDecl& member, const Entity& owner) {
    std::string line = indent;
    switch (member.m_kind) {
    case MemberDecl::Kind::Constructor:
        line += member.m_name + "(" + paramList(member.m_params) + "): Void := ...;";
        return line;
    case MemberDecl::Kind::Method: {
        const bool is_operator = !member.m_name.empty() && member.m_name.front() == '`';
        const bool is_conversion = member.m_kind == MemberDecl::Kind::Method && member.m_params.empty() && member.m_name == member.m_trust_type;
        const std::string const_sigil = (member.m_is_const && !is_conversion && !is_operator) ? "^" : "";
        const std::string static_prefix = (is_operator || is_conversion) ? std::string() : (member.m_is_static ? "@::" : ".");
        line += static_prefix + member.m_name + const_sigil + "(" + paramList(member.m_params) + "): " + member.m_trust_type + " := ...;";
        return line;
    }
    case MemberDecl::Kind::Field:
        line += "." + member.m_name + ": " + member.m_trust_type + " := ...;";
        return line;
    case MemberDecl::Kind::StaticField:
        line += "@::" + member.m_name + ": " + member.m_trust_type + " := ...;";
        return line;
    case MemberDecl::Kind::MemberType:
        line += ":" + member.m_name + " ::- :" + member.m_trust_type + ";";
        return line;
    }
    (void)owner;
    return line;
}

} // namespace

/// Типы семейства строк требуют загрузки стандартной библиотеки: без `\std();` компилятор сообщает
/// «implementation of built-in type 'Str' is not defined». Флаг выставляется по фактическому
/// использованию строкового типа в сигнатурах.
bool usesStringFamily(const ImportModule& module) {
    for (const Entity& entity : module.m_entities) {
        if (entity.m_trust_return_type.starts_with("Str") || entity.m_trust_underlying_type.starts_with("Str")) {
            return true;
        }
        if (entity.m_trust_return_type.find(" Str") != std::string::npos || entity.m_trust_underlying_type.find(" Str") != std::string::npos) {
            return true;
        }
        for (const ParamDecl& param : entity.m_params) {
            if (param.m_trust_type.find("Str") != std::string::npos) {
                return true;
            }
        }
        for (const MemberDecl& member : entity.m_members) {
            if (member.m_trust_type.find("Str") != std::string::npos) {
                return true;
            }
            for (const ParamDecl& param : member.m_params) {
                if (param.m_trust_type.find("Str") != std::string::npos) {
                    return true;
                }
            }
        }
    }
    return false;
}

const ProjectionRule* findProjection(const EmitOptions& options, std::string_view owner, std::string_view member, ProjectionRule::Kind kind) {
    for (const ProjectionRule& rule : options.m_projections) {
        if (rule.m_kind == kind && rule.m_owner == owner && rule.m_member == member) {
            return &rule;
        }
    }
    return nullptr;
}

std::string emitModule(const ImportModule& module, const EmitOptions& options) {
    std::string out;
    out += moduleHeaderLine(module.m_module_path);
    out += "\n";
    out += "# " + module.m_module_path + ".src - интерфейсный модуль TrustLang для C++-заголовка";
    if (module.m_header_paths.size() == 1) {
        out += " \"" + module.m_header_paths.front() + "\"";
    }
    for (std::size_t index = 0; index < module.m_header_paths.size(); ++index) {
        if (module.m_header_paths.size() == 1) {
            break;
        }
        out += index == 0 ? " \"" : ", \"";
        out += module.m_header_paths[index] + "\"";
    }
    out += ".\n";
    out += "# Сгенерирован trust-import. Не редактировать вручную.\n";
    out += "\n";
    if (usesStringFamily(module)) {
        out += "\\std();\n\n";
    }

    // Детерминированный порядок: категория -> qualified name -> диапазон.
    std::vector<const Entity*> ordered;
    ordered.reserve(module.m_entities.size());
    for (const Entity& entity : module.m_entities) {
        ordered.push_back(&entity);
    }
    std::sort(ordered.begin(), ordered.end(), [](const Entity* left, const Entity* right) {
        if (left->m_kind != right->m_kind) {
            return static_cast<int>(left->m_kind) < static_cast<int>(right->m_kind);
        }
        if (left->m_cpp_qualified_name != right->m_cpp_qualified_name) {
            return left->m_cpp_qualified_name < right->m_cpp_qualified_name;
        }
        return left->m_range.first.year < right->m_range.first.year;
    });

    for (const Entity* entity : ordered) {
        out += docLines(entity->m_documentation, "");
        out += trailingDocLeadingLines(entity->m_trailing_documentation, "");
        out += "# " + std::string(entityKindComment(entity->m_kind)) + ": " + entity->m_cpp_qualified_name + "\n";
        switch (entity->m_kind) {
        case EntityKind::Class: {
            out += attributeList(module, *entity, options) + templatePrefix(*entity) + entity->m_trust_name + " ::- %" + entity->m_cpp_qualified_name;
            if (!entity->m_template_params.empty()) {
                out += "<";
                for (std::size_t index = 0; index < entity->m_template_params.size(); ++index) {
                    if (index != 0) {
                        out += ", ";
                    }
                    out += entity->m_template_params[index];
                }
                out += ">";
            }
            out += " {\n";
            for (const MemberDecl& member : entity->m_members) {
                if (findProjection(options, entity->m_cpp_qualified_name, member.m_name, ProjectionRule::Kind::Exclude) != nullptr ||
                    findProjection(options, entity->m_cpp_qualified_name, member.m_name, ProjectionRule::Kind::Wrapper) != nullptr) {
                    continue;
                }
                if (member.m_kind == MemberDecl::Kind::MemberType) {
                    out += plainLines(member.m_documentation, "    ");
                } else {
                    out += docLines(member.m_documentation, "    ");
                }
                out += trailingDocLeadingLines(member.m_trailing_documentation, "    ");
                out +=
                    "    " + memberAttributes(module, member, options) + memberLine("", member, *entity) + trailingDocSuffix(member.m_trailing_documentation);
                out += "\n";
            }
            for (const ProjectionRule& rule : options.m_projections) {
                if (rule.m_kind != ProjectionRule::Kind::Wrapper || rule.m_owner != entity->m_cpp_qualified_name) {
                    continue;
                }
                if (!rule.m_comment.empty()) {
                    out += "    ## " + rule.m_comment + "\n";
                }
                out += "    " + rule.m_declaration + "\n";
            }
            out += "};\n\n";
            break;
        }
        case EntityKind::Enum: {
            out += attributeList(module, *entity, options) + entity->m_trust_name + " ::- %" + entity->m_cpp_qualified_name + " {\n";
            for (const MemberDecl& member : entity->m_members) {
                out += docLines(member.m_documentation, "    ");
                out += "    " + member.m_name + ": " + entity->m_trust_underlying_type + " := ...;" + trailingDocSuffix(member.m_trailing_documentation) + "\n";
            }
            out += "};\n\n";
            break;
        }
        case EntityKind::Typedef: {
            // C++-алиас типа (using/typedef) объявляется нативной целью с пустым телом: компилятор
            // принимает эту форму и не создаёт класс-обёртку.
            out += attributeList(module, *entity, options) + entity->m_trust_name + " ::- %" + entity->m_cpp_qualified_name + " { };\n\n";
            break;
        }
        case EntityKind::Function: {
            out += attributeList(module, *entity, options);
            const bool is_operator = entity->m_is_operator;
            out += templatePrefix(*entity) + entity->m_trust_name + "(" + paramList(entity->m_params) + "): " + entity->m_trust_return_type;
            if (is_operator) {
                out += " := ...;\n\n";
            } else {
                out += " := %" + entity->m_cpp_qualified_name + " ...;\n\n";
            }
            break;
        }
        case EntityKind::Variable: {
            out += attributeList(module, *entity, options);
            out += entity->m_trust_name + ": " + entity->m_trust_underlying_type + " := %" + entity->m_cpp_qualified_name + " ...;\n\n";
            break;
        }
        }
    }
    return out;
}

} // namespace trust_import