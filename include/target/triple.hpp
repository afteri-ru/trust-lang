#pragma once

// Целевая платформа как ЕДИНЫЙ факт ([fact.owner]/[target.facts-owner]/[toolchain.outside-pipeline]): таксономия OS/arch и разбор triple живут
// в компоненте `target` (владелец целевых фактов), а не в `utils`/потребителях. Публичный
// контракт не содержит LLVM-типов; разбор triple — `src/target/triple.cpp` (авторитет — llvm::Triple).

#include <cstdint>
#include <string>
#include <string_view>

namespace trust {

// ЕДИНЫЙ источник таксономии целевых OS: каноническое имя + ширина `wchar_t`
// (Windows ABI — 16/UTF-16, прочие — 32/UTF-32). Из таблицы генерируются enum, имя и ширина.
// Классификация triple (llvm::Triple::OSType → TargetOs) — в `triple.cpp`.
#define TRUST_TARGET_OS_TABLE(X) \
    X(Windows, "windows", 16u)   \
    X(Linux, "linux", 32u)       \
    X(Darwin, "darwin", 32u)     \
    X(FreeBsd, "freebsd", 32u)   \
    X(Android, "android", 32u)   \
    X(Wasi, "wasi", 32u)         \
    X(Unknown, "unknown", 32u)

enum class TargetOs : std::uint8_t {
#define TRUST_TARGET_OS_ENUM(Name, str, w) Name,
    TRUST_TARGET_OS_TABLE(TRUST_TARGET_OS_ENUM)
#undef TRUST_TARGET_OS_ENUM
};

/// Каноническое имя OS (`windows`, `linux`, `darwin`, ...) — из единой таблицы.
inline constexpr std::string_view targetOsName(TargetOs os) noexcept {
    switch (os) {
#define TRUST_TARGET_OS_NAME(Name, str, w) \
    case TargetOs::Name:                   \
        return str;
        TRUST_TARGET_OS_TABLE(TRUST_TARGET_OS_NAME)
#undef TRUST_TARGET_OS_NAME
    }
    return "unknown";
}

/// Ширина `wchar_t` целевой OS (16 для Windows, 32 прочие) — из единой таблицы.
inline constexpr std::uint32_t targetOsWcharWidth(TargetOs os) noexcept {
    switch (os) {
#define TRUST_TARGET_OS_WCHAR(Name, str, w) \
    case TargetOs::Name:                    \
        return w;
        TRUST_TARGET_OS_TABLE(TRUST_TARGET_OS_WCHAR)
#undef TRUST_TARGET_OS_WCHAR
    }
    return 32u;
}

/// LLVM-совместимый разобранный triple (arch-vendor-os-env). `raw` — нормализованная форма.
struct ParsedTriple {
    std::string raw;                     ///< нормализованный triple (llvm::Triple::normalize)
    std::string arch;                    ///< каноническое имя архитектуры (llvm::Triple::getArchName)
    std::string os;                      ///< каноническое имя OS (см. TRUST_TARGET_OS_TABLE)
    TargetOs osKind = TargetOs::Unknown; ///< OS как типизированный факт
    std::uint32_t wcharWidth = 32u;      ///< ширина wchar_t целевой OS
};

/// Разбор triple через `llvm::Triple`; неподдерживаемая OS → `TargetOs::Unknown`
/// (валидатор `--target` такую цель отклоняет — без тихого fallback).
[[nodiscard]] ParsedTriple parseTriple(std::string_view triple);

/// Host triple компилятора (`llvm::sys::getDefaultTargetTriple`) — единственный источник
/// хостовой платформы (без `#if defined(_WIN32)` и т.п.).
[[nodiscard]] std::string hostTriple();

} // namespace trust