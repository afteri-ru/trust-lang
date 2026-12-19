#pragma once

// Подсказка о namespace-qualified кандидате имени, не найденного без квалификации:
// единый текст и точка расширения для диагностик разрешения имён и типов (R35).

#include "semantic/core/pass.hpp"

#include <string_view>

namespace trust {

inline void reportQualifiedNamespaceHint(AnalysisContext& actx, const MapperRange& range, std::string_view name) {
    const std::vector<std::string> qualified = actx.symbols().qualifiedCandidates(name);
    if (!qualified.empty()) {
        actx.ctx().diag().reportNote(range, "found namespace-qualified candidate '{}': imported namespace names require explicit qualification",
                                     qualified.front());
    }
}

} // namespace trust