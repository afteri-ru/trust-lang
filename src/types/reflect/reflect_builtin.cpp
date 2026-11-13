#include "types/reflect/reflect_builtin.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace trust::reflect {

namespace {

/// Левенштейн-расстояние; единственный потребитель — `closestReflectName` (отдельная утилита
/// не вводится: второго потребителя нет).
std::size_t editDistance(std::string_view a, std::string_view b) {
    const std::size_t n = a.size();
    const std::size_t m = b.size();
    std::vector<std::size_t> prev(m + 1);
    std::vector<std::size_t> cur(m + 1);
    for (std::size_t j = 0; j <= m; ++j) {
        prev[j] = j;
    }
    for (std::size_t i = 1; i <= n; ++i) {
        cur[0] = i;
        for (std::size_t j = 1; j <= m; ++j) {
            const std::size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost});
        }
        prev.swap(cur);
    }
    return prev[m];
}

} // namespace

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
        const std::size_t distance = editDistance(surface, candidate);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = candidate;
        }
    }
    return bestDistance <= kMaxDistance ? best : std::string_view{};
}

} // namespace trust::reflect