// Целевой контракт из нейтральной модели опций драйвера — ЕДИНСТВЕННАЯ точка вычисления
// ([target.facts-owner]/[toolchain.outside-pipeline]). Результат хранит владелец контракта (`TargetContract`); стадии бэкенда читают
// контракт, а не `PipelineOpts`, и повторно его не вычисляют (`recompute-instead-of-query`).
#pragma once

#include "driver/options.hpp"
#include "target/cpp_standard.hpp"
#include "target/target_info.hpp"
#include "utils/error.hpp"

#include <optional>
#include <string>

namespace trust {

[[nodiscard]] inline TargetInfo targetInfoFromOptions(const PipelineOpts& opts) {
    TargetInfo info;
    info.provider = opts.compiler;
    info.device = opts.target_device.empty() ? std::string("cpu") : opts.target_device;
    info.triple = opts.target_triple;
    // Целевой стандарт C++ из нейтральной опции драйвера. Написание нормализуется к таблице уровней
    // (`target/cpp_standard.hpp`); невалидное значение здесь — ICE (валидатор CLI его не пропускает).
    if (!opts.cpp_standard.empty()) {
        const std::optional<CppStandard> level = parseCppStandard(opts.cpp_standard);
        if (!level.has_value()) {
            FAULT_ID("pipeline.cpp_standard.unknown", "unknown --cpp-standard value '{}' (expected a level from target/cpp_standard.hpp)", opts.cpp_standard);
        }
        info.cpp_standard = std::string(cppStandardSpelling(*level));
    }
    return info;
}

} // namespace trust