#pragma once

// Контракт нативного LLVM-бэкенда (домен llvmgen): целевой/артефактный value-контракт.

#include <filesystem>
#include <string>

namespace trust::backend {

struct LlvmTarget {
    std::filesystem::path objectPath;
};

struct LlvmArtifact {
    std::string ir;
    std::filesystem::path objectPath;
};

} // namespace trust::backend