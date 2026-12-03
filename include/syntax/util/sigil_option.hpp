#pragma once

// Общая точка чтения severity опции -Wsigil (отсутствующий сигнал `@`/`$`).
// Опция объявлена в semantic-компоненте, поэтому syntax читает её ПО ИМЕНИ (без ребра
// syntax→semantic): так же, как macro.cpp проверяет вызов без '@'. Возвращает nullopt,
// если опция не зарегистрирована (урезанный контекст) или выключена (-Wsigil=ignore).

#include "diag/options.hpp"
#include "diag/severity.hpp"

#include <optional>

namespace trust {

[[nodiscard]] inline std::optional<Severity> sigilSeverity(const Options& opts) {
    if (!opts.isRegisteredByName("sigil")) {
        return std::nullopt;
    }
    const Severity kSigilSeverity = opts.getByName("sigil");
    if (kSigilSeverity == Severity::Ignore) {
        return std::nullopt;
    }
    return kSigilSeverity;
}

} // namespace trust