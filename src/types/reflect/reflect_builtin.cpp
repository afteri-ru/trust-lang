#include "types/reflect/reflect_builtin.hpp"
#include "utils/strings/strings_text.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace trust::reflect {

namespace {} // namespace

std::vector<std::string> reflectBuiltinNames() {
    std::vector<std::string> out;
    out.reserve(kReflectBuiltinCount);
    for (const ReflectEntry& entry : kReflectBuiltins) {
        out.emplace_back(entry.name);
    }
    return out;
}

std::string_view closestReflectName(std::string_view name) noexcept {
    constexpr std::size_t kMaxDistance = 2;
    const std::string_view surface = reflectSurfaceName(name);
    std::string_view best;
    std::size_t bestDistance = kMaxDistance + 1;
    for (const ReflectEntry& entry : kReflectBuiltins) {
        const std::string_view candidate(entry.name);
        const std::size_t distance = utils::editDistance(surface, candidate);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = candidate;
        }
    }
    return bestDistance <= kMaxDistance ? best : std::string_view{};
}

} // namespace trust::reflect