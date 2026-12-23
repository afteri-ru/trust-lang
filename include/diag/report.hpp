#pragma once

// ЕДИНАЯ точка отчёта диагностики, severity которой задана опцией Options ([diag.single-model]): реализация —
// `DiagnosticEngine::reportWithOptions`; здесь — ADL-free вход для компонентов без session
// (например types), чтобы не дублировать разбор severity/Ignore.

#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "location/location.hpp"

#include <format>
#include <type_traits>
#include <utility>

namespace trust::diag {

template <typename DiagT, typename... Args>
    requires std::is_enum_v<DiagT>
void reportWithOptions(DiagnosticEngine& diag, const Options& opts, DiagT kind, MapperRange range, std::format_string<Args...> fmt, Args&&... args) {
    diag.reportWithOptions(opts, kind, range, std::move(fmt), std::forward<Args>(args)...);
}

} // namespace trust::diag
