#include "trust_import/naming.hpp"

#include <cctype>

namespace trust_import {

std::vector<std::string> splitQualifiedName(std::string_view qualified_name) {
    std::vector<std::string> segments;
    std::size_t begin = 0;
    while (begin <= qualified_name.size()) {
        const std::size_t separator = qualified_name.find("::", begin);
        const std::size_t end = (separator == std::string_view::npos) ? qualified_name.size() : separator;
        if (end > begin) {
            segments.emplace_back(qualified_name.substr(begin, end - begin));
        }
        if (separator == std::string_view::npos) {
            break;
        }
        begin = separator + 2;
    }
    return segments;
}

std::string shortName(std::string_view qualified_name) {
    const std::size_t separator = qualified_name.rfind("::");
    if (separator == std::string_view::npos) {
        return std::string(qualified_name);
    }
    return std::string(qualified_name.substr(separator + 2));
}

bool isImportableName(std::string_view trust_name) {
    if (trust_name.empty()) {
        return false;
    }
    const std::string last = shortName(trust_name);
    if (last.empty()) {
        return false;
    }
    if (last.size() >= 2 && last[0] == '_' && last[1] == '_') {
        return false;
    }
    if (last.size() >= 2 && last[0] == '_' && std::isupper(static_cast<unsigned char>(last[1])) != 0) {
        return false;
    }
    return true;
}

std::string modulePathForHeader(std::string_view header_path) {
    const std::size_t separator = header_path.find_last_of("/\\");
    const std::string_view file_name = (separator == std::string_view::npos) ? header_path : header_path.substr(separator + 1);
    const std::size_t dot = file_name.find_last_of('.');
    std::string stem = (dot == std::string_view::npos) ? std::string(file_name) : std::string(file_name.substr(0, dot));
    if (stem.empty()) {
        stem = "cpp";
    }
    std::string path = "trust_";
    for (const char symbol : stem) {
        const bool safe = (symbol >= 'a' && symbol <= 'z') || (symbol >= 'A' && symbol <= 'Z') || (symbol >= '0' && symbol <= '9') || symbol == '_';
        path.push_back(safe ? symbol : '_');
    }
    return path;
}

std::string moduleHeaderLine(std::string_view module_path) {
    return "\\\\" + std::string(module_path) + ";";
}

} // namespace trust_import