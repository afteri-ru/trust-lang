// Архив build-каталога для скачивания (trust-lsp `--emit-build-dir`): транспиляция входного
// текста во временный build-каталог (single-file, как `--run`) и упаковка в tar.gz без компиляции.
#include "builddriver/build.hpp"

#include "package/package.hpp"
#include "pipeline/pipeline.hpp"
#include "session/context.hpp"
#include "trust/version.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace trust {

namespace {

/// Временный build-каталог удаляется на выходе (в т.ч. по ошибке) — дерево проекта не сорится.
struct WorkDirGuard {
    std::filesystem::path path;
    ~WorkDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

} // namespace

std::filesystem::path emitBuildDirArchive(const std::string& trust_code, const std::filesystem::path& emit_dir, std::string& out_error) {
    namespace fs = std::filesystem;
    out_error.clear();
    std::error_code ec;
    fs::create_directories(emit_dir, ec);
    if (ec) {
        out_error = "cannot create output directory '" + emit_dir.string() + "': " + ec.message();
        return {};
    }
    const fs::path work = emit_dir / "work";
    fs::create_directories(work, ec);
    if (ec) {
        out_error = "cannot create work directory '" + work.string() + "': " + ec.message();
        return {};
    }
    WorkDirGuard workGuard{work};

    const fs::path source = work / "program.src";
    {
        std::ofstream ofs(source, std::ios::binary);
        if (!ofs) {
            out_error = "cannot create source file in " + emit_dir.string();
            return {};
        }
        ofs << trust_code;
        if (!ofs) {
            out_error = "cannot write source file in " + emit_dir.string();
            return {};
        }
    }

    PipelineOpts opts;
    opts.input_file = source.string();
    opts.temp_dir = work.string();
    opts.compile_mode = CompileMode::Executable;
    opts.emit_build_dir_only = true;
    // Архив собирается пользователем без компилятора TrustLang: single-file режим даёт
    // самодостаточный `.cppt` без отдельного `_main.cppt` (единый переносимый build.conf).
    opts.single_file = true;

    Context ctx;
    MapperFile inputFile = ctx.source().loadFile(opts.input_file);
    Pipeline pipeline(ctx, opts);
    try {
        if (compileProgram(pipeline, opts, inputFile) != 0) {
            out_error = "build-dir emission failed (trust pipeline error)";
            return {};
        }
    } catch (const std::exception& e) {
        out_error = std::string("build-dir emission failed: ") + e.what();
        return {};
    }

    // Архив лежит ВНЕ work (tar иначе видит изменение каталога при чтении).
    const fs::path archive = emit_dir / ("trust-lang-" + std::string(TRUST_VERSION_FULL) + "-generated.tar.gz");
    fs::remove(archive, ec);
    if (!createTarGz(work, archive, out_error)) {
        return {};
    }
    if (!fs::is_regular_file(archive, ec) || ec) {
        out_error = "archive not produced";
        return {};
    }
    return archive;
}

} // namespace trust