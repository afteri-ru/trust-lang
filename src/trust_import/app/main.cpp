#include "trust_import/attributes.hpp"
#include "trust_import/emit.hpp"
#include "trust_import/extract.hpp"
#include "trust_import/merge.hpp"
#include "trust_import/naming.hpp"
#include "trust_import/standards.hpp"

#include "llvm/Support/raw_ostream.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct CommandLine {
    std::vector<std::string> m_header_paths;
    std::string m_output_path;
    std::string m_projections_path;
    std::string m_module_path;
    std::vector<std::string> m_standards;
    std::vector<std::string> m_namespaces;
    std::vector<std::string> m_clang_args;
    std::vector<std::string> m_links;
    bool m_no_classes = false;
    bool m_no_functions = false;
    bool m_no_variables = false;
    bool m_no_typedefs = false;
    bool m_no_enums = false;
    bool m_emit_full_ranges = false;
    bool m_dry_run = false;
    bool m_quiet = false;
    bool m_list_attributes = false;
    bool m_list_standards = false;
};

void printUsage() {
    std::fputs("usage: trust-import <header.hpp> -o <module>.src [options]\n"
               "\n"
               "  --std <list>              C++ standards to scan (default: all of c++11..c++26)\n"
               "  --module <path>           logical module path (default: trust_<stem>)\n"
               "  --projections <file>      explicit member projection rules (exclude/wrapper)\n"
               "  --namespace <ns>          restrict the scan to a namespace (repeatable)\n"
               "  --clang-arg <arg>         extra compiler argument (-I, -D, ...) (repeatable)\n"
               "  --link <lib>              library for @[link(...)] (repeatable)\n"
               "  --no-classes              skip classes and structs\n"
               "  --no-functions            skip free functions\n"
               "  --no-variables            skip variables\n"
               "  --no-typedefs             skip type aliases\n"
               "  --no-enums                skip enums\n"
               "  --emit-full-ranges        emit cpp_std even when the range covers every standard\n"
               "  --dry-run                 analyse only, write nothing\n"
               "  --list-attributes         print the C++ -> TrustLang attribute contract\n"
               "  --list-standards          print supported C++ standards\n"
               "  -q, --quiet               suppress progress output\n"
               "  -h, --help                show this help\n",
               stderr);
}

bool takeValue(const std::vector<std::string>& args, std::size_t& index, std::string& out) {
    if (index + 1 >= args.size()) {
        return false;
    }
    ++index;
    out = args[index];
    return true;
}

bool parseCommandLine(int argc, char** argv, CommandLine& command_line, std::string& error) {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        args.emplace_back(argv[index]);
    }
    for (std::size_t index = 0; index < args.size(); ++index) {
        const std::string& arg = args[index];
        if (arg == "-h" || arg == "--help") {
            printUsage();
            return false;
        }
        if (arg == "-o" || arg == "--output") {
            if (!takeValue(args, index, command_line.m_output_path)) {
                error = "option '" + arg + "' requires a value";
                return false;
            }
            continue;
        }
        if (arg == "--std") {
            std::string value;
            if (!takeValue(args, index, value)) {
                error = "option '--std' requires a value";
                return false;
            }
            command_line.m_standards.push_back(value);
            continue;
        }
        if (arg == "--projections") {
            if (!takeValue(args, index, command_line.m_projections_path)) {
                error = "option '--projections' requires a value";
                return false;
            }
            continue;
        }
        if (arg == "--module") {
            if (!takeValue(args, index, command_line.m_module_path)) {
                error = "option '--module' requires a value";
                return false;
            }
            continue;
        }
        if (arg == "--namespace") {
            std::string value;
            if (!takeValue(args, index, value)) {
                error = "option '--namespace' requires a value";
                return false;
            }
            command_line.m_namespaces.push_back(value);
            continue;
        }
        if (arg == "--clang-arg") {
            std::string value;
            if (!takeValue(args, index, value)) {
                error = "option '--clang-arg' requires a value";
                return false;
            }
            command_line.m_clang_args.push_back(value);
            continue;
        }
        if (arg == "--link") {
            std::string value;
            if (!takeValue(args, index, value)) {
                error = "option '--link' requires a value";
                return false;
            }
            command_line.m_links.push_back(value);
            continue;
        }
        if (arg == "--no-classes") {
            command_line.m_no_classes = true;
            continue;
        }
        if (arg == "--no-functions") {
            command_line.m_no_functions = true;
            continue;
        }
        if (arg == "--no-variables") {
            command_line.m_no_variables = true;
            continue;
        }
        if (arg == "--no-typedefs") {
            command_line.m_no_typedefs = true;
            continue;
        }
        if (arg == "--no-enums") {
            command_line.m_no_enums = true;
            continue;
        }
        if (arg == "--emit-full-ranges") {
            command_line.m_emit_full_ranges = true;
            continue;
        }
        if (arg == "--dry-run") {
            command_line.m_dry_run = true;
            continue;
        }
        if (arg == "--list-attributes") {
            command_line.m_list_attributes = true;
            continue;
        }
        if (arg == "--list-standards") {
            command_line.m_list_standards = true;
            continue;
        }
        if (arg == "-q" || arg == "--quiet") {
            command_line.m_quiet = true;
            continue;
        }
        if (!arg.empty() && arg.front() == '-') {
            error = "unknown option '" + arg + "'";
            return false;
        }
        command_line.m_header_paths.push_back(arg);
    }
    if (!command_line.m_list_attributes && !command_line.m_list_standards && command_line.m_header_paths.empty()) {
        error = "at least one input C++ header is required";
        return false;
    }
    if (!command_line.m_list_attributes && !command_line.m_list_standards && command_line.m_output_path.empty() && !command_line.m_dry_run) {
        error = "output module is required (-o <module>.src)";
        return false;
    }
    return true;
}

bool isSkipped(trust_import::EntityKind kind, const CommandLine& command_line) {
    switch (kind) {
    case trust_import::EntityKind::Class:
        return command_line.m_no_classes;
    case trust_import::EntityKind::Enum:
        return command_line.m_no_enums;
    case trust_import::EntityKind::Typedef:
        return command_line.m_no_typedefs;
    case trust_import::EntityKind::Function:
        return command_line.m_no_functions;
    case trust_import::EntityKind::Variable:
        return command_line.m_no_variables;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    CommandLine command_line;
    std::string error;
    if (!parseCommandLine(argc, argv, command_line, error)) {
        if (!error.empty()) {
            std::fprintf(stderr, "trust-import: error: %s\n", error.c_str());
            printUsage();
            return 2;
        }
        return 2;
    }

    if (command_line.m_list_attributes) {
        const std::string text = trust_import::attributeCatalogText();
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if (command_line.m_list_standards) {
        const std::string text = trust_import::standardsCatalogText();
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }

    std::vector<trust_import::CppStandard> standards = trust_import::allStandards();
    if (!command_line.m_standards.empty()) {
        standards.clear();
        for (const std::string& item : command_line.m_standards) {
            const std::optional<std::vector<trust_import::CppStandard>> parsed = trust_import::parseStandardList(item);
            if (!parsed.has_value()) {
                std::fprintf(stderr, "trust-import: error: unknown C++ standard '%s' (expected c++11|c++14|c++17|c++20|c++23|c++26 or 'all')\n", item.c_str());
                return 2;
            }
            standards.insert(standards.end(), parsed->begin(), parsed->end());
        }
        std::sort(standards.begin(), standards.end());
        standards.erase(std::unique(standards.begin(), standards.end()), standards.end());
    }

    std::vector<trust_import::HeaderAvailability> availability;
    availability.reserve(command_line.m_header_paths.size());
    for (const std::string& header : command_line.m_header_paths) {
        availability.push_back(trust_import::HeaderAvailability{header, {}});
    }
    std::vector<bool> header_parsed(command_line.m_header_paths.size(), false);
    std::vector<trust_import::Fragment> fragments;
    bool any_parsed = false;

    for (const trust_import::CppStandard& standard : standards) {
        trust_import::Fragment fragment;
        fragment.m_standard = standard;
        for (std::size_t header_index = 0; header_index < command_line.m_header_paths.size(); ++header_index) {
            trust_import::ExtractRequest request;
            request.m_header_path = command_line.m_header_paths[header_index];
            request.m_standard = standard;
            request.m_clang_args = command_line.m_clang_args;
            request.namespaces = command_line.m_namespaces;
            request.m_import_roots = command_line.m_header_paths;
            trust_import::ExtractResult result = trust_import::extractEntities(request);
            if (!result.parsed) {
                continue;
            }
            any_parsed = true;
            header_parsed[header_index] = true;
            availability[header_index].m_standards.push_back(standard);
            for (const trust_import::Entity& entity : result.m_entities) {
                if (!isSkipped(entity.m_kind, command_line)) {
                    fragment.m_entities.push_back(entity);
                }
            }
            fragment.m_findings.insert(fragment.m_findings.end(), result.m_findings.begin(), result.m_findings.end());
        }
        if (!fragment.m_entities.empty() || !fragment.m_findings.empty()) {
            if (!command_line.m_quiet) {
                std::fprintf(stderr, "trust-import: %s: %zu entities\n", standard.name().c_str(), fragment.m_entities.size());
            }
            fragments.push_back(std::move(fragment));
        }
    }

    for (std::size_t index = 0; index < command_line.m_header_paths.size(); ++index) {
        if (!header_parsed[index]) {
            std::fprintf(stderr, "trust-import: error: header '%s' does not compile under any requested C++ standard\n",
                         command_line.m_header_paths[index].c_str());
            return 1;
        }
    }
    if (!any_parsed) {
        std::fprintf(stderr, "trust-import: error: no requested C++ standard produced a model for the input headers\n");
        return 1;
    }

    const std::string module_path =
        command_line.m_module_path.empty() ? trust_import::modulePathForHeader(command_line.m_header_paths.front()) : command_line.m_module_path;
    trust_import::MergeResult merged =
        trust_import::mergeFragments(fragments, command_line.m_header_paths, module_path, command_line.m_links, standards, availability);
    if (!merged.ok) {
        return 1;
    }
    for (const trust_import::AttributeFinding& finding : merged.m_findings) {
        std::fprintf(stderr, "trust-import: warning: %s:%u:%u: %s: C++ attribute '%s' not imported: %s\n", finding.m_file.c_str(), finding.m_line,
                     finding.m_column, finding.m_entity.c_str(), finding.m_attribute.c_str(), finding.m_reason.c_str());
    }

    trust_import::EmitOptions options;
    options.m_emit_full_ranges = command_line.m_emit_full_ranges;
    if (!command_line.m_projections_path.empty()) {
        std::ifstream rules_file(command_line.m_projections_path);
        if (!rules_file) {
            std::fprintf(stderr, "trust-import: error: cannot read projections file '%s'\n", command_line.m_projections_path.c_str());
            return 1;
        }
        std::string line;
        while (std::getline(rules_file, line)) {
            const std::size_t first = line.find_first_not_of(" \t\r");
            if (first == std::string::npos || line[first] == '#') {
                continue;
            }
            const std::string text = line.substr(first);
            const std::size_t kind_end = text.find_first_of(" \t");
            const std::string kind = kind_end == std::string::npos ? text : text.substr(0, kind_end);
            const std::string rest = kind_end == std::string::npos ? std::string() : text.substr(kind_end + 1);
            const std::size_t target_end = rest.find('|');
            const std::string target = (target_end == std::string::npos ? rest : rest.substr(0, target_end));
            const std::size_t sep = target.rfind("::");
            if ((kind != "exclude" && kind != "wrapper") || sep == std::string::npos) {
                std::fprintf(stderr, "trust-import: error: invalid projection rule '%s'\n", line.c_str());
                return 1;
            }
            trust_import::ProjectionRule rule;
            rule.m_kind = kind == "exclude" ? trust_import::ProjectionRule::Kind::Exclude : trust_import::ProjectionRule::Kind::Wrapper;
            rule.m_owner = target.substr(0, sep);
            rule.m_member = target.substr(sep + 2);
            while (!rule.m_owner.empty() && rule.m_owner.back() == ' ') {
                rule.m_owner.pop_back();
            }
            while (!rule.m_member.empty() && rule.m_member.back() == ' ') {
                rule.m_member.pop_back();
            }
            if (target_end != std::string::npos) {
                const std::string payload = rest.substr(target_end + 1);
                const std::size_t bar = payload.find('|');
                const std::string declaration = (bar == std::string::npos ? payload : payload.substr(0, bar));
                const std::size_t start = declaration.find_first_not_of(" \t");
                if (start != std::string::npos) {
                    const std::size_t end = declaration.find_last_not_of(" \t\r");
                    rule.m_declaration = declaration.substr(start, end - start + 1);
                }
                if (bar != std::string::npos) {
                    const std::string comment = payload.substr(bar + 1);
                    const std::size_t cs = comment.find_first_not_of(" \t\r");
                    if (cs != std::string::npos) {
                        rule.m_comment = comment.substr(cs);
                    }
                }
            }
            if (rule.m_kind == trust_import::ProjectionRule::Kind::Wrapper && rule.m_declaration.empty()) {
                std::fprintf(stderr, "trust-import: error: wrapper projection rule needs a declaration\n");
                return 1;
            }
            bool matched = false;
            for (const trust_import::Entity& entity : merged.module.m_entities) {
                if (entity.m_cpp_qualified_name != rule.m_owner) {
                    continue;
                }
                for (const trust_import::MemberDecl& member : entity.m_members) {
                    if (member.m_name == rule.m_member) {
                        matched = true;
                    }
                }
            }
            if (!matched) {
                std::fprintf(stderr, "trust-import: error: projection rule refers to unknown member '%s::%s'\n", rule.m_owner.c_str(), rule.m_member.c_str());
                return 1;
            }
            options.m_projections.push_back(std::move(rule));
        }
    }
    const std::string text = trust_import::emitModule(merged.module, options);

    if (command_line.m_dry_run) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }

    std::ofstream output(command_line.m_output_path, std::ios::binary | std::ios::trunc);
    if (!output) {
        std::fprintf(stderr, "trust-import: error: cannot write '%s'\n", command_line.m_output_path.c_str());
        return 1;
    }
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!output) {
        std::fprintf(stderr, "trust-import: error: failed while writing '%s'\n", command_line.m_output_path.c_str());
        return 1;
    }
    if (!command_line.m_quiet) {
        std::fprintf(stderr, "trust-import: written %s (%zu entities, %zu standards)\n", command_line.m_output_path.c_str(), merged.module.m_entities.size(),
                     standards.size());
    }
    return 0;
}
