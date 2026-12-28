#include "diag/diag.hpp"

#include "utils/error.hpp" // EXPECT — инвариант стека контекста (диагностика обязана дать диагностику)

// Текст исходной строки приходит через SourceTextProvider (внедряет `session`): зависимости
// diag->session нет (граница слоёв; см. cmake/header_view.cmake). Рендеринг вынесен в сменный форматтер
// (diag/serialize): движок фильтрует/считает/накапливает, печатает форматтер.

#include <format>

namespace trust {

// Единственный владелец форматтера: по умолчанию — text (проекция той же DiagnosticEntry).
DiagnosticEngine::DiagnosticEngine()
: m_formatter(makeDiagnosticFormatter(DiagnosticsFormat::Text)) {
}

// emitUser/emitExplicit/emitInternal — именованные входы накопления диагностики: фильтрация
// (ignore/лимит/minSeverity) здесь ДО счётчиков; рендеринг — за форматтером (второй модели нет).

void DiagnosticEngine::setMinSeverity(Severity sev) {
    m_minSeverity = sev;
}

Severity DiagnosticEngine::minSeverity() const {
    return m_minSeverity;
}

void DiagnosticEngine::setErrorLimit(std::size_t limit) {
    m_errorLimit = limit;
    // Смена политики: итоговое сообщение для нового лимита выдаётся заново.
    m_errorLimitReported = false;
}

std::size_t DiagnosticEngine::errorLimit() const {
    return m_errorLimit;
}

bool DiagnosticEngine::errorLimitReached() const {
    return m_errorLimit != 0 && static_cast<std::size_t>(m_errorCount) >= m_errorLimit;
}

int DiagnosticEngine::errorCount() const {
    return m_errorCount;
}

int DiagnosticEngine::warningCount() const {
    return m_warningCount;
}

void DiagnosticEngine::clear() {
    m_errorCount = 0;
    m_warningCount = 0;
    m_errorLimitReported = false;
    m_diagnostics.clear();
    m_contextStack.clear();
}

// Единственная точка итогового Note о лимите ошибок: одна формулировка, один флаг.
void DiagnosticEngine::emitErrorLimitNote(MapperRange range) {
    m_errorLimitReported = true;
    emitInternal(Severity::Note, range, std::format("too many errors emitted ({}); stopping now", m_errorLimit));
}

void DiagnosticEngine::pushContext(MapperRange range, std::string label) {
    m_contextStack.push_back(ContextFrame{range, std::move(label)});
}

void DiagnosticEngine::popContext() {
    // Стек снимается только парным ContextScope; пустой стек — нарушение инварианта владельца ([diag.context-stack-owner]).
    EXPECT(!m_contextStack.empty() && "DiagnosticEngine::popContext: no matching ContextScope");
    m_contextStack.pop_back();
}

// Маппинг severity → строка — единый источник severityName (диагностики/severity.hpp); используется
// форматтерами напрямую (в т.ч. TextFormatter), отдельного switch нет.

DiagnosticEntry* DiagnosticEngine::emitExplicit(Severity sev, MapperRange range, std::string_view optName, std::string_view msg) {
    // Явная severity сайта может ЭСКАЛИРОВАТЬ диагностику (напр. проверка области с
    // `behavior=Error`): побеждает более высокая; `-W<name>=...`/`-Wno-<name>` — только
    // подавление/повышение, НЕ понижение явной severity. Fatal не фильтруется.
    if (sev != Severity::Fatal && m_opts != nullptr && !optName.empty()) {
        const Severity opt_sev = m_opts->getByNameAt(optName, range);
        if (opt_sev == Severity::Ignore) {
            return nullptr;
        }
        if (opt_sev > sev) {
            sev = opt_sev;
        }
    }
    return emitUser(sev, range, std::nullopt, optName, msg);
}

DiagnosticEntry* DiagnosticEngine::emitUser(Severity sev, MapperRange range, std::optional<std::uint32_t> code, std::string_view optName,
                                            std::string_view msg) {
    // Ignore - не диагностика: не выводится и не сохраняется (единая точка подавления).
    if (sev == Severity::Ignore) {
        return nullptr;
    }
    // После достижения лимита ошибок дальнейшие не-Fatal диагностики подавляются.
    if (sev != Severity::Fatal && errorLimitReached()) {
        if (!m_errorLimitReported) {
            emitErrorLimitNote(range);
        }
        return nullptr;
    }
    if (sev != Severity::Fatal && sev < m_minSeverity) {
        return nullptr;
    }
    // Идентичность диагностики — ОДНА: либо числовой код (errors), либо cli-имя (warnings);
    // note/fatal не имеют ни того, ни другого ([fact.owner]).
    EXPECT(!(code.has_value() && !optName.empty()) && "diagnostic carries both numeric and cli identity");

    // Счётчики отражают ВЫВЕДЕННЫЕ диагностики: фильтрация выше.
    if (sev == Severity::Error) {
        m_errorCount++;
    }
    if (sev == Severity::Warning) {
        m_warningCount++;
    }

    // `deque` — стабильные адреса: цепочка Note-кадров ниже не инвалидирует `entry`.
    m_diagnostics.push_back({range, sev, code, optName, std::string(msg), {}});
    DiagnosticEntry* entry = &m_diagnostics.back();

    // Рендеринг — проекция той же записи `DiagnosticEntry` (второй модели данных нет).
    m_formatter->write(*entry, m_source);

    // Цепочка контекста ([diag.context-stack-owner]/[diag.expansion-provenance]): динамические кадры (inner→outer), затем макро-кадры
    // `use → definition` владельца карты; `m_emittingChain` — защита от рекурсии.
    if (!m_emittingChain && sev != Severity::Note) {
        m_emittingChain = true;
        for (auto it = m_contextStack.rbegin(); it != m_contextStack.rend(); ++it) {
            emitInternal(Severity::Note, it->range, it->label);
        }
        if (m_source != nullptr && !range.begin.isInvalid()) {
            const std::vector<ExpansionFrame> frames = m_source->expansionChain(range);
            for (const ExpansionFrame& frame : frames) {
                const std::string label = frame.name.empty() ? std::string("in expansion of macro") : std::format("in expansion of macro '{}'", frame.name);
                emitInternal(Severity::Note, frame.origin, label);
            }
        }
        m_emittingChain = false;
    }

    // Достижение лимита: ровно одно итоговое сообщение (в обход фильтров).
    if (sev == Severity::Error && m_errorLimit != 0 && static_cast<std::size_t>(m_errorCount) == m_errorLimit && !m_errorLimitReported) {
        emitErrorLimitNote(range);
    }

    if (sev == Severity::Fatal) {
        throw FatalError(std::string(msg));
    }
    return entry;
}

DiagnosticEntry* DiagnosticEngine::emitInternal(Severity sev, MapperRange range, std::string_view msg) {
    if (sev == Severity::Ignore) {
        return nullptr;
    }
    m_diagnostics.push_back({range, sev, std::nullopt, {}, std::string(msg), {}});
    DiagnosticEntry* entry = &m_diagnostics.back();
    m_formatter->write(*entry, m_source);
    if (sev == Severity::Fatal) {
        throw FatalError(std::string(msg));
    }
    return entry;
}

void DiagnosticEngine::reportFatalFixit(MapperRange range, MapperRange fixitRange, std::string_view replacement, std::string_view message) {
    m_diagnostics.push_back({range, Severity::Fatal, std::nullopt, {}, std::string(message), {}});
    DiagnosticEntry* entry = &m_diagnostics.back();
    m_formatter->write(*entry, m_source);
    fixit(entry, fixitRange, replacement);
    throw FatalError(entry->message);
}

DiagnosticEntry* DiagnosticEngine::reportErrorMessage(std::uint32_t code, MapperRange range, std::string_view fmt, std::format_args args) {
    // Владелец текста — таблица ошибок; рассинхронизация `{}`/аргументов — дефект каталога,
    // поэтому управляемый ICE (FAULT) вместо необработанного std::format_error.
    std::string msg;
    try {
        msg = std::vformat(fmt, args);
    } catch (const std::format_error& error) {
        FAULT("error {}: message/argument mismatch: {}", code, error.what());
    }
    return emitUser(Severity::Error, range, code, {}, msg);
}

void DiagnosticEngine::fixit(DiagnosticEntry* entry, MapperRange range, std::string_view replacement) {
    if (!entry) {
        return;
    }

    // Прикрепляем fixit к переданной диагностике (структурированные форматы сериализуют его).
    entry->fixits.push_back(FixitSuggestion{range, std::string(replacement)});
    // Текстовая пометка консоли — только у text-форматтера (для json/sarif — no-op).
    m_formatter->writeFixitNote(entry->fixits.back(), m_source);
}

} // namespace trust