#include "trust_import/merge.hpp"

#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace trust_import {

std::string entityKey(const Entity& entity) {
    return std::to_string(static_cast<int>(entity.m_kind)) + "|" + entity.m_cpp_qualified_name + "|" + entity.m_signature;
}

namespace {

void reportDiagnostic(const std::string& text) {
    llvm::errs() << "trust-import: error: " << text << "\n";
}

std::string memberKey(const MemberDecl& member) {
    std::string key = std::to_string(static_cast<int>(member.m_kind)) + "|" + member.m_name + "|" + member.m_trust_type;
    for (const ParamDecl& param : member.m_params) {
        key += "|" + param.m_trust_type;
    }
    return key;
}

std::string attributeKey(const std::vector<TrustAttribute>& attributes) {
    std::vector<std::string> names;
    names.reserve(attributes.size());
    for (const TrustAttribute& attribute : attributes) {
        names.push_back(attribute.m_name);
    }
    std::sort(names.begin(), names.end());
    std::string key;
    for (const std::string& name : names) {
        key += name;
        key.push_back(';');
    }
    return key;
}

/// Один диапазон на сущность: разрыв для одной сигнатуры невыразим (компилятор отвергает
/// повторное объявление того же trust-имени). Непрерывный набор схлопывается в диапазон.
bool singleRangeOf(std::vector<CppStandard> visible, StandardRange& range) {
    std::sort(visible.begin(), visible.end());
    visible.erase(std::unique(visible.begin(), visible.end()), visible.end());
    const std::vector<StandardRange> ranges = foldToRanges(visible);
    if (ranges.size() != 1) {
        return false;
    }
    range = ranges.front();
    return true;
}

void appendRequiredHeaders(Entity& entity, const std::vector<HeaderRequirement>& headers) {
    for (const HeaderRequirement& header : headers) {
        const bool present = std::any_of(entity.m_required_headers.begin(), entity.m_required_headers.end(),
                                         [&header](const HeaderRequirement& existing) { return existing.m_path == header.m_path; });
        if (!present) {
            entity.m_required_headers.push_back(header);
        }
    }
}

} // namespace

MergeResult mergeFragments(const std::vector<Fragment>& fragments, const std::vector<std::string>& header_paths, const std::string& module_path,
                           const std::vector<std::string>& links, const std::vector<CppStandard>& requested_standards,
                           const std::vector<HeaderAvailability>& availability) {
    MergeResult result;

    // Сущность -> набор стандартов; для класса дополнительно член -> набор стандартов.
    struct Accumulated {
        Entity m_entity;
        std::vector<CppStandard> m_standards;
        std::string m_entity_attributes;
        std::map<std::string, std::vector<CppStandard>> m_member_standards;
        std::map<std::string, MemberDecl> m_members;
        std::map<std::string, std::string> m_member_attributes;
        std::vector<std::string> m_member_order; ///< порядок объявления (из самого полного фрагмента)
        std::size_t m_largest_member_count = 0;
    };
    std::map<std::string, Accumulated> merged;

    for (const Fragment& fragment : fragments) {
        for (const Entity& entity : fragment.m_entities) {
            const std::string key = entityKey(entity);
            const std::string attributes = attributeKey(entity.m_attributes);
            auto found = merged.find(key);
            if (found == merged.end()) {
                Accumulated accumulated;
                accumulated.m_entity = entity;
                accumulated.m_standards.push_back(fragment.m_standard);
                accumulated.m_entity_attributes = attributes;
                accumulated.m_largest_member_count = entity.m_members.size();
                for (const MemberDecl& member : entity.m_members) {
                    const std::string member_key_value = memberKey(member);
                    accumulated.m_member_standards[member_key_value].push_back(fragment.m_standard);
                    accumulated.m_member_attributes.emplace(member_key_value, attributeKey(member.m_attributes));
                    accumulated.m_members.emplace(member_key_value, member);
                    accumulated.m_member_order.push_back(member_key_value);
                }
                merged.emplace(key, std::move(accumulated));
                continue;
            }
            Accumulated& current = found->second;
            if (current.m_entity_attributes != attributes) {
                reportDiagnostic("entity '" + entity.m_cpp_qualified_name +
                                 "' has a different imported attribute contract in different C++ standards; one declaration cannot express it");
                return result;
            }
            current.m_standards.push_back(fragment.m_standard);
            appendRequiredHeaders(current.m_entity, entity.m_required_headers);
            // Порядок членов берётся из самого полного фрагмента: это порядок объявления в
            // заголовке, а не порядок появления членов в поздних стандартах.
            const bool order_from_this_fragment = entity.m_members.size() > current.m_largest_member_count;
            if (order_from_this_fragment) {
                current.m_largest_member_count = entity.m_members.size();
                current.m_member_order.clear();
                for (const MemberDecl& member : entity.m_members) {
                    current.m_member_order.push_back(memberKey(member));
                }
            }
            for (const MemberDecl& member : entity.m_members) {
                const std::string member_key_value = memberKey(member);
                const std::string member_attributes = attributeKey(member.m_attributes);
                auto member_found = current.m_member_standards.find(member_key_value);
                if (member_found == current.m_member_standards.end()) {
                    current.m_member_standards.emplace(member_key_value, std::vector<CppStandard>{fragment.m_standard});
                    current.m_member_attributes.emplace(member_key_value, member_attributes);
                    current.m_members.emplace(member_key_value, member);
                    continue;
                }
                if (current.m_member_attributes.at(member_key_value) != member_attributes) {
                    reportDiagnostic("member '" + member.m_name + "' of '" + entity.m_cpp_qualified_name +
                                     "' has a different imported attribute contract in different C++ standards; one declaration cannot express it");
                    return result;
                }
                member_found->second.push_back(fragment.m_standard);
            }
        }
    }

    std::map<std::string, StandardRange> header_ranges;
    for (const HeaderAvailability& header : availability) {
        StandardRange range;
        if (!singleRangeOf(header.m_standards, range)) {
            reportDiagnostic("header '" + header.m_path + "' is available in non-contiguous C++ standards; a single include window cannot express it");
            return result;
        }
        header_ranges.emplace(header.m_path, range);
    }

    ImportModule module;
    module.m_header_paths = header_paths;
    module.m_module_path = module_path;
    module.m_links = links;
    module.m_requested_standards = requested_standards;

    for (auto& entry : merged) {
        Accumulated& accumulated = entry.second;
        Entity& entity = accumulated.m_entity;
        entity.m_visible_standards = accumulated.m_standards;
        if (!singleRangeOf(entity.m_visible_standards, entity.m_range)) {
            reportDiagnostic("entity '" + entity.m_cpp_qualified_name +
                             "' is visible in non-contiguous C++ standards; a single TrustLang declaration cannot express it");
            return result;
        }
        for (HeaderRequirement& header : entity.m_required_headers) {
            const auto found = header_ranges.find(header.m_path);
            if (found == header_ranges.end()) {
                reportDiagnostic("internal error: no availability recorded for required header '" + header.m_path + "'");
                return result;
            }
            header.m_range = found->second;
        }
        entity.m_members.clear();
        std::vector<std::string> unique_order;
        for (const std::string& key : accumulated.m_member_order) {
            if (std::find(unique_order.begin(), unique_order.end(), key) == unique_order.end()) {
                unique_order.push_back(key);
            }
        }
        for (const std::string& ordered_key : unique_order) {
            auto member_found = accumulated.m_members.find(ordered_key);
            if (member_found == accumulated.m_members.end()) {
                continue;
            }
            MemberDecl& member = member_found->second;
            member.m_visible_standards = accumulated.m_member_standards.at(ordered_key);
            if (!singleRangeOf(member.m_visible_standards, member.m_range)) {
                reportDiagnostic("member '" + member.m_name + "' of '" + entity.m_cpp_qualified_name +
                                 "' is visible in non-contiguous C++ standards; a single declaration cannot express it");
                return result;
            }
            entity.m_members.push_back(member);
        }
        module.m_entities.push_back(entity);
    }

    std::set<std::string> seen_findings;
    for (const Fragment& fragment : fragments) {
        for (const AttributeFinding& finding : fragment.m_findings) {
            const std::string key = finding.m_file + "|" + std::to_string(finding.m_line) + "|" + std::to_string(finding.m_column) + "|" + finding.m_entity +
                                    "|" + finding.m_attribute;
            if (seen_findings.insert(key).second) {
                result.m_findings.push_back(finding);
            }
        }
    }

    result.module = std::move(module);
    result.ok = true;
    return result;
}

} // namespace trust_import
