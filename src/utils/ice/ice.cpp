// Реализация единого ICE-канала (см. include/utils/ice.hpp): идентификация + печать до завершения.
#include "utils/ice.hpp"

#include "utils/io/io.hpp"
#include "utils/proc/backtrace.hpp"

#include <cstddef>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>

namespace trust::ice {

namespace {

/// Контекст прогона — thread-local: ICE в рабочем потоке видит свой прогон, а не чужой.
thread_local const ContextProvider* g_provider = nullptr;
/// Защита от рекурсии: описание контекста само может нарушить контракт и вызвать ICE; тогда
/// второй проход описания запрещён (иначе provider → EXPECT → provider → … → stack overflow).
thread_local bool g_context_building = false;

[[nodiscard]] std::string_view baseName(std::string_view path) noexcept {
    std::size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

/// Контекст провайдера: описание читается лениво и не может сорвать сам ICE.
[[nodiscard]] std::string providerContext() {
    if (g_provider == nullptr) {
        return {};
    }
    if (g_context_building) {
        return "<compilation context unavailable: recursive ICE>";
    }
    struct BuildingGuard {
        BuildingGuard() { g_context_building = true; }
        ~BuildingGuard() { g_context_building = false; }
    } guard;
    try {
        return g_provider->describe();
    } catch (...) {
        return "<compilation context unavailable: provider threw>";
    }
}

[[nodiscard]] std::string_view kindLabel(Kind kind) noexcept {
    constexpr std::string_view kKindLabels[] = {
#define TRUST_ICE_KIND_LABEL(name, label) label,
        TRUST_ICE_KIND_LIST(TRUST_ICE_KIND_LABEL)
#undef TRUST_ICE_KIND_LABEL
    };
    return kKindLabels[static_cast<std::size_t>(kind)];
}

[[nodiscard]] std::string formatIceText(Kind kind, std::string_view id, std::string_view condition, std::string_view message, std::source_location where,
                                        std::string_view context) {
    std::string header = std::format("trust: internal compiler error [{}", kindLabel(kind));
    if (!id.empty()) {
        header += std::format(": {}", id);
    }
    header += "]\n";
    std::string out = std::move(header);
    out += std::format("  at {}:{} in {}\n", baseName(where.file_name()), where.line(), where.function_name());
    if (!condition.empty()) {
        out += std::format("  check: {}\n", condition);
    }
    if (!message.empty()) {
        out += std::format("  message: {}\n", message);
    }
    if (!context.empty()) {
        out += "  compilation context:\n";
        std::size_t start = 0;
        while (start <= context.size()) {
            std::size_t end = context.find('\n', start);
            std::string_view line = std::string_view(context).substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!line.empty()) {
                out += std::format("    {}\n", line);
            }
            if (end == std::string::npos) {
                break;
            }
            start = end + 1;
        }
    }
    out += "  backtrace:\n";
    out += utils::backtraceString(3);
    return out;
}

} // namespace

ScopedContextProvider::ScopedContextProvider(const ContextProvider* provider) noexcept
: m_previous(g_provider) {
    g_provider = provider;
}

ScopedContextProvider::~ScopedContextProvider() {
    g_provider = m_previous;
}

InternalCompilerError::InternalCompilerError(std::string message, bool published)
: std::runtime_error(std::move(message))
, m_published(published) {
}

void fail(Kind kind, std::string_view id, std::string_view condition, std::string message, std::source_location where) {
    std::string text = formatIceText(kind, id, condition, message, where, providerContext());
    bool published = false;
    if (g_provider != nullptr && !g_context_building) {
        published = g_provider->publishIce(text); // CLI: Fatal (бросает FatalError), LSP: Error
    }
    if (!published) {
        errs() << text << std::flush; // нет владельца модели диагностики — явный fallback
    }
    throw InternalCompilerError(std::move(text), published);
}

void terminate(Kind kind, std::string_view id, std::string_view condition, std::string message, std::source_location where) {
    std::string text = formatIceText(kind, id, condition, message, where, providerContext());
    bool published = false;
    if (g_provider != nullptr && !g_context_building) {
        published = g_provider->publishIce(text);
    }
    if (!published) {
        errs() << text << std::flush;
    }
    std::_Exit(EXIT_FAILURE);
}

} // namespace trust::ice