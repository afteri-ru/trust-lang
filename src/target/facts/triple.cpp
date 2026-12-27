// Разбор целевого triple — ЕДИНСТВЕННОЕ вычисление (авторитет llvm::Triple, [target.facts-owner]/[toolchain.outside-pipeline]).
// Классификация OS/arch и host-трипл — здесь; потребители читают результат через `TargetContract`.
#include "target/triple.hpp"

#include "llvm/ADT/StringRef.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <string>

namespace trust {

namespace {

/// Сопоставление LLVM OSType → таксономия TrustLang (границы: разные модели OS).
TargetOs osKindOf(const llvm::Triple& t) noexcept {
    using T = llvm::Triple;
    if (t.isAndroid()) {
        return TargetOs::Android;
    }
    if (t.isOSWASI()) {
        return TargetOs::Wasi;
    }
    switch (t.getOS()) {
    case T::Win32:
        return TargetOs::Windows;
    case T::Linux:
        return TargetOs::Linux;
    case T::Darwin:
    case T::MacOSX:
        return TargetOs::Darwin;
    case T::FreeBSD:
        return TargetOs::FreeBsd;
    default:
        return TargetOs::Unknown;
    }
}

} // namespace

ParsedTriple parseTriple(std::string_view triple) {
    const llvm::StringRef ref(triple.data(), triple.size());
    const std::string normalized = llvm::Triple::normalize(ref);
    const llvm::Triple t(normalized);

    ParsedTriple parsed;
    parsed.raw = normalized;
    parsed.arch = t.getArchName().str();
    parsed.osKind = osKindOf(t);
    parsed.os = std::string(targetOsName(parsed.osKind));
    parsed.wcharWidth = targetOsWcharWidth(parsed.osKind);
    return parsed;
}

std::string hostTriple() {
    return llvm::sys::getDefaultTargetTriple();
}

} // namespace trust