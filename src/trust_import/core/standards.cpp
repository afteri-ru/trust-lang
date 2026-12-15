#include "trust_import/standards.hpp"

#include <algorithm>
#include <cstdio>

namespace trust_import {

std::string CppStandard::name() const {
    return "c++" + std::to_string(year);
}

const std::vector<CppStandard>& allStandards() {
    static const std::vector<CppStandard> standards = [] {
        std::vector<CppStandard> out;
        for (const int year : kStandardYears) {
            out.push_back(CppStandard{year});
        }
        return out;
    }();
    return standards;
}

std::optional<CppStandard> parseStandard(std::string_view text) {
    std::string_view digits = text;
    if (digits.starts_with("c++")) {
        digits.remove_prefix(3);
    } else if (digits.starts_with("C++")) {
        digits.remove_prefix(3);
    } else {
        return std::nullopt;
    }
    if (digits.empty()) {
        return std::nullopt;
    }
    int year = 0;
    for (const char symbol : digits) {
        if (symbol < '0' || symbol > '9') {
            return std::nullopt;
        }
        year = year * 10 + (symbol - '0');
    }
    for (const int known : kStandardYears) {
        if (known == year) {
            return CppStandard{year};
        }
    }
    return std::nullopt;
}

std::optional<std::vector<CppStandard>> parseStandardList(std::string_view text) {
    if (text == "all") {
        return allStandards();
    }
    std::vector<CppStandard> out;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const std::size_t comma = text.find(',', begin);
        const std::size_t end = (comma == std::string_view::npos) ? text.size() : comma;
        std::string_view item = text.substr(begin, end - begin);
        while (!item.empty() && item.front() == ' ') {
            item.remove_prefix(1);
        }
        while (!item.empty() && item.back() == ' ') {
            item.remove_suffix(1);
        }
        if (item.empty()) {
            return std::nullopt;
        }
        const std::optional<CppStandard> parsed = parseStandard(item);
        if (!parsed.has_value()) {
            return std::nullopt;
        }
        out.push_back(*parsed);
        if (comma == std::string_view::npos) {
            break;
        }
        begin = comma + 1;
    }
    if (out.empty()) {
        return std::nullopt;
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end(), [](const CppStandard& a, const CppStandard& b) { return a == b; }), out.end());
    return out;
}

bool StandardRange::contains(CppStandard standard) const {
    if (standard < first) {
        return false;
    }
    if (!last.has_value()) {
        return true;
    }
    return standard.year < last->year;
}

std::vector<StandardRange> foldToRanges(const std::vector<CppStandard>& visible) {
    std::vector<StandardRange> ranges;
    if (visible.empty()) {
        return ranges;
    }
    std::vector<CppStandard> sorted = visible;
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end(), [](const CppStandard& a, const CppStandard& b) { return a == b; }), sorted.end());

    std::size_t index = 0;
    while (index < sorted.size()) {
        std::size_t next = index + 1;
        while (next < sorted.size()) {
            const int current_year = sorted[next - 1].year;
            const int candidate = sorted[next].year;
            // Соседние в ПОЛНОМ перечне стандарты образуют непрерывный диапазон.
            const std::vector<CppStandard>& known = allStandards();
            std::size_t known_current = known.size();
            std::size_t known_candidate = known.size();
            for (std::size_t probe = 0; probe < known.size(); ++probe) {
                if (known[probe].year == current_year) {
                    known_current = probe;
                }
                if (known[probe].year == candidate) {
                    known_candidate = probe;
                }
            }
            if (known_current == known.size() || known_candidate != known_current + 1) {
                break;
            }
            ++next;
        }
        StandardRange range;
        range.first = sorted[index];
        const bool reaches_end = sorted[next - 1].year == kStandardYears[std::size(kStandardYears) - 1];
        if (!reaches_end) {
            // Верхняя граница — следующий по перечню стандарт: диапазон полуоткрытый [first, last).
            for (std::size_t probe = 0; probe + 1 < allStandards().size(); ++probe) {
                if (allStandards()[probe].year == sorted[next - 1].year) {
                    range.last = allStandards()[probe + 1];
                    break;
                }
            }
        }
        ranges.push_back(range);
        index = next;
    }
    return ranges;
}

std::string rangeArguments(const StandardRange& range) {
    if (!range.last.has_value()) {
        return "\"" + range.first.name() + "\"";
    }
    return "\"" + range.first.name() + "\", \"" + range.last->name() + "\"";
}

bool coversAll(const StandardRange& range, const std::vector<CppStandard>& requested) {
    if (requested.empty()) {
        return false;
    }
    std::vector<CppStandard> sorted = requested;
    std::sort(sorted.begin(), sorted.end());
    for (const CppStandard& standard : sorted) {
        if (!range.contains(standard)) {
            return false;
        }
    }
    return true;
}

std::string standardsCatalogText() {
    std::string text = "Supported C++ standards:";
    for (const CppStandard& standard : allStandards()) {
        text += " " + standard.name();
    }
    text += "\nWindows are half-open [first, last): cpp_std(\"c++20\",\"c++23\") applies to c++20 and newer, not to c++23 and newer.\n";
    return text;
}

} // namespace trust_import
