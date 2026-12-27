#include "pipeline/backend/stages.hpp"
#include "pipeline/backend/backend_plugin.hpp"
#include "pipeline/pipeline.hpp"

#include "analysis/modes.hpp"
#include "module_loader/module_loader.hpp"
#include "session/context.hpp"
#include "target/target.hpp"
#include "types/type_system.hpp"
#include "utils/io/io.hpp"

#include <gtest/gtest.h>

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace trust {
namespace {

using backend::BackendAbi;
using backend::BackendRequest;
using backend::BackendServices;
using backend::BackendStage;
using backend::CppArtifact;
using backend::StageOutputs;

// [layer.owner-transfer]: стадия получает read-model порт прогона, а не мутабельный агрегат `Context`.
static_assert(std::is_same_v<std::remove_cvref_t<decltype(std::declval<BackendServices>().services)>, RunServices>,
              "BackendServices must expose the run read-model port ([layer.owner-transfer])");
static_assert(!std::is_constructible_v<BackendServices, Context&, const Options&, ModuleLoader&>,
              "BackendServices must not be constructible from the mutable Context ([layer.owner-transfer])");

// Контракт стадий — value-тип; артефакты стадий живут в агрегате прогона по композиции ([layer.owner-transfer]/[backend.no-reanalysis]).
static_assert(!std::is_polymorphic_v<StageOutputs>, "StageOutputs must be a value contract");
static_assert(!std::is_base_of_v<StageOutputs, PipelineResult>, "PipelineResult holds stage artifacts by composition");

std::vector<std::string> g_calls;

bool requestAlways(const BackendRequest&) noexcept {
    return true;
}

bool requestNever(const BackendRequest&) noexcept {
    return false;
}

StageOutcome runA(backend::StageId, BackendServices&, const backend::BackendAbi* /*plugin*/, const BackendRequest&, StageOutputs&) {
    g_calls.emplace_back("a");
    return StageOutcome::Done;
}

StageOutcome runnerA(backend::StageId, BackendServices&, const BackendRequest&, StageOutputs&) {
    return StageOutcome::Done;
}

StageOutcome runB(backend::StageId, BackendServices&, const backend::BackendAbi* /*plugin*/, const BackendRequest&, StageOutputs&) {
    g_calls.emplace_back("b");
    return StageOutcome::Done;
}

StageOutcome runNoWork(backend::StageId, BackendServices&, const backend::BackendAbi* /*plugin*/, const BackendRequest&, StageOutputs&) {
    g_calls.emplace_back("nowork");
    return StageOutcome::NoWork;
}

StageOutcome runError(backend::StageId, BackendServices&, const backend::BackendAbi* /*plugin*/, const BackendRequest&, StageOutputs&) {
    g_calls.emplace_back("error");
    return StageOutcome::Error;
}

/// Строка таблицы стадий (единый источник имён/предикатов/тел стадий).
const backend::BackendStage& stageOf(backend::StageId kind) {
    return backend::kBackendStages[static_cast<std::size_t>(kind)];
}

class BackendStageTest : public ::testing::Test {
  protected:
    void SetUp() override {
        g_calls.clear();
        m_ctx.setTypes(&m_types);
        m_ctx.setTarget(&m_target);
        m_loader = std::make_unique<ModuleLoader>(m_ctx);
        m_opts.allow_semantic_on_errors = true;
    }

    BackendServices services() { return BackendServices{m_ctx.runServices(), m_opts, m_ctx.declCppFacts()}; }

    BackendRequest makeRequest(const HirModule* hir, const flow::MirModule* mir) {
        return BackendRequest{.ctx = backend::StageContext{.hir = hir, .mir = mir, .modes = m_modes}};
    }

    Context m_ctx;
    TypeSystem m_types{m_ctx.diag(), m_ctx.opts()};
    TargetContract m_target;
    PipelineOpts m_opts;
    std::unique_ptr<ModuleLoader> m_loader;
    HirModule m_hir{std::vector<AstNodePtr>{}};
    flow::MirModule m_mir;
    analysis::BehavioralModes m_modes;
};

void prepareA(backend::StagePrepareContext&, BackendRequest&) {
    g_calls.emplace_back("prepare");
}

TEST_F(BackendStageTest, RunsRequestedStagesInTableOrder) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runA, nullptr, false, requestAlways},
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runB, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_TRUE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"a", "b"}));
}

TEST_F(BackendStageTest, PrepareRunsBeforeBody) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runA, &prepareA, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    backend::StagePrepareContext prepare;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_TRUE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out, &prepare));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"prepare", "a"}));
}

TEST_F(BackendStageTest, SkipsUnrequestedStage) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runA, nullptr, false, requestNever},
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runB, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_TRUE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"b"}));
}

TEST_F(BackendStageTest, NoWorkDoesNotStopPipeline) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runNoWork, nullptr, false, requestAlways},
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runB, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_TRUE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"nowork", "b"}));
}

TEST_F(BackendStageTest, ErrorStopsPipeline) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runError, nullptr, false, requestAlways},
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runB, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_FALSE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_EQ(g_calls, (std::vector<std::string>{"error"}));
}

// Представление не построено (прогон без семантики/после ICE): запрошенная стадия не запускается,
// оркестратор сообщает внутреннюю ошибку.
TEST_F(BackendStageTest, MissingPrerequisiteReportsErrorAndStops) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::HostStub, std::nullopt, backend::BackendCapability::None, runA, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(nullptr, nullptr); // HIR не построен
    EXPECT_FALSE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_TRUE(g_calls.empty());
    EXPECT_GT(m_ctx.diag().errorCount(), 0);
}

// Связь «стадия → плагин» — данными таблицы ([fact.owner]/[pipeline.declarative]): запрошенная стадия с плагином, но без
// загруженного плагина, останавливает конвейер fail-closed (диагностика), а не ICE; стадия не
// запускается. В этой конфигурации SMT-плагина нет (ключ сборки OFF).
#ifndef TRUST_HAS_SMT_BACKEND
TEST_F(BackendStageTest, RequestedStageWithMissingPluginStopsFailClosed) {
    const BackendStage stages[] = {
        {backend::StageBodyKind::Instrument, backend::BackendId::Smt, backend::BackendCapability::None, runA, nullptr, false, requestAlways},
    };
    BackendServices svc = services();
    StageOutputs out;
    BackendRequest req = makeRequest(&m_hir, &m_mir);
    EXPECT_FALSE(backend::runBackendStages(stages, backend::backendRegistry(), svc, req, out));
    EXPECT_TRUE(g_calls.empty());
}
#endif

TEST(BackendStageMetadataTest, NamesAreDerivedFromKind) {
    EXPECT_EQ(backend::backendStageName(backend::StageId::Solver), "solver");
    EXPECT_EQ(backend::backendStageName(backend::StageId::Cpp), "cpp");
    EXPECT_EQ(backend::backendStageName(backend::StageId::Noop), "noop");
    EXPECT_EQ(backend::kBackendStages.size(), static_cast<std::size_t>(backend::StageId::kCount));
}

// [backend.boundary-by-tool]: тело стадии инструмента живёт в плагине; единый вход — `BackendAbi::runStage(StageId, …)`.
// Host-таблица этих стадий несёт трамплин `runInstrumentStage`; host-тело задано только у `Verify`
// (домен) и стаба `Noop`; исполнитель и capability — явные данные строки.
static_assert(std::is_same_v<decltype(backend::BackendAbi::runStage), backend::StageRunner>,
              "BackendAbi must expose a single stage entry point ([backend.boundary-by-tool])");

TEST(BackendStageMetadataTest, InstrumentStagesDispatchThroughPluginTrampoline) {
    ASSERT_TRUE(stageOf(backend::StageId::Cpp).executor.has_value());
    EXPECT_EQ(stageOf(backend::StageId::Cpp).bodyKind, backend::StageBodyKind::Instrument);
    EXPECT_EQ(*stageOf(backend::StageId::Cpp).executor, backend::BackendId::Cpp);
    EXPECT_EQ(stageOf(backend::StageId::Cpp).capability, backend::BackendCapability::None);
    EXPECT_EQ(stageOf(backend::StageId::Cpp).run, &backend::runInstrumentStage);
    EXPECT_EQ(stageOf(backend::StageId::Solver).run, &backend::runInstrumentStage);
    EXPECT_EQ(stageOf(backend::StageId::Llvm).run, &backend::runInstrumentStage);
    // Host-стадии: `Verify` (результат слоя `verify`) и стаб `Noop` задают тело в host.
    EXPECT_EQ(stageOf(backend::StageId::Verify).bodyKind, backend::StageBodyKind::HostDomain);
    EXPECT_FALSE(stageOf(backend::StageId::Verify).executor.has_value());
    EXPECT_EQ(stageOf(backend::StageId::Verify).capability, backend::BackendCapability::SmtSolver);
    EXPECT_EQ(stageOf(backend::StageId::Verify).run, &backend::runVerifyStage);
    EXPECT_EQ(stageOf(backend::StageId::Noop).bodyKind, backend::StageBodyKind::HostStub);
    EXPECT_EQ(stageOf(backend::StageId::Noop).run, &backend::runNoopStage);
    EXPECT_FALSE(stageOf(backend::StageId::Noop).executor.has_value());
}

// Capability разрешается в поставщика таблицей реестра ([backend.boundary-by-tool]/[target.facts-owner]): стадия не зашивает плагин.
TEST(BackendStageMetadataTest, CapabilityResolvesToProvider) {
    const std::optional<backend::BackendId> provider = backend::backendCapabilityProvider(backend::BackendCapability::SmtSolver);
    ASSERT_TRUE(provider.has_value());
    EXPECT_EQ(*provider, backend::BackendId::Smt);
    EXPECT_FALSE(backend::backendCapabilityProvider(backend::BackendCapability::None).has_value());
}

// Политика поиска плагинов ([target.facts-owner]/[diag.fail-closed]): build-tree каталог `<exeDir>/backends` приоритетнее
// установочного `<exeDir>/`, чтобы посторонний файл в корне сборки не перекрыл плагин.
TEST(BackendPluginSearchTest, BackendsDirPrecedesExeDir) {
    const std::filesystem::path exeDir = "/opt/trust/bin";
    const std::vector<std::filesystem::path> dirs = backend::backendSearchDirs(exeDir);
    const auto exeDirIt = std::find(dirs.begin(), dirs.end(), exeDir);
    const auto backendsDirIt = std::find(dirs.begin(), dirs.end(), exeDir / "backends");
    ASSERT_NE(exeDirIt, dirs.end());
    ASSERT_NE(backendsDirIt, dirs.end());
    EXPECT_LT(std::distance(dirs.begin(), backendsDirIt), std::distance(dirs.begin(), exeDirIt));
}

TEST(BackendStageMetadataTest, CombinedSolverAndCppAreBothRequested) {
    HirModule hir{std::vector<AstNodePtr>{}};
    flow::MirModule mir;
    analysis::BehavioralModes modes;
    BackendRequest req{.ctx = backend::StageContext{.hir = &hir, .mir = &mir, .modes = modes}};
    req.smt.emplace();
    req.cpp.emplace();
    EXPECT_TRUE(stageOf(backend::StageId::Solver).requested(req));
    EXPECT_TRUE(stageOf(backend::StageId::Cpp).requested(req));
}

// Verify нужен план SMT: стадия Solver запрашивается и без собственного smt-слота.
TEST(BackendStageMetadataTest, VerifyRequestsSolverPlan) {
    HirModule hir{std::vector<AstNodePtr>{}};
    flow::MirModule mir;
    analysis::BehavioralModes modes;
    BackendRequest req{.ctx = backend::StageContext{.hir = &hir, .mir = &mir, .modes = modes}};
    EXPECT_FALSE(stageOf(backend::StageId::Solver).requested(req));
    req.verify.emplace();
    EXPECT_TRUE(stageOf(backend::StageId::Verify).requested(req));
    EXPECT_TRUE(stageOf(backend::StageId::Solver).requested(req));
}

// Единая конвенция «presence = request»: verify/noop запрашиваются наличием target-слота.
TEST(BackendStageMetadataTest, VerifyAndNoopAreRequestedByTargetPresence) {
    HirModule hir{std::vector<AstNodePtr>{}};
    flow::MirModule mir;
    analysis::BehavioralModes modes;
    BackendRequest req{.ctx = backend::StageContext{.hir = &hir, .mir = &mir, .modes = modes}};
    EXPECT_FALSE(stageOf(backend::StageId::Verify).requested(req));
    EXPECT_FALSE(stageOf(backend::StageId::Noop).requested(req));
    req.verify.emplace();
    req.noop.emplace();
    EXPECT_TRUE(stageOf(backend::StageId::Verify).requested(req));
    EXPECT_TRUE(stageOf(backend::StageId::Noop).requested(req));
}

// --- Чистая валидация ABI-дескриптора (без dlopen): загрузчик и тесты используют одни правила ---
backend::CppPackageResult stubGeneratePackage(BackendServices&, const backend::CppPackageRequest&) {
    return {};
}
solver::SolverResult stubSolverRun(const solver::SmtScript&, std::vector<std::pair<std::string, std::string>>*, solver::VerificationReport*) {
    return solver::SolverResult::kUnknown;
}
const char* stubSolverName() {
    return "none";
}
const backend::CppCodegenOps kValidCppOps{&stubGeneratePackage};
const backend::SmtOps kValidSmtOps{&stubSolverRun, &stubSolverName};

BackendAbi validCppAbi() {
    BackendAbi abi;
    abi.id = backend::BackendId::Cpp;
    abi.runStage = &runnerA;
    abi.roleOps.cpp = &kValidCppOps;
    return abi;
}

BackendAbi validSmtAbi() {
    BackendAbi abi;
    abi.id = backend::BackendId::Smt;
    abi.runStage = &runnerA;
    abi.roleOps.smt = &kValidSmtOps;
    return abi;
}

BackendAbi validLlvmAbi() {
    BackendAbi abi;
    abi.id = backend::BackendId::Llvm;
    abi.runStage = &runnerA;
    return abi;
}

TEST(BackendAbiValidationTest, AcceptsMatchingDescriptors) {
    std::string reason;
    const BackendAbi cppAbi = validCppAbi();
    EXPECT_TRUE(backend::validateBackendDescriptor(backend::BackendId::Cpp, cppAbi, &reason)) << reason;
    const BackendAbi smtAbi = validSmtAbi();
    EXPECT_TRUE(backend::validateBackendDescriptor(backend::BackendId::Smt, smtAbi, &reason)) << reason;
    const BackendAbi llvmAbi = validLlvmAbi();
    EXPECT_TRUE(backend::validateBackendDescriptor(backend::BackendId::Llvm, llvmAbi, &reason)) << reason;
}

TEST(BackendAbiValidationTest, RejectsMismatchedLayoutAndIdentity) {
    std::string reason;
    BackendAbi abi = validLlvmAbi();
    abi.abiFingerprint ^= 1ULL;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Llvm, abi, &reason));
    EXPECT_FALSE(reason.empty());

    abi = validLlvmAbi();
    abi.abiRevision += 1;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Llvm, abi, &reason));
    EXPECT_FALSE(reason.empty());

    abi = validLlvmAbi();
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Cpp, abi, &reason));
    EXPECT_FALSE(reason.empty());
}

TEST(BackendAbiValidationTest, RejectsSmtOpsWithoutSolverName) {
    std::string reason;
    BackendAbi smtAbi = validSmtAbi();
    static const backend::SmtOps incomplete{&stubSolverRun, nullptr};
    smtAbi.roleOps.smt = &incomplete;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Smt, smtAbi, &reason));
    EXPECT_FALSE(reason.empty());
}

TEST(BackendAbiValidationTest, RejectsRoleOpsThatDoNotMatchCapability) {
    std::string reason;
    BackendAbi smtWithoutOps = validSmtAbi();
    smtWithoutOps.roleOps.smt = nullptr;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Smt, smtWithoutOps, &reason));

    BackendAbi cppWithForeignOps = validCppAbi();
    cppWithForeignOps.roleOps.smt = &kValidSmtOps;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Cpp, cppWithForeignOps, &reason));
}

// Единый вход стадии: плагин, владеющий инструментальными стадиями, обязан предоставить `runStage`.
TEST(BackendAbiValidationTest, RejectsMissingStageRunner) {
    std::string reason;
    BackendAbi missingRunStage = validSmtAbi();
    missingRunStage.runStage = nullptr;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Smt, missingRunStage, &reason));
    EXPECT_FALSE(reason.empty());

    BackendAbi cppMissingRunStage = validCppAbi();
    cppMissingRunStage.runStage = nullptr;
    EXPECT_FALSE(backend::validateBackendDescriptor(backend::BackendId::Cpp, cppMissingRunStage, &reason));
    EXPECT_FALSE(reason.empty());
}

TEST(BackendRegistryTest, LoadsIntoLocalRegistryIdempotently) {
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe");
    const std::vector<std::filesystem::path> dirs = backend::backendSearchDirs(exe.parent_path());
    backend::BackendRegistry registry;
    EXPECT_FALSE(registry.available(backend::BackendId::Cpp));
    backend::loadBackendPlugins(registry, dirs);
    ASSERT_TRUE(registry.available(backend::BackendId::Cpp));
    const BackendAbi* first = registry.abi(backend::BackendId::Cpp);
    EXPECT_NE(first, nullptr);
    EXPECT_NE(&backend::backendRegistry(), &registry);
    backend::loadBackendPlugins(registry, dirs); // идемпотентно: уже загруженный не перезагружается
    EXPECT_EQ(registry.abi(backend::BackendId::Cpp), first);
}

TEST(BackendRegistryTest, RejectsForeignPluginEntryPoint) {
    const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe");
    const std::vector<std::filesystem::path> dirs = backend::backendSearchDirs(exe.parent_path());
    std::filesystem::path cppPlugin;
    for (const std::filesystem::path& dir : dirs) {
        const std::filesystem::path candidate = dir / "libtrust-cpp.so";
        std::error_code existsEc;
        if (std::filesystem::exists(candidate, existsEc) && !existsEc) {
            cppPlugin = candidate;
            break;
        }
    }
    ASSERT_FALSE(cppPlugin.empty()) << "required C++ backend plugin is missing";

    const std::filesystem::path tempDir = std::filesystem::temp_directory_path() / ("trust_backend_loader_" + std::to_string(::getpid()));
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    std::filesystem::create_directories(tempDir, ec);
    ASSERT_FALSE(ec) << ec.message();
    const std::filesystem::path fakeSmt = tempDir / "libtrust-smt.so";
    std::filesystem::create_symlink(cppPlugin, fakeSmt, ec);
    ASSERT_FALSE(ec) << ec.message();

    backend::BackendRegistry registry;
    const std::vector<std::filesystem::path> onlyFake{tempDir};
    backend::loadBackendPlugins(registry, onlyFake);
    EXPECT_FALSE(registry.available(backend::BackendId::Smt));             // чужой id в дескрипторе отвергнут
    EXPECT_FALSE(registry.failureReason(backend::BackendId::Smt).empty()); // причина отказа сохранена
    std::ostringstream captured;
    std::ostream* previous = trust::setErrs(&captured);
    EXPECT_EQ(registry.tryOps<backend::SmtOps>(backend::BackendId::Smt), nullptr);
    trust::setErrs(previous);
    EXPECT_NE(captured.str().find("the SMT backend is not available:"), std::string::npos);
    std::filesystem::remove_all(tempDir, ec);
}

// Комбинированный прогон: solver нечего доказывать (контрактов нет) -> NoWork НЕ подавляет
// C++-кодогенерацию. Это контракт стадий, а не отдельный CLI-режим.
// Требует SMT-бэкенда (runtime-плагин libtrust-smt.so) — гейтится флагом сборки.
#ifdef TRUST_HAS_SMT_BACKEND
TEST(BackendStageIntegrationTest, EmptySolverWorkDoesNotSuppressCpp) {
    Context ctx;
    PipelineOpts opts;
    MapperFile source = ctx.source().addSource("combined.src", "@main() := { };\n", true);
    Pipeline pipeline(ctx, opts);

    MapperFile cppOut = ctx.source().addOutput("combined.cppt");
    RunRequest req;
    req.smt.emplace();
    req.cpp.emplace();
    req.cpp->index = cppOut;

    PipelineResult result = pipeline.run(req, source);
    EXPECT_EQ(ctx.diag().errorCount(), 0);
    ASSERT_TRUE(result.artifacts.smt.has_value());
    EXPECT_TRUE(result.artifacts.smt->script.commands.empty());
    ASSERT_TRUE(result.artifacts.cpp.has_value());
    EXPECT_FALSE(result.artifacts.cpp->index.isInvalid());
}
#endif // TRUST_HAS_SMT_BACKEND

} // namespace
} // namespace trust
