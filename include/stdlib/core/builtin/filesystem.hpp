#pragma once

// Companion header of `std::filesystem` (see `filesystem.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++17+ : `%std::filesystem::path` / `%std::filesystem::filesystem_error` / free functions
//              (canonical std types, full C++ ABI); `<filesystem>` is pulled here.
//   * C++11..14: they do not exist; the model binds `trust::Path` / `trust::FilesystemError` /
//              `trust::fs*` free functions (this header, POSIX-backed).
// The header is C++11-valid and safe under C++17+ as well.

#if __cplusplus >= 201703L
#include <filesystem>
#else

#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace trust {

/// C++11 fallback for `std::filesystem::filesystem_error` (POSIX, generic path format).
class FilesystemError : public std::system_error {
  public:
    explicit FilesystemError(const std::string& what_arg)
    : std::system_error(std::make_error_code(std::errc::io_error), what_arg) {}
};

/// C++11 fallback for `std::filesystem::path` (POSIX lexical rules, narrow encoding).
class Path {
  public:
    Path() {}
    Path(const std::string& value)
    : m_path(value) {}
    Path(const char* value)
    : m_path(value != nullptr ? value : "") {}

    const std::string& string() const noexcept { return m_path; }
    const std::string& generic_string() const noexcept { return m_path; }
    const char* c_str() const noexcept { return m_path.c_str(); }
    bool empty() const noexcept { return m_path.empty(); }

    bool is_absolute() const noexcept { return !m_path.empty() && m_path[0] == '/'; }
    bool is_relative() const noexcept { return !is_absolute(); }
    bool has_root_name() const noexcept { return false; }
    bool has_root_directory() const noexcept { return is_absolute(); }
    bool has_root_path() const noexcept { return is_absolute(); }

    int compare(const Path& other) const noexcept {
        if (m_path < other.m_path) {
            return -1;
        }
        if (m_path > other.m_path) {
            return 1;
        }
        return 0;
    }

    Path parent_path() const {
        if (m_path.empty()) {
            return Path();
        }
        std::string::size_type end = m_path.size();
        while (end > 1 && m_path[end - 1] == '/') {
            --end;
        }
        if (end == 1 && m_path[0] == '/') {
            return Path();
        }
        const std::string::size_type slash = m_path.rfind('/', end - 1);
        if (slash == std::string::npos) {
            return Path();
        }
        if (slash == 0) {
            return Path("/");
        }
        return Path(m_path.substr(0, slash));
    }

    Path filename() const {
        if (m_path.empty() || m_path[m_path.size() - 1] == '/') {
            return Path();
        }
        const std::string::size_type slash = m_path.rfind('/');
        if (slash == std::string::npos) {
            return Path(m_path);
        }
        return Path(m_path.substr(slash + 1));
    }

    Path extension() const {
        const Path name = filename();
        const std::string& n = name.m_path;
        const std::string::size_type dot = n.rfind('.');
        if (dot == std::string::npos || dot == 0) {
            return Path();
        }
        return Path(n.substr(dot));
    }

    Path stem() const {
        const Path name = filename();
        const std::string& n = name.m_path;
        const std::string::size_type dot = n.rfind('.');
        if (dot == std::string::npos || dot == 0) {
            return name;
        }
        return Path(n.substr(0, dot));
    }

    bool has_filename() const noexcept { return !filename().m_path.empty(); }
    bool has_stem() const noexcept { return !stem().m_path.empty(); }
    bool has_extension() const noexcept { return !extension().m_path.empty(); }
    bool has_parent_path() const noexcept { return !parent_path().m_path.empty(); }

    Path relative_path() const {
        if (!is_absolute()) {
            return Path(m_path);
        }
        std::string::size_type i = 0;
        while (i < m_path.size() && m_path[i] == '/') {
            ++i;
        }
        return Path(m_path.substr(i));
    }
    bool has_relative_path() const noexcept {
        if (!is_absolute()) {
            return !m_path.empty();
        }
        return m_path.find_first_not_of('/') != std::string::npos;
    }

    Path& replace_extension(const Path& replacement) {
        std::string repl = replacement.m_path;
        if (!repl.empty() && repl[0] != '.') {
            repl = "." + repl;
        }
        const Path stemPart = stem();
        const Path parent = parent_path();
        std::string out;
        if (has_parent_path()) {
            out = parent.m_path;
            if (!out.empty() && out[out.size() - 1] != '/') {
                out += '/';
            }
        }
        out += stemPart.m_path;
        out += repl;
        m_path = out;
        return *this;
    }

    Path& remove_filename() {
        if (!has_filename()) {
            return *this;
        }
        const std::string::size_type slash = m_path.rfind('/');
        if (slash == std::string::npos) {
            m_path.clear();
        } else {
            m_path.resize(slash + 1);
        }
        return *this;
    }

    Path lexically_normal() const;
    Path lexically_relative(const Path& base) const;

  private:
    std::string m_path;
};

namespace fs_detail {

inline std::vector<std::string> splitComponents(const std::string& p) {
    std::vector<std::string> parts;
    std::size_t i = 0;
    while (i < p.size()) {
        while (i < p.size() && p[i] == '/') {
            ++i;
        }
        const std::size_t start = i;
        while (i < p.size() && p[i] != '/') {
            ++i;
        }
        if (i > start) {
            parts.push_back(p.substr(start, i - start));
        }
    }
    return parts;
}

} // namespace fs_detail

inline Path Path::lexically_normal() const {
    const bool absolute = is_absolute();
    std::vector<std::string> parts;
    for (const std::string& comp : fs_detail::splitComponents(m_path)) {
        if (comp == ".") {
            continue;
        }
        if (comp == "..") {
            if (!parts.empty() && parts.back() != "..") {
                parts.pop_back();
            } else if (!absolute) {
                parts.push_back(comp);
            }
            continue;
        }
        parts.push_back(comp);
    }
    std::string out;
    if (absolute) {
        out = "/";
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out += '/';
        }
        out += parts[i];
    }
    if (out.empty() && !m_path.empty()) {
        out = ".";
    }
    return Path(out);
}

inline Path Path::lexically_relative(const Path& base) const {
    const Path selfNorm = lexically_normal();
    const Path baseNorm = base.lexically_normal();
    if (selfNorm.is_absolute() != baseNorm.is_absolute()) {
        return Path();
    }
    if (selfNorm.m_path == baseNorm.m_path) {
        return Path(".");
    }
    const std::vector<std::string> a = fs_detail::splitComponents(baseNorm.m_path);
    const std::vector<std::string> b = fs_detail::splitComponents(selfNorm.m_path);
    std::size_t common = 0;
    while (common < a.size() && common < b.size() && a[common] == b[common]) {
        ++common;
    }
    if (common == 0 && (selfNorm.is_absolute() || baseNorm.is_absolute())) {
        return Path();
    }
    std::string out;
    for (std::size_t i = common; i < a.size(); ++i) {
        if (!out.empty()) {
            out += '/';
        }
        out += "..";
    }
    for (std::size_t i = common; i < b.size(); ++i) {
        if (!out.empty()) {
            out += '/';
        }
        out += b[i];
    }
    if (out.empty()) {
        out = ".";
    }
    return Path(out);
}

namespace fs_detail {

inline std::string errnoText(const char* op) {
    return std::string(op) + ": " + std::strerror(errno);
}

inline bool statPath(const Path& p, struct stat* st, bool follow) {
    const int rc = follow ? ::stat(p.c_str(), st) : ::lstat(p.c_str(), st);
    if (rc != 0 && errno != ENOENT && errno != ENOTDIR) {
        throw FilesystemError(errnoText("stat"));
    }
    return rc == 0;
}

inline Path joinPath(const Path& a, const Path& b) {
    if (a.empty()) {
        return b;
    }
    const std::string s = a.string();
    if (s[s.size() - 1] == '/') {
        return Path(s + b.string());
    }
    return Path(s + "/" + b.string());
}

} // namespace fs_detail

inline bool fsExists(const Path& p) {
    struct stat st;
    return fs_detail::statPath(p, &st, true);
}
inline bool fsIsDirectory(const Path& p) {
    struct stat st;
    return fs_detail::statPath(p, &st, true) && S_ISDIR(st.st_mode);
}
inline bool fsIsRegularFile(const Path& p) {
    struct stat st;
    return fs_detail::statPath(p, &st, true) && S_ISREG(st.st_mode);
}
inline bool fsIsSymlink(const Path& p) {
    struct stat st;
    return fs_detail::statPath(p, &st, false) && S_ISLNK(st.st_mode);
}
inline bool fsEquivalent(const Path& a, const Path& b) {
    struct stat sa;
    struct stat sb;
    if (!fs_detail::statPath(a, &sa, true) || !fs_detail::statPath(b, &sb, true)) {
        throw FilesystemError("equivalent: path does not exist");
    }
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
}
inline bool fsCreateDirectory(const Path& p) {
    if (::mkdir(p.c_str(), 0777) == 0) {
        return true;
    }
    if (errno == EEXIST && fsIsDirectory(p)) {
        return false;
    }
    throw FilesystemError(fs_detail::errnoText("mkdir"));
}
inline bool fsCreateDirectories(const Path& p) {
    if (p.empty() || fsIsDirectory(p)) {
        return false;
    }
    bool created = false;
    const Path parent = p.parent_path();
    if (!parent.empty() && !fsIsDirectory(parent)) {
        created = fsCreateDirectories(parent);
    }
    if (fsCreateDirectory(p)) {
        created = true;
    }
    return created;
}
inline bool fsRemove(const Path& p) {
    if (::remove(p.c_str()) == 0) {
        return true;
    }
    if (errno == ENOENT) {
        return false;
    }
    throw FilesystemError(fs_detail::errnoText("remove"));
}
inline std::uint64_t fsRemoveAll(const Path& p) {
    struct stat st;
    if (!fs_detail::statPath(p, &st, false)) {
        return 0;
    }
    if (!S_ISDIR(st.st_mode)) {
        return fsRemove(p) ? 1 : 0;
    }
    DIR* dir = ::opendir(p.c_str());
    if (dir == nullptr) {
        throw FilesystemError(fs_detail::errnoText("opendir"));
    }
    std::uint64_t count = 0;
    while (struct dirent* entry = ::readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        count += fsRemoveAll(fs_detail::joinPath(p, Path(entry->d_name)));
    }
    ::closedir(dir);
    if (::rmdir(p.c_str()) != 0) {
        throw FilesystemError(fs_detail::errnoText("rmdir"));
    }
    return count + 1;
}
inline void fsRename(const Path& from, const Path& to) {
    if (::rename(from.c_str(), to.c_str()) != 0) {
        throw FilesystemError(fs_detail::errnoText("rename"));
    }
}
inline bool fsCopyFile(const Path& from, const Path& to) {
    FILE* in = std::fopen(from.c_str(), "rb");
    if (in == nullptr) {
        throw FilesystemError(fs_detail::errnoText("fopen"));
    }
    FILE* out = std::fopen(to.c_str(), "wb");
    if (out == nullptr) {
        const std::string msg = fs_detail::errnoText("fopen");
        std::fclose(in);
        throw FilesystemError(msg);
    }
    char buffer[8192];
    std::size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof(buffer), in)) > 0) {
        if (std::fwrite(buffer, 1, n, out) != n) {
            const std::string msg = fs_detail::errnoText("fwrite");
            std::fclose(in);
            std::fclose(out);
            throw FilesystemError(msg);
        }
    }
    const bool ok = std::ferror(in) == 0;
    std::fclose(in);
    std::fclose(out);
    return ok;
}
inline void fsCopy(const Path& from, const Path& to) {
    if (!fsIsDirectory(from)) {
        (void)fsCopyFile(from, to);
        return;
    }
    (void)fsCreateDirectories(to);
    DIR* dir = ::opendir(from.c_str());
    if (dir == nullptr) {
        throw FilesystemError(fs_detail::errnoText("opendir"));
    }
    while (struct dirent* entry = ::readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        fsCopy(fs_detail::joinPath(from, Path(entry->d_name)), fs_detail::joinPath(to, Path(entry->d_name)));
    }
    ::closedir(dir);
}
inline std::uint64_t fsFileSize(const Path& p) {
    struct stat st;
    if (!fs_detail::statPath(p, &st, true) || !S_ISREG(st.st_mode)) {
        throw FilesystemError("file_size: not a regular file");
    }
    return static_cast<std::uint64_t>(st.st_size);
}
inline void fsResizeFile(const Path& p, std::uint64_t size) {
    if (::truncate(p.c_str(), static_cast<off_t>(size)) != 0) {
        throw FilesystemError(fs_detail::errnoText("truncate"));
    }
}
inline Path fsCurrentPath() {
    char buffer[4096];
    if (::getcwd(buffer, sizeof(buffer)) == nullptr) {
        throw FilesystemError(fs_detail::errnoText("getcwd"));
    }
    return Path(buffer);
}
inline Path fsTempDirectoryPath() {
    const char* tmp = std::getenv("TMPDIR");
    if (tmp != nullptr && tmp[0] != '\0') {
        return Path(tmp);
    }
    return Path("/tmp");
}
inline Path fsAbsolute(const Path& p) {
    if (p.is_absolute()) {
        return p.lexically_normal();
    }
    return fs_detail::joinPath(fsCurrentPath(), p).lexically_normal();
}
inline Path fsCanonical(const Path& p) {
    char buffer[PATH_MAX];
    if (::realpath(p.c_str(), buffer) == nullptr) {
        throw FilesystemError(fs_detail::errnoText("realpath"));
    }
    return Path(buffer);
}
inline Path fsWeaklyCanonical(const Path& p) {
    try {
        return fsCanonical(p);
    } catch (const FilesystemError&) {
        return fsAbsolute(p);
    }
}

} // namespace trust

#endif