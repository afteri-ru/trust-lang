#include "pipeline/backend/backend_prepare.hpp"

#include "driver/codegen_args.hpp"
#include "location/module_name.hpp"
#include "module_loader/module_loader.hpp"
#include "pipeline/modules/artifacts.hpp"
#include "pipeline/paths/paths.hpp"
#include "pipeline/run/run.hpp"
#include "utils/error.hpp"
#include "utils/hash.hpp"

#include <filesystem>
#include <string>
#include <utility>

namespace trust::backend {

namespace {

std::string moduleEntryFor(const ModuleLoader& loader, ModuleIndex module) {
    return moduleEntryIdent(loader.moduleLogicalName(module));
}

} // namespace

void prepareCppStage(StagePrepareContext& ctx, BackendRequest& req) {
    EXPECT(ctx.loader != nullptr && ctx.opts != nullptr && "cpp prepare requires host options and module loader");
    EXPECT(ctx.semantics != nullptr && "cpp prepare requires the semantic model");
    EXPECT(ctx.programCppIndex != nullptr && "cpp prepare requires the program cpp index target");
    CppTarget& target = req.requireSlot<&BackendRequest::cpp>("cpp stage requested without CppTarget");
    *ctx.programCppIndex = target.index;
    target.representations = ctx.representations;
    ctx.packageHeaders = packageHeaders(*ctx.loader, *ctx.opts, ctx.mainModuleIndex);
    ctx.packageHeaderNames = PackageHeaderNameContext{&ctx.packageHeaders, ctx.loader};
    ctx.packageHeaderOf = PackageHeaderResolver{&ctx.packageHeaderNames, &packageHeaderNameOf};
    target.packageHeaderOf = &ctx.packageHeaderOf;
    ctx.mainHeaderInput = buildCppHeaderInput(*ctx.loader, *ctx.semantics, ctx.mainModuleIndex, {},
                                              ctx.opts->single_file && !moduleHasEntryFunction(*ctx.loader, ctx.mainModuleIndex));
    target.mainHeaderInput = &ctx.mainHeaderInput;
    if (ctx.opts->single_file) {
        target.entryFunctionName = moduleEntryFor(*ctx.loader, ctx.mainModuleIndex);
    }
    if (!target.deferSave && !target.path.empty()) {
        target.programRecord = buildProgramRecord(std::filesystem::path(ctx.opts->input_file), *ctx.loader, ctx.mainModuleIndex, *ctx.opts);
        target.codegenArgsRecord = codegenArgsRecord(*ctx.opts);
    }
}

void prepareVerifyStage(StagePrepareContext& ctx, BackendRequest& req) {
    EXPECT(ctx.opts != nullptr && "verify prepare requires host options");
    VerifyTarget& target = req.requireSlot<&BackendRequest::verify>("verify stage requested without VerifyTarget");
    if (ctx.opts->input_file.empty()) {
        return;
    }
    const std::filesystem::path build_dir = computeBuildDir(*ctx.opts);
    std::filesystem::path cert = build_dir / std::filesystem::path(ctx.opts->input_file).stem();
    cert += ".trustcert";
    target.certificatePath = std::move(cert);
    const auto input_hash = utils::md5HexFile(ctx.opts->input_file);
    if (!input_hash.has_value()) {
        FAULT("certificate input hash requires a readable input file: {}", ctx.opts->input_file);
    }
    target.inputHash = *input_hash;
}

} // namespace trust::backend