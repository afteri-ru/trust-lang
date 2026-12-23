// Целевой контракт прогона: форма значений целевой платформы ([target.facts-owner]/[toolchain.outside-pipeline]).
// Владелец сохранённого значения — `TargetContract` (компонент `target`); стадии бэкенда читают
// контракт, а не `PipelineOpts`. Layout/ABI/mangling здесь НЕ моделируются ([fact.delegated]): они принадлежат
// инструментарию целевого бэкенда.
#pragma once

#include "target/cpp_standard.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Стандарт целевого C++ по умолчанию — единственный источник значения в компиляторе: оно входит в
/// контракт и попадает в `build.conf` через `toolchain::BuildRequest`. Написание берётся из единой
/// таблицы уровней (`target/cpp_standard.hpp`), а не дублируется строкой.
inline constexpr CppStandard kDefaultCppStandardLevel = CppStandard::Cpp23;
inline constexpr std::string_view kDefaultCppStandard = cppStandardSpelling(kDefaultCppStandardLevel);

/// Целевая платформа и её контракт для бэкендов. Значение считается один раз при создании контракта.
struct TargetInfo {
    std::string triple;                                          ///< целевая платформа; пусто — хост
    std::string cpp_standard = std::string(kDefaultCppStandard); ///< стандарт целевого C++
    std::vector<std::string> features;                           ///< включённые целевые возможности
    std::string provider;                                        ///< идентичность провайдера сборки (компилятор)
    std::string device = "cpu";                                  ///< целевое устройство исполнения (cpu|gpu, [target.facts-owner])
};

} // namespace trust