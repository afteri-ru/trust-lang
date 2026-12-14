// Расчёт путей build-каталога и генерируемого .cppt.
#include "pipeline/paths/paths.hpp"

#include "location/module_name.hpp"
#include "utils/error.hpp"
#include "utils/utils.hpp"
#include "utils/hash.hpp"

#include <filesystem>
#include <string>

namespace trust {

std::filesystem::path computeBuildDir(const PipelineOpts& opts) {
    namespace fs = std::filesystem;
    if (!opts.temp_dir.empty()) {
        // Явный --temp-dir: каталог создаётся здесь же, иначе emit/link падает на записи
        // (литеральный путь пользователя, без подкаталога .trust). Недоступный каталог
        // диагностируется на записи выходного файла ("failed to write output file").
        std::error_code ec;
        fs::create_directories(fs::path(opts.temp_dir), ec);
        return fs::path(opts.temp_dir);
    }
    fs::path src_path(opts.input_file);
    fs::path stem = src_path.stem();
    // Каталог `.trust`: для --run - <cwd>/.trust, иначе - <каталог исходника>/.trust. Итоговый
    // build_dir = <база>/.trust/<stem> (подкаталог по имени файла, чтобы Makefile/build.conf и
    // артефакты программ с одинаковым stem из разных каталогов не перезаписывали друг друга).
    // Артефакты НЕ кладём рядом с исходником - только в скрытый `.trust`, чтобы не
    // засорять исходное дерево.
    std::string base;
    if (opts.run) {
        // При запуске шебанга cwd == каталог исходника, поэтому файлы - в локальном <src_dir>/.trust/.
        // Общий каталог <cwd>/.trust/<stem> сохраняет сверку кеша --run по относительному пути
        // (A1, см. run_cache_same_stem).
        base = ".";
    } else {
        base = src_path.parent_path().empty() ? "." : src_path.parent_path().string();
    }
    fs::path dir;
    try {
        dir = utils::resolveTempDir(base, /*create=*/true) / stem;
    } catch (const fs::filesystem_error&) {
        // I-01: дерево исходников только для чтения — писать `<src>/.trust` нельзя. Берём
        // записываемый кэш-каталог (ключ — хеш базы, чтобы разные исходники не смешивались).
        // Отсутствие доступа кэша диагностируется на записи выходного файла, без terminate.
        dir = utils::resolveCacheDir() / utils::md5Hex(base).substr(0, 12) / stem;
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    return dir;
}

std::filesystem::path computeCpptPath(const PipelineOpts& opts) {
    namespace fs = std::filesystem;
    fs::path src_path(opts.input_file);
    fs::path stem = src_path.stem();
    return computeBuildDir(opts) / translationUnitFileName(stem.string());
}

std::filesystem::path computeStdlibCpptPath(const PipelineOpts& opts) {
    return computeBuildDir(opts) / translationUnitFileName(kStdlibPackageName);
}

std::filesystem::path computeStdlibHpptPath(const PipelineOpts& opts) {
    return computeBuildDir(opts) / moduleHeaderFileName(kStdlibPackageName);
}

std::filesystem::path rootModuleHeaderPath(const std::filesystem::path& buildDir, std::string_view logicalName) {
    // Публичный заголовок headerless root (`<stem>`): та же формула `<enc>.hppt`, но root
    // допускается без префикса `\` (в отличие от импортируемых модулей).
    const std::string encoded = encodeModuleNameForIdent(logicalName);
    EXPECT(!encoded.empty() && "rootModuleHeaderPath requires a non-empty module name");
    return buildDir / moduleHeaderFileName(encoded);
}

} // namespace trust
