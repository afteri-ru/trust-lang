#pragma once

// Контракт host-стадий слоя доказательств/стаба: целевой value-контракт стадий.

#include <filesystem>
#include <string>

namespace trust::backend {

struct VerifyTarget {
    std::filesystem::path certificatePath;
    std::string inputHash;
};

struct NoopTarget {};

} // namespace trust::backend