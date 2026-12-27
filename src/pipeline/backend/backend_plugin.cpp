#include "pipeline/backend/backend_plugin.hpp"

#include "pipeline/backend/stages.hpp"
#include "utils/dynamic_library.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"

#include <dlfcn.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust::backend {

namespace {

std::vector<std::filesystem::path> pluginDirs() {
    std::error_code ec;
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    return backendSearchDirs(ec ? std::filesystem::path{} : exe.parent_path());
}

/// Полнота таблицы операций своего вида: присутствующая таблица заполнена целиком,
/// чужая — отсутствует (ранний отказ, а не ICE при первом вызове).
bool validRoleOps(BackendId id, const BackendRoleOps& ops) noexcept {
    const BackendOpsKind kind = backendOpsKind(id);
    bool ok = true;
#define BACKEND_OPS_CHECK(k, Type, field, complete)              \
    if (kind == BackendOpsKind::k) {                             \
        ok = ok && ops.field != nullptr && complete(*ops.field); \
    } else {                                                     \
        ok = ok && ops.field == nullptr;                         \
    }
    BACKEND_OPS_KIND_LIST(BACKEND_OPS_CHECK)
#undef BACKEND_OPS_CHECK
    return ok;
}

/// Плагин `id` владеет хотя бы одной инструментальной стадией (данные таблицы `BACKEND_STAGE_LIST`).
bool ownsInstrumentStage(BackendId id) noexcept {
    for (const BackendStage& stage : kBackendStages) {
        if (stage.bodyKind == StageBodyKind::Instrument && stage.executor.has_value() && *stage.executor == id) {
            return true;
        }
    }
    return false;
}

struct LoadResult {
    const BackendAbi* abi = nullptr;
    std::string failure; ///< непусто — файл найден, но отвергнут (текст для отчёта загрузчика)
};

/// Loads the plugin for `id` if its shared library exists in any search directory.
/// Absent file => backend unavailable; present but invalid => failure text (printed by loadBackendPlugins).
LoadResult loadOne(BackendId id, std::span<const std::filesystem::path> searchDirs) {
    const std::string soname(backendPluginFileName(id));
    const std::string entry(kBackendPluginEntrySymbol);

    for (const std::filesystem::path& dir : searchDirs) {
        const std::filesystem::path path = dir / soname;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec) {
            continue;
        }
        const auto fail = [&path](std::string message) { return LoadResult{nullptr, "backend plugin " + path.string() + ": " + std::move(message)}; };
        utils::DynamicLibrary library;
        if (!library.open(path.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
            return LoadResult{nullptr, "cannot load backend plugin " + path.string() + ": " + utils::DynamicLibrary::lastError()};
        }
        auto getter = library.symbol<BackendAbiGetter>(entry.c_str());
        if (getter == nullptr) {
            return fail("no entry point '" + entry + "'");
        }
        const BackendAbi* abi = getter();
        if (abi == nullptr) {
            return LoadResult{nullptr, "backend plugin " + path.string() + " returned a null ABI descriptor"};
        }
        std::string reason;
        if (!validateBackendDescriptor(id, *abi, &reason)) {
            return fail(std::move(reason));
        }
        (void)library.release();
        return LoadResult{abi, {}};
    }
    return {}; // файл не найден — backend недоступен
}

} // namespace

/// Полная проверка дескриптора ABI. Порядок чтения полей важен: major/structSize — первые
/// поля любой версии, остальные доступны только после их совпадения.
bool validateBackendDescriptor(BackendId requested, const BackendAbi& abi, std::string* reason) noexcept {
    const auto fail = [reason](std::string_view message) noexcept {
        if (reason != nullptr) {
            *reason = std::string(message);
        }
        return false;
    };
    if (static_cast<std::size_t>(requested) >= kBackendCount || requested == BackendId::kCount) {
        return fail("invalid requested backend identity");
    }
    if (abi.abiMajor != kBackendAbiMajor) {
        return fail("backend plugin abiMajor mismatch");
    }
    if (abi.structSize != sizeof(BackendAbi)) {
        return fail("backend plugin structSize mismatch");
    }
    if (abi.abiRevision != kBackendAbiRevision) {
        return fail("backend plugin abiRevision mismatch");
    }
    if (abi.abiFingerprint != kBackendAbiFingerprint) {
        return fail("backend plugin payload layout fingerprint mismatch");
    }
    if (abi.id != requested) {
        return fail("backend plugin identity mismatch");
    }
    if (!validRoleOps(requested, abi.roleOps)) {
        return fail("backend plugin roleOps do not match the backend capability");
    }
    if ((abi.runStage != nullptr) != ownsInstrumentStage(requested)) {
        return fail("backend plugin stage runner does not match its owned stages");
    }
    return true;
}

std::vector<std::filesystem::path> backendSearchDirs(const std::filesystem::path& exeDir) {
    std::vector<std::filesystem::path> dirs;
    if (const char* env = std::getenv("TRUST_BACKEND_PATH"); env != nullptr && *env != '\0') {
        dirs.emplace_back(env);
    }
    if (!exeDir.empty()) {
        dirs.push_back(exeDir / std::string(kBackendPluginDirName));
        dirs.push_back(exeDir);
    }
    return dirs;
}

const BackendAbi* BackendRegistry::abi(BackendId id) const noexcept {
    if (static_cast<std::size_t>(id) >= kBackendCount) {
        return nullptr;
    }
    return m_slots[static_cast<std::size_t>(id)].abi;
}

bool BackendRegistry::available(BackendId id) const noexcept {
    return abi(id) != nullptr;
}

const std::string& BackendRegistry::failureReason(BackendId id) const noexcept {
    static const std::string kEmpty;
    if (static_cast<std::size_t>(id) >= kBackendCount) {
        return kEmpty;
    }
    return m_slots[static_cast<std::size_t>(id)].failure;
}

void BackendRegistry::reportUnavailable(BackendId id) const {
    const std::string& reason = failureReason(id);
    if (!reason.empty()) {
        trust::errs() << "error: the " << backendDisplayName(id) << " backend is not available: " << reason << "\n";
    } else {
        trust::errs() << "error: " << backendUnavailableMessage(id) << "\n";
    }
}

BackendRegistry& backendRegistry() noexcept {
    static BackendRegistry registry;
    return registry;
}

void loadBackendPlugins(BackendRegistry& registry, std::span<const std::filesystem::path> searchDirs) {
    for (std::size_t i = 0; i < kBackendCount; ++i) {
        if (registry.m_slots[i].abi != nullptr || !registry.m_slots[i].failure.empty()) {
            continue; // уже загружен или отвергнут (идемпотентно)
        }
        const BackendId id = static_cast<BackendId>(i);
        LoadResult result = loadOne(id, searchDirs);
        if (!result.failure.empty()) {
            trust::errs() << "error: " << result.failure << "\n";
        }
        registry.m_slots[i].abi = result.abi;
        registry.m_slots[i].failure = std::move(result.failure);
    }
}

void loadBackendPlugins() {
    const std::vector<std::filesystem::path> dirs = pluginDirs();
    loadBackendPlugins(backendRegistry(), dirs);
}

} // namespace trust::backend
