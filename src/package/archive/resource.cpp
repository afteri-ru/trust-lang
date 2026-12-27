// Доступ к пакетам ресурсов toolchain (<share/trust>/<name>.trust) и чтение записей архива
// без распаковки на диск.
#include "package/archive/archive_io.hpp"
#include "package/manifest.hpp"
#include "package/package.hpp"

#include "utils/hash.hpp"
#include "utils/utils.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h> // ::getpid() — уникальный временный каталог кэша на процесс

#include <fcntl.h>
#include <sys/file.h>

namespace trust {

namespace fs = std::filesystem;

std::optional<fs::path> resourceDirectory() {
    // Корень ресурсов: env TRUST_RESOURCE_DIR либо <...>/share/trust относительно exe
    // (с подъёмом вверх: dev `_build/trustc` -> `_build/share/trust`, install
    // `<prefix>/bin/trustc` -> `<prefix>/share/trust`).
    std::error_code ec;
    if (const char* env = std::getenv("TRUST_RESOURCE_DIR"); env != nullptr && *env != '\0') {
        fs::path p(env);
        if (!fs::is_directory(p, ec)) {
            return std::nullopt;
        }
        return p;
    }
    const fs::path exe = utils::executablePath();
    if (exe.empty()) {
        return std::nullopt;
    }
    fs::path dir = exe.parent_path();
    for (int up = 0; up < 4; ++up) {
        std::error_code probe;
        fs::path cand = dir / "share" / "trust";
        if (fs::is_directory(cand, probe)) {
            return cand;
        }
        fs::path parent = dir.parent_path();
        if (parent == dir || parent.empty()) {
            break;
        }
        dir = std::move(parent);
    }
    return std::nullopt;
}

std::optional<fs::path> locateResourcePackage(std::string_view name) {
    if (!isValidPackageName(name)) {
        return std::nullopt;
    }

    std::error_code ec;
    const std::optional<fs::path> root = resourceDirectory();
    if (!root) {
        return std::nullopt;
    }

    fs::path archive = *root / (std::string(name) + ".trust");
    ec.clear();
    if (!fs::is_regular_file(archive, ec) || ec) {
        return std::nullopt;
    }
    return archive;
}

// Одно верифицированное извлечение архива обслуживает и сборку build-каталогов, и
// чтения stdlib-исходников. Ключ — MD5 архива; LRU 30 суток; пользовательские пакеты не кэшируются.
// Запись создаётся только успешной extractAndVerifyPackage с атомарным rename.
namespace {

constexpr auto kStdlibCachePruneAfter = std::chrono::days(30);

// Корень кэша stdlib; пустой путь — кэш недоступен (нет XDG/HOME).
fs::path stdlibCacheRoot() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] == '/') {
        return fs::path(xdg) / "trust-lang" / "stdlib";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
        return fs::path(home) / ".cache" / "trust-lang" / "stdlib";
    }
    return {};
}

// Запись в силе, если это каталог с манифестом и provenance ресурсного пакета совпадает с
// текущим компилятором: атомарный rename при создании исключает «полуготовые» записи.
bool isStdlibCacheEntryValid(const fs::path& entry) {
    std::error_code ec;
    if (!fs::is_directory(entry, ec) || !fs::is_regular_file(entry / "trust.toml", ec)) {
        return false;
    }
    std::string provenance_error;
    return package::detail::verifyToolchainPackageProvenance(entry, provenance_error);
}

// Touch записи + удаление чужих записей старше 30 суток. Гигиена кэша не влияет на
// корректность сборки, поэтому ошибки — best-effort (молчаливое продолжение уместно).
void touchAndPruneStdlibCache(const fs::path& entry) {
    std::error_code ec;
    fs::last_write_time(entry, fs::file_time_type::clock::now(), ec);
    std::error_code it_ec;
    for (fs::directory_iterator it(entry.parent_path(), it_ec); !it_ec && it != fs::directory_iterator(); it.increment(it_ec)) {
        if (it->path() == entry) {
            continue;
        }
        std::error_code lm_ec;
        const auto last_used = fs::last_write_time(it->path(), lm_ec);
        if (!lm_ec && fs::file_time_type::clock::now() - last_used > kStdlibCachePruneAfter) {
            fs::remove_all(it->path(), lm_ec);
        }
    }
}

// Существующая валидная запись кэша (touch + prune при обращении).
std::optional<fs::path> stdlibCacheEntry() {
    const fs::path root = stdlibCacheRoot();
    if (root.empty()) {
        return std::nullopt;
    }
    const std::optional<fs::path> archive = locateResourcePackage("stdlib");
    if (!archive) {
        return std::nullopt;
    }
    const std::optional<std::string> key = utils::md5HexFile(*archive);
    if (!key) {
        return std::nullopt;
    }
    const fs::path entry = root / *key;
    if (!isStdlibCacheEntryValid(entry)) {
        return std::nullopt;
    }
    touchAndPruneStdlibCache(entry);
    return entry;
}

} // namespace

namespace {

// Межпроцессная блокировка создания записи кэша: параллельные компиляции не должны распаковывать
// один архив одновременно (иначе verify видит недописанный каталог). Файл блокировки лежит вне
// каталога записей, чтобы LRU-чистка его не удаляла.
class CacheCreateLock {
  public:
    explicit CacheCreateLock(const fs::path& path) {
        m_fd = ::open(path.c_str(), O_CREAT | O_WRONLY, 0644);
        if (m_fd >= 0) {
            ::flock(m_fd, LOCK_EX);
        }
    }
    ~CacheCreateLock() {
        if (m_fd >= 0) {
            ::flock(m_fd, LOCK_UN);
            ::close(m_fd);
        }
    }
    CacheCreateLock(const CacheCreateLock&) = delete;
    CacheCreateLock& operator=(const CacheCreateLock&) = delete;

  private:
    int m_fd = -1;
};

} // namespace

// Гарантирует наличие валидной записи (строит при промахе). kUnavailable — кэш невозможно
// использовать (нет XDG/HOME, ошибка прав/распаковки/целостности); вызывающий продолжает прямой
// распаковкой с повторной проверкой целостности архива (или выдаёт диагностику).
StdlibCacheResult ensureStdlibCacheEntry() {
    StdlibCacheResult result;
    const fs::path root = stdlibCacheRoot();
    if (root.empty()) {
        return result;
    }
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        result.error = "cannot create cache directory '" + root.string() + "': " + ec.message();
        return result;
    }
    const std::optional<fs::path> archive = locateResourcePackage("stdlib");
    if (!archive) {
        result.error = "standard library package 'stdlib.trust' is not available in the toolchain resource directory";
        return result;
    }
    const std::optional<std::string> key = utils::md5HexFile(*archive);
    if (!key) {
        result.error = "cannot hash standard library package '" + archive->string() + "'";
        return result;
    }
    const fs::path entry = root / *key;
    if (!isStdlibCacheEntryValid(entry)) {
        const CacheCreateLock lock(root.parent_path() / ".stdlib-create.lock");
        if (!isStdlibCacheEntryValid(entry)) { // повторная проверка под замком: возможно, создал другой процесс
            const fs::path tmp = root / (".tmp-" + std::to_string(::getpid()));
            fs::remove_all(tmp, ec);
            if (!extractAndVerifyPackage(*archive, tmp, result.error)) {
                fs::remove_all(tmp, ec);
                return result;
            }
            fs::rename(tmp, entry, ec);
            if (ec) {
                result.error = "cannot create stdlib cache entry '" + entry.string() + "': " + ec.message();
                fs::remove_all(tmp, ec);
            }
        }
    }
    if (!isStdlibCacheEntryValid(entry)) {
        if (result.error.empty()) {
            result.error = "cannot create stdlib cache entry '" + entry.string() + "'";
        }
        return result;
    }
    touchAndPruneStdlibCache(entry);
    result.status = StdlibCacheStatus::kHit;
    result.entry = entry;
    result.error.clear();
    return result;
}

bool readPackageEntry(const fs::path& archive, std::string_view relPath, std::string& out_content, std::string& out_error) {
    out_content.clear();
    if (relPath.empty()) {
        out_error = "empty package entry path";
        return false;
    }
    std::vector<std::string> entries;
    if (!package::detail::listEntries(archive, entries, out_error)) {
        return false;
    }
    std::string_view want = relPath;
    while (want.starts_with("./")) {
        want.remove_prefix(2);
    }
    std::string actual;
    for (const std::string& entry : entries) {
        if (!package::detail::isSafeEntry(entry)) {
            out_error = "unsafe archive entry '" + entry + "'";
            return false;
        }
        if (package::detail::stripDotSlash(entry) == want) {
            actual = entry;
            break;
        }
    }
    if (actual.empty()) {
        out_error = "no '" + std::string(want) + "' in package '" + archive.string() + "'";
        return false;
    }
    return package::detail::readEntry(archive, actual, out_content, out_error);
}

namespace {

// Provenance ресурсного архива без распаковки: `[build].toolchain` должен совпадать с текущим
// компилятором (смешанная установка отвергается; см. package::detail::verifyToolchainPackageProvenance).
bool verifyResourceArchiveProvenance(const fs::path& archive, std::string& out_error) {
    std::string manifest_text;
    if (!readPackageEntry(archive, std::string(PackageManifest::kFileName), manifest_text, out_error)) {
        return false;
    }
    PackageManifest manifest;
    if (!parseManifest(manifest_text, manifest, out_error, ManifestVersion::Optional)) {
        return false;
    }
    return package::detail::checkToolchainProvenance(manifest.toolchain(), out_error);
}

} // namespace

std::optional<std::string> readResourcePackageEntry(std::string_view packageName, std::string_view relPath) {
    // stdlib-исходники (dsl/src, iterator/src, async, builtin/string) читаются на
    // КАЖДОЙ компиляции: пофайловое чтение из архива (tar+gzip подпроцесс на файл) дорого;
    // из распакованного кэша — обычное чтение файла. Прочие пакеты и отсутствующие в кэше
    // записи — через архив.
    if (packageName == "stdlib" && !relPath.empty() && relPath.front() != '/') {
        const std::optional<fs::path> entry = stdlibCacheEntry();
        if (entry) {
            fs::path cached = *entry / fs::path(relPath);
            if (package::detail::isSafeEntry(relPath)) {
                if (auto content = utils::FileIO::read<std::string>(cached); content) {
                    return content;
                }
            }
        }
    }
    const std::optional<fs::path> archive = locateResourcePackage(packageName);
    if (!archive) {
        return std::nullopt;
    }
    std::string provenance_error;
    if (!verifyResourceArchiveProvenance(*archive, provenance_error)) {
        return std::nullopt;
    }
    std::string content;
    std::string error;
    if (!readPackageEntry(*archive, relPath, content, error)) {
        return std::nullopt;
    }
    return content;
}

} // namespace trust
