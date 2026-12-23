#pragma once

// Контракт бэкенда: value-типы стадий и идентичность плагинов (детали — MEMORY.md).

#include "analysis/modes.hpp"
#include "driver/options.hpp"
#include "ir/cfg.hpp"
#include "ir/hir_module.hpp"
#include "location/location.hpp"
#include "location/module_index.hpp"
#include "pipeline/backend/cpp_backend_contract.hpp"
#include "pipeline/backend/llvm_backend_contract.hpp"
#include "pipeline/backend/smt_backend_contract.hpp"
#include "pipeline/backend/verify_backend_contract.hpp"
#include "pipeline/run/outcome.hpp"
#include "representation/table.hpp"
#include "session/run_services.hpp"
#include "utils/error.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

class DeclCppFacts;

namespace backend {

class BackendRegistry;

/// Единый источник видов внестадийных операций: (kind, ops type, field, complete fn).
/// Определение оставлено для развёртки в `backend_abi.hpp` (таблица/доступ) и загрузчике (валидация).
#define BACKEND_OPS_KIND_LIST(M)                             \
    M(CppCodegen, CppCodegenOps, cpp, cppCodegenOpsComplete) \
    M(Smt, SmtOps, smt, smtOpsComplete)

/// Вид внестадийных операций плагина (столбец `BACKEND_PLUGIN_LIST`).
enum class BackendOpsKind {
    None,
#define BACKEND_OPS_ENUM(kind, type, field, complete) kind,
    BACKEND_OPS_KIND_LIST(BACKEND_OPS_ENUM)
#undef BACKEND_OPS_ENUM
};

/// Плагины бэкендов: столбцы label / display / selectable (`--backend=`) / вид операций.
#define BACKEND_PLUGIN_LIST(M)                           \
    M(Cpp, cpp, "C++", true, BackendOpsKind::CppCodegen) \
    M(Llvm, llvm, "LLVM", true, BackendOpsKind::None)    \
    M(Smt, smt, "SMT", false, BackendOpsKind::Smt)

#define BACKEND_PLUGIN_ENUM(Name, label, display, selectable, ops) Name,
enum class BackendId { BACKEND_PLUGIN_LIST(BACKEND_PLUGIN_ENUM) kCount };
#undef BACKEND_PLUGIN_ENUM

#define BACKEND_PLUGIN_LABEL(Name, label, display, selectable, ops) #label,
inline constexpr std::string_view kBackendLabels[] = {BACKEND_PLUGIN_LIST(BACKEND_PLUGIN_LABEL)};
#undef BACKEND_PLUGIN_LABEL

#define BACKEND_PLUGIN_DISPLAY(Name, label, display, selectable, ops) display,
inline constexpr std::string_view kBackendDisplayNames[] = {BACKEND_PLUGIN_LIST(BACKEND_PLUGIN_DISPLAY)};
#undef BACKEND_PLUGIN_DISPLAY

#define BACKEND_PLUGIN_SELECTABLE(Name, label, display, selectable, ops) selectable,
inline constexpr bool kBackendSelectable[] = {BACKEND_PLUGIN_LIST(BACKEND_PLUGIN_SELECTABLE)};
#undef BACKEND_PLUGIN_SELECTABLE

#define BACKEND_PLUGIN_OPS(Name, label, display, selectable, ops) ops,
inline constexpr BackendOpsKind kBackendOpsKinds[] = {BACKEND_PLUGIN_LIST(BACKEND_PLUGIN_OPS)};
#undef BACKEND_PLUGIN_OPS

#undef BACKEND_PLUGIN_LIST

inline constexpr std::size_t kBackendCount = static_cast<std::size_t>(BackendId::kCount);
static_assert(sizeof(kBackendLabels) / sizeof(kBackendLabels[0]) == kBackendCount, "BACKEND_PLUGIN_LIST must label every BackendId");
static_assert(sizeof(kBackendDisplayNames) / sizeof(kBackendDisplayNames[0]) == kBackendCount, "BACKEND_PLUGIN_LIST must name every BackendId");
static_assert(sizeof(kBackendSelectable) / sizeof(kBackendSelectable[0]) == kBackendCount, "BACKEND_PLUGIN_LIST must mark every BackendId selectable or not");
static_assert(sizeof(kBackendOpsKinds) / sizeof(kBackendOpsKinds[0]) == kBackendCount, "BACKEND_PLUGIN_LIST must assign ops kind to every BackendId");

[[nodiscard]] constexpr std::string_view backendLabel(BackendId id) noexcept {
    return kBackendLabels[static_cast<std::size_t>(id)];
}
[[nodiscard]] constexpr std::string_view backendDisplayName(BackendId id) noexcept {
    return kBackendDisplayNames[static_cast<std::size_t>(id)];
}
[[nodiscard]] constexpr BackendOpsKind backendOpsKind(BackendId id) noexcept {
    return kBackendOpsKinds[static_cast<std::size_t>(id)];
}
[[nodiscard]] constexpr bool isSelectableBackend(BackendId id) noexcept {
    return kBackendSelectable[static_cast<std::size_t>(id)];
}

/// Разбор строкового значения опции `--backend` (кодек, [fact.canonicalizer]). Неизвестное — nullopt (без тихого fallback).
[[nodiscard]] inline std::optional<BackendId> parseBackendId(std::string_view v) noexcept {
    for (std::size_t i = 0; i < kBackendCount; ++i) {
        if (kBackendLabels[i] == v) {
            return static_cast<BackendId>(i);
        }
    }
    return std::nullopt;
}

/// Capability бэкенда — контракт, который запрашивает стадия/слой; поставщик разрешается реестром
/// ([backend.boundary-by-tool]/[target.facts-owner]: конкретный плагин в строке стадии не зашивается).
#define BACKEND_CAPABILITY_LIST(M) M(SmtSolver, BackendId::Smt)
enum class BackendCapability {
    None,
#define BACKEND_CAPABILITY_ENUM(name, provider) name,
    BACKEND_CAPABILITY_LIST(BACKEND_CAPABILITY_ENUM)
#undef BACKEND_CAPABILITY_ENUM
};
[[nodiscard]] constexpr std::optional<BackendId> backendCapabilityProvider(BackendCapability capability) noexcept {
    switch (capability) {
#define BACKEND_CAPABILITY_PROVIDER(name, provider) \
    case BackendCapability::name:                   \
        return provider;
        BACKEND_CAPABILITY_LIST(BACKEND_CAPABILITY_PROVIDER)
#undef BACKEND_CAPABILITY_PROVIDER
    case BackendCapability::None:
        break;
    }
    return std::nullopt;
}

/// Единый владелец имени файла плагина ([fact.owner]/[fact.canonicalizer]): загрузчик и текст отказа используют одну формулу.
inline constexpr std::string_view kBackendPluginFilePrefix = "libtrust-";
inline constexpr std::string_view kBackendPluginFileSuffix = ".so";
inline constexpr std::string_view kBackendPluginDirName = "backends";
[[nodiscard]] inline std::string backendPluginFileName(BackendId id) {
    return std::string(kBackendPluginFilePrefix) + std::string(backendLabel(id)) + std::string(kBackendPluginFileSuffix);
}

/// Единый символ входа любого плагина (дескриптор различается полем `id`; [backend.boundary-by-tool]).
#define TRUST_BACKEND_PLUGIN_ENTRY_SYMBOL trust_backend_plugin_info
inline constexpr std::string_view kBackendPluginEntrySymbol = "trust_backend_plugin_info";

[[nodiscard]] inline std::string selectableBackendLabels() {
    std::string out;
    for (std::size_t i = 0; i < kBackendCount; ++i) {
        if (!isSelectableBackend(static_cast<BackendId>(i))) {
            continue;
        }
        if (!out.empty()) {
            out += '|';
        }
        out += std::string(kBackendLabels[i]);
    }
    return out;
}

/// ЕДИНЫЙ текст fail-closed «бэкенд недоступен» ([diag.fail-closed]).
[[nodiscard]] inline std::string backendUnavailableMessage(BackendId id) {
    return std::string("the ") + std::string(backendDisplayName(id)) + " backend is not available (" + backendPluginFileName(id) + " was not loaded)";
}

/// Окружение стадии (невладеющие ссылки на владельцев прогона). `mutableTargetFacts` — write-сервис
/// владельца `TargetContract` (единственная запись целевых C++-фактов из плагина; [fact.owner]/[artifacts.source-map]).
struct BackendServices {
    RunServices services;
    const PipelineOpts& opts;
    DeclCppFacts& mutableTargetFacts;
};

/// Backend-нейтральный контекст стадии: HIR/MIR, режимы; целевой контракт — через `RunServices::target()`.
struct StageContext {
    const HirModule* hir = nullptr;
    const flow::MirModule* mir = nullptr;
    const analysis::BehavioralModes& modes;
    ModuleIndex mainModuleIndex{};

    [[nodiscard]] const HirModule& requireHir() const {
        EXPECT(hir != nullptr && "backend stage requires HIR");
        return *hir;
    }
    [[nodiscard]] const flow::MirModule& requireMir() const {
        EXPECT(mir != nullptr && "backend stage requires MIR");
        return *mir;
    }
};

struct BackendRequest {
    StageContext ctx;
    std::optional<CppTarget> cpp;
    std::optional<LlvmTarget> llvm;
    std::optional<SmtTarget> smt;
    std::optional<VerifyTarget> verify;
    std::optional<NoopTarget> noop;

    /// Единый типизированный доступ к слоту запроса: отсутствие слота — нарушение контракта (FAULT).
    template <auto Slot>
    [[nodiscard]] const auto& requireSlot(const char* diagnostic) const {
        const auto& slot = this->*Slot;
        if (!slot.has_value()) {
            FAULT("backend request slot is missing: {}", diagnostic);
        }
        return *slot;
    }
    template <auto Slot>
    [[nodiscard]] auto& requireSlot(const char* diagnostic) {
        auto& slot = this->*Slot;
        if (!slot.has_value()) {
            FAULT("backend request slot is missing: {}", diagnostic);
        }
        return *slot;
    }
    /// Слот-опциональный доступ (nullptr — слот не запрошен).
    template <auto Slot>
    [[nodiscard]] const auto* slotOrNull() const noexcept {
        const auto& slot = this->*Slot;
        return slot ? &*slot : nullptr;
    }
};

struct StageOutputs {
    std::optional<CppArtifact> cpp;
    std::optional<LlvmArtifact> llvm;
    std::optional<SmtArtifact> smt;
};

} // namespace backend
} // namespace trust
