// Разрешение линковочного контракта пакетов: `[[artifact]]`/`[[link.headers]]` -> LinkPlan.
// Модель манифеста принадлежит `package`; эта единица трансляции только проецирует её.
#include "toolchain/build/link_plan.hpp"

#include "package/manifest.hpp"
#include "toolchain/runtime/runtime_locator.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace trust::toolchain {

namespace {

struct Provider {
    PackageArtifact artifact;
    std::filesystem::path packageDir;
};

struct HeaderRule {
    std::vector<std::string> libs;
    std::filesystem::path packageDir;
};

/// Путь пакета относительно каталога сборки (для package-relative путей build.conf).
std::string relativeToRoot(const std::filesystem::path& path, const std::filesystem::path& root) {
    std::error_code ec;
    std::filesystem::path rel = std::filesystem::relative(path, root, ec);
    return ec ? path.generic_string() : rel.generic_string();
}

void appendUnique(std::vector<std::string>& values, std::string value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(std::move(value));
    }
}

} // namespace
bool resolveLinkPlan(const std::filesystem::path& root, const std::filesystem::path& stdlib_root, const std::vector<std::string>& headers,
                     const std::vector<std::string>& linkLibs, LinkPlan& out, std::string& out_error) {
    namespace fs = std::filesystem;
    out = LinkPlan{};
    out_error.clear();

    // -- Сбор манифестов: stdlib (линковочный контракт тулчейна) и provider-пакеты. --
    // Один пакет может быть представлен двумя каталогами (материализованный stdlib-контракт и
    // распакованный пакет в `packages/`): дедупликация по имени пакета (первый — приоритетнее).
    std::vector<fs::path> packageDirs;
    if (!stdlib_root.empty() && fs::is_regular_file(stdlib_root / std::string(PackageManifest::kFileName))) {
        packageDirs.push_back(stdlib_root);
    }
    {
        std::error_code ec;
        for (const fs::directory_entry& entry : fs::directory_iterator(root / "packages", ec)) {
            if (ec) {
                break;
            }
            std::error_code entryEc;
            if (entry.is_directory(entryEc) && fs::is_regular_file(entry.path() / std::string(PackageManifest::kFileName), entryEc)) {
                packageDirs.push_back(entry.path());
            }
        }
    }

    std::map<std::string, Provider> providers;
    std::map<std::string, HeaderRule> headerRules;
    std::set<std::string> seenPackages;
    for (const fs::path& dir : packageDirs) {
        PackageManifest manifest;
        std::string manifestError;
        if (!parseManifestFile(dir / std::string(PackageManifest::kFileName), manifest, manifestError, ManifestVersion::Optional)) {
            out_error = "cannot read package manifest '" + dir.string() + "': " + manifestError;
            return false;
        }
        if (!seenPackages.insert(std::string(manifest.name())).second) {
            continue; // тот же пакет уже учтён в каталоге с приоритетом
        }
        for (const PackageArtifact& artifact : manifest.artifacts()) {
            for (const std::string& logical : artifact.provides) {
                auto [it, inserted] = providers.emplace(logical, Provider{artifact, dir});
                if (!inserted) {
                    out_error = "artifact '" + logical + "' is provided by both '" + it->second.packageDir.string() + "' and '" + dir.string() + "'";
                    return false;
                }
            }
            for (const std::string& required : artifact.requiresLibs) {
                if (std::find(artifact.provides.begin(), artifact.provides.end(), required) != artifact.provides.end()) {
                    out_error = "artifact '" + artifact.provides.front() + "' requires itself ('" + required + "')";
                    return false;
                }
            }
        }
        for (const PackageHeaderLink& link : manifest.headerLinks()) {
            headerRules[link.header] = HeaderRule{link.libs, dir};
        }
    }
    // -- Разрешение логических имён в флаги компоновки (транзитивно по `requires`). --
    std::set<std::string> emitted;
    std::function<bool(const std::string&)> emitArtifact = [&](const std::string& logical) -> bool {
        if (!emitted.insert(logical).second) {
            return true; // уже разрешён (в т.ч. цикл requires) — не дублируем
        }
        auto it = providers.find(logical);
        if (it == providers.end()) {
            // Логическое имя без провайдера — системная библиотека (`@[link("m")@]` -> -lm).
            out.libs.push_back("-l" + logical);
            return true;
        }
        const Provider& provider = it->second;
        switch (provider.artifact.kind) {
        case ArtifactKind::System:
        case ArtifactKind::Toolchain: {
            // A declared toolchain capability is a DEPLOYMENT fact, not a compiler build
            // flag ([fact.owner]: single owner — the toolchain resource set). A kind="toolchain"
            // artifact that declares capabilities is usable only if its backing toolchain
            // libraries are present next to the compiler; otherwise the requirement is
            // diagnosed BEFORE linking instead of surfacing as a raw "-l..." link error.
            if (provider.artifact.kind == ArtifactKind::Toolchain && !provider.artifact.capabilities.empty()) {
                for (const std::string& lib : provider.artifact.libs) {
                    if (locateToolchainLibrary(lib).empty()) {
                        out_error = "provider artifact '" + logical + "' requires capability '" + provider.artifact.capabilities.front() +
                                    "' (toolchain library '" + lib + "' is not available)";
                        return false;
                    }
                }
            }
            for (const std::string& lib : provider.artifact.libs) {
                out.libs.push_back("-l" + lib);
            }
            break;
        }
        case ArtifactKind::Package: {
            for (const std::string& lib : provider.artifact.libs) {
                const fs::path file = provider.packageDir / lib;
                std::error_code ec;
                if (!fs::is_regular_file(file, ec)) {
                    out_error = "package artifact '" + logical + "' refers to missing file '" + file.string() + "'";
                    return false;
                }
                appendUnique(out.libs, relativeToRoot(file, root));
            }
            break;
        }
        case ArtifactKind::Source: {
            const std::vector<std::string>& files = provider.artifact.sources.empty() ? provider.artifact.libs : provider.artifact.sources;
            for (const std::string& source : files) {
                const fs::path file = provider.packageDir / source;
                std::error_code ec;
                if (!fs::is_regular_file(file, ec)) {
                    out_error = "package artifact '" + logical + "' refers to missing source '" + file.string() + "'";
                    return false;
                }
                appendUnique(out.sources, relativeToRoot(file, root));
            }
            break;
        }
        }
        for (const std::string& option : provider.artifact.linkOptions) {
            appendUnique(out.linkOptions, option);
        }
        for (const std::string& required : provider.artifact.requiresLibs) {
            if (!emitArtifact(required)) {
                return false;
            }
        }
        return true;
    };

    // -- Правила «используемый заголовок -> логические библиотеки». --
    for (const std::string& header : headers) {
        auto rule = headerRules.find(header);
        if (rule == headerRules.end()) {
            continue;
        }
        // Заголовок найден в пакете: его каталог и `include` попадают в include-пути сборки.
        const std::string pkgRel = relativeToRoot(rule->second.packageDir, root);
        appendUnique(out.includes, pkgRel);
        std::error_code ec;
        if (fs::is_directory(rule->second.packageDir / "include", ec)) {
            appendUnique(out.includes, pkgRel + "/include");
        }
        for (const std::string& logical : rule->second.libs) {
            if (!emitArtifact(logical)) {
                return false;
            }
        }
    }

    // -- Явные `@[link("...")@]`: логическое имя или готовая системная библиотека. --
    for (std::string logical : linkLibs) {
        if (logical.rfind("-l", 0) == 0) {
            logical.erase(0, 2);
        }
        if (!logical.empty() && !emitArtifact(logical)) {
            return false;
        }
    }

    // Дубли флагов не меняют линковку: убираем их, сохраняя порядок первого появления.
    std::vector<std::string> uniqueLibs;
    for (const std::string& lib : out.libs) {
        appendUnique(uniqueLibs, lib);
    }
    out.libs = std::move(uniqueLibs);
    return true;
}

} // namespace trust::toolchain