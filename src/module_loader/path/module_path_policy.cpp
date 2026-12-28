#include "module_loader/path/module_path_policy.hpp"

#include "location/module_name.hpp"

#include <algorithm>
#include <cstdlib>
#include <system_error>
#include <utility>

namespace trust::module_path {

fs::path canonicalPath(const fs::path& path) {
    std::error_code ec;
    fs::path canonical = fs::weakly_canonical(path, ec);
    return ec ? path : canonical;
}

void appendUniqueCanonical(std::vector<fs::path>& out, const fs::path& path) {
    fs::path canonical = canonicalPath(path);
    if (std::find(out.begin(), out.end(), canonical) == out.end()) {
        out.push_back(std::move(canonical));
    }
}

namespace {

bool validComponent(std::string_view component) {
    return isValidModuleNameComponent(component);
}

struct ResolvedPath {
    fs::path path;
    std::string error;
};

/// Кандидат резолва: путь и корень поиска.
struct ResolvedCandidate {
    fs::path path;
    fs::path root;
};

/// Результат единого резолвера: канонизированные кандидаты (без дублей) ЛИБО первая ошибка.
struct ResolveResult {
    std::vector<ResolvedCandidate> candidates;
    std::string error;
};

/// Канонизирует пути и убирает дубликаты (один файл из нескольких корней).
std::vector<ResolvedCandidate> uniqueCandidates(std::vector<ResolvedCandidate> candidates) {
    std::vector<ResolvedCandidate> unique;
    unique.reserve(candidates.size());
    for (ResolvedCandidate& candidate : candidates) {
        candidate.path = canonicalPath(candidate.path);
        bool seen = false;
        for (const ResolvedCandidate& existing : unique) {
            if (existing.path == candidate.path) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            unique.push_back(std::move(candidate));
        }
    }
    return unique;
}

/// ЕДИНСТВЕННЫЙ резолвер пути модуля внутри корня: модуль — файл `<components>.src`.
ResolvedPath resolveInPath(const fs::path& root, const ModulePath& target) {
    ResolvedPath result;
    const std::vector<std::string>& parts = target.components;
    if (parts.empty()) {
        result.error = "invalid path component";
        return result;
    }
    for (const std::string& part : parts) {
        if (!validComponent(part)) {
            result.error = "invalid path component '" + part + "'";
            return result;
        }
    }
    fs::path current = root;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        current /= parts[i];
        std::error_code ec;
        if (!fs::is_directory(current, ec)) {
            result.error = "no directory '" + current.string() + "'";
            return result;
        }
    }
    const fs::path file = current / (parts.back() + ".src");
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        result.error = "no source file '" + file.string() + "'";
        return result;
    }
    result.path = file;
    return result;
}

/// ЕДИНСТВЕННАЯ точка резолва по корням поиска: перебор корней + канонизация/дедуп.
/// Первая ошибка резолва сохраняется — вызывающий обязан её использовать (без silent fallback).
ResolveResult resolveAcrossRoots(const ModulePath& path, const std::vector<fs::path>& roots) {
    ResolveResult result;
    std::vector<ResolvedCandidate> matches;
    for (const fs::path& root : roots) {
        const ResolvedPath resolved = resolveInPath(root, path);
        if (!resolved.error.empty()) {
            if (result.error.empty()) {
                result.error = resolved.error;
            }
            continue;
        }
        matches.push_back(ResolvedCandidate{resolved.path, root});
    }
    result.candidates = uniqueCandidates(std::move(matches));
    return result;
}

bool addDirectModuleFiles(const fs::path& dir, std::vector<fs::path>& files, std::string& out_error) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry& entry = *it;
        std::error_code type_ec;
        const bool regular = entry.is_regular_file(type_ec);
        if (type_ec) {
            out_error = "cannot inspect '" + entry.path().string() + "': " + type_ec.message();
            return false;
        }
        if (regular && entry.path().extension() == ".src") {
            files.push_back(entry.path());
        }
    }
    if (ec) {
        out_error = "cannot scan package directory '" + dir.string() + "': " + ec.message();
        return false;
    }
    return true;
}

} // namespace

std::vector<fs::path> collectPackageFiles(const fs::path& root, std::string& out_error) {
    out_error.clear();
    std::vector<fs::path> files;
    if (!addDirectModuleFiles(root, files, out_error)) {
        return {};
    }
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry& entry = *it;
        std::error_code type_ec;
        const bool directory = entry.is_directory(type_ec);
        if (type_ec) {
            out_error = "cannot inspect '" + entry.path().string() + "': " + type_ec.message();
            return {};
        }
        if (!directory) {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (!name.empty() && name.front() == '.') {
            continue;
        }
        if (!addDirectModuleFiles(entry.path(), files, out_error)) {
            return {};
        }
    }
    if (ec) {
        out_error = "cannot scan package root '" + root.string() + "': " + ec.message();
        return {};
    }
    std::sort(files.begin(), files.end());
    return files;
}

TargetFiles resolveModuleFile(const ModulePath& path, const std::vector<fs::path>& roots) {
    TargetFiles result;
    const ResolveResult resolved = resolveAcrossRoots(path, roots);
    if (resolved.candidates.empty()) {
        std::string tried;
        for (const fs::path& root : roots) {
            if (!tried.empty()) {
                tried += ", ";
            }
            tried += root.string();
        }
        result.error = (resolved.error.empty() ? "module not found" : resolved.error) + " (roots tried: " + tried + ")";
        return result;
    }
    if (resolved.candidates.size() > 1) {
        result.error = "module is ambiguous (multiple candidates)";
        return result;
    }
    const ResolvedCandidate& candidate = resolved.candidates.front();
    result.scopeRoot = candidate.root;
    result.files.push_back(candidate.path);
    return result;
}

void appendEnvList(std::vector<fs::path>& out, const char* env_name) {
    const char* env = std::getenv(env_name);
    if (env == nullptr || *env == '\0') {
        return;
    }
    const std::string paths(env);
    std::size_t pos = 0;
    while (pos <= paths.size()) {
        const std::size_t sep = paths.find(':', pos);
        const std::string dir = paths.substr(pos, sep == std::string::npos ? std::string::npos : sep - pos);
        if (!dir.empty()) {
            out.emplace_back(dir);
        }
        if (sep == std::string::npos) {
            break;
        }
        pos = sep + 1;
    }
}

} // namespace trust::module_path
