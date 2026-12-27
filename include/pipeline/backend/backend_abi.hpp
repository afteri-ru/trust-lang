#pragma once

// Backend plugin ABI: контракт host ↔ runtime-плагин (`dlopen`). Плагин экспортирует ОДИН
// символ `trust_backend_plugin_info()` (C linkage), возвращающий статический `BackendAbi`.
// Проектные символы резолвятся из host (-rdynamic); границы — data-level (плагин владеет выводом).
// Идентичность плагина проверяется полем `id`; раскладка — `abiMajor`/`structSize`/`abiRevision`/
// `abiFingerprint`.

#include "pipeline/backend/backend.hpp"
#include "pipeline/backend/backend_stage_id.hpp"
#include "trust/version.h"

#include <cstdint>

namespace trust::backend {

/// Plugin version = релизная серия компилятора (единая нумерация); раскладка ABI проверяется
/// `structSize` + `abiRevision` + `abiFingerprint`.
inline constexpr std::uint32_t kBackendAbiMajor = TRUST_VERSION_MAJOR;

/// Ревизия раскладки payload-типов ABI: поднимается при любом изменении состава/семантики
/// пересекающих ABI структур (в т.ч. в пределах одной релизной серии/версии компилятора).
inline constexpr std::uint32_t kBackendAbiRevision = 2;

struct BackendAbi;

/// Ролевые таблицы операций плагина (конкретная выбирается `backendOpsKind`).
#define BACKEND_OPS_FIELD(kind, Type, field, complete) const Type* field = nullptr;
struct BackendRoleOps {
    BACKEND_OPS_KIND_LIST(BACKEND_OPS_FIELD)
};
#undef BACKEND_OPS_FIELD

/// Типизированный доступ к таблице операций плагина по виду (без `void*`-каста).
template <typename Ops>
[[nodiscard]] const Ops* backendOps(const BackendAbi* abi) noexcept;

/// Полный список payload-типов, пересекающих ABI: единственный источник для fingerprint.
#define BACKEND_ABI_PAYLOAD_TYPES(M) \
    M(CppPackageUnit)                \
    M(CppPackageRequest)             \
    M(CppPackageResult)              \
    M(CppCodegenOps)                 \
    M(SmtOps)                        \
    M(BackendRoleOps)                \
    M(PackageDeps)                   \
    M(CppHeaderExport)               \
    M(CppForwardName)                \
    M(CppHeaderInput)                \
    M(CppTarget)                     \
    M(LlvmTarget)                    \
    M(SmtTarget)                     \
    M(VerifyTarget)                  \
    M(NoopTarget)                    \
    M(CppArtifact)                   \
    M(LlvmArtifact)                  \
    M(SmtArtifact)                   \
    M(BackendServices)               \
    M(StageContext)                  \
    M(BackendRequest)                \
    M(StageOutputs)                  \
    M(PackageHeaderResolver)

namespace detail {

constexpr std::uint64_t mixAbiFingerprint(std::uint64_t h, std::uint64_t v) noexcept {
    return h ^ (v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2));
}

template <typename T>
constexpr std::uint64_t mixAbiType(std::uint64_t h) noexcept {
    h = mixAbiFingerprint(h, sizeof(T));
    return mixAbiFingerprint(h, alignof(T));
}

constexpr std::uint64_t computeBackendAbiFingerprint() noexcept {
    std::uint64_t h = 1469598103934665603ULL;
    h = mixAbiFingerprint(h, static_cast<std::uint64_t>(TRUST_VERSION_MAJOR));
    h = mixAbiFingerprint(h, static_cast<std::uint64_t>(kBackendAbiRevision));
    h = mixAbiFingerprint(h, static_cast<std::uint64_t>(BackendId::kCount));
    h = mixAbiFingerprint(h, static_cast<std::uint64_t>(StageId::kCount));
#define BACKEND_ABI_MIX_TYPE(Type) h = mixAbiType<Type>(h);
    BACKEND_ABI_PAYLOAD_TYPES(BACKEND_ABI_MIX_TYPE)
#undef BACKEND_ABI_MIX_TYPE
    return h;
}

} // namespace detail

/// Fingerprint раскладки payload-структур ABI (host и плагин вычисляют из одного заголовка).
inline constexpr std::uint64_t kBackendAbiFingerprint = detail::computeBackendAbiFingerprint();

/// Entry descriptor of a backend plugin (выводимые из `id` поля не дублируются — источник `BACKEND_PLUGIN_LIST`).
struct BackendAbi {
    std::uint32_t abiMajor = kBackendAbiMajor;
    /// Размер структуры на момент сборки плагина: проверяется ДО чтения остальных полей.
    std::uint32_t structSize = sizeof(BackendAbi);
    /// Ревизия раскладки ABI-контракта (проверяется до чтения payload-полей).
    std::uint32_t abiRevision = kBackendAbiRevision;
    std::uint64_t abiFingerprint = kBackendAbiFingerprint;
    BackendId id = BackendId::Cpp;
    /// Единый вход тела стадии плагина ([backend.boundary-by-tool]); диспетчеризация по `StageId` — в плагине.
    /// nullptr — плагин не владеет ни одной инструментальной стадией.
    StageRunner runStage = nullptr;
    BackendRoleOps roleOps{};
};

#define BACKEND_OPS_ACCESSOR(kind, Type, field, complete)                                                        \
    template <>                                                                                                  \
    [[nodiscard]] inline const Type* backendOps<Type>(const BackendAbi* abi) noexcept {                          \
        return abi != nullptr && backendOpsKind(abi->id) == BackendOpsKind::kind ? abi->roleOps.field : nullptr; \
    }
BACKEND_OPS_KIND_LIST(BACKEND_OPS_ACCESSOR)
#undef BACKEND_OPS_ACCESSOR

using BackendAbiGetter = const BackendAbi* (*)();

/// Вход плагина: фиксированный C-символ (дескриптор различается полем `id`; [backend.boundary-by-tool]).
#define TRUST_BACKEND_PLUGIN_ENTRY(Id, fill)                                             \
    extern "C" const ::trust::backend::BackendAbi* TRUST_BACKEND_PLUGIN_ENTRY_SYMBOL() { \
        static const ::trust::backend::BackendAbi abi = [] {                             \
            ::trust::backend::BackendAbi descriptor{};                                   \
            descriptor.id = ::trust::backend::BackendId::Id;                             \
            fill(descriptor);                                                            \
            return descriptor;                                                           \
        }();                                                                             \
        return &abi;                                                                     \
    }

} // namespace trust::backend
