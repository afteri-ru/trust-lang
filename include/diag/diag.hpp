#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <format>
#include <initializer_list>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "location/location.hpp"
#include "diag/diag_formatter.hpp"
#include "diag/severity.hpp"
#include "diag/options.hpp"
#include "diag/source_text_provider.hpp"

namespace trust {

class FatalError : public std::runtime_error {
  public:
    explicit FatalError(const std::string& msg)
    : std::runtime_error(msg) {}
};

struct FixitSuggestion {
    MapperRange range;       // что заменяем
    std::string replacement; // на что заменяем
};

struct DiagnosticEntry {
    MapperRange range;
    Severity severity;
    /// Числовой код error-диагностики (json `code`/sarif `ruleId`); `nullopt` — кода нет.
    std::optional<std::uint32_t> code;
    std::string_view optName; ///< cli-имя warning-диагностики; пустое = без привязки к опции
    std::string message;
    std::vector<FixitSuggestion> fixits; // привязанные fixit-подсказки
};

class Options;

/// Лимит ошибок по умолчанию (как в clang: -ferror-limit=20). 0 = без лимита.
inline constexpr std::size_t kDefaultErrorLimit = 20;

class DiagnosticEngine {
  public:
    DiagnosticEngine();
    virtual ~DiagnosticEngine() = default;
    DiagnosticEngine(const DiagnosticEngine&) = delete;
    DiagnosticEngine& operator=(const DiagnosticEngine&) = delete;

    void setSourceTextProvider(const SourceTextProvider* provider) { m_source = provider; }

    /// Формат вывода диагностик (по умолчанию — text). Владение форматтером — у движка:
    /// переживает прогон и не зависит от времени жизни форматтера у вызывающего.
    void setFormatter(std::unique_ptr<DiagnosticFormatter> formatter) { m_formatter = std::move(formatter); }

    void setMinSeverity(Severity sev);
    Severity minSeverity() const;

    /// Лимит ошибок (0 = без лимита). После достижения выводится ОДНО итоговое
    /// Note-сообщение, дальнейшие не-Fatal диагностики подавляются.
    void setErrorLimit(std::size_t limit);
    std::size_t errorLimit() const;
    /// true, если лимит задан (ненулевой) и число ошибок достигло его.
    bool errorLimitReached() const;

    void setOptions(Options* opts) { m_opts = opts; }

    /// С пер-компонентным id диагностики. Метаданные берутся через ADL: diagName(id) из
    /// namespace компоненты (id - пер-компонентный enum, см. TRUST_DIAG_SET).
    /// Возвращает nullptr, если диагностика подавлена (severity = ignore).
    template <typename T, typename... Args>
        requires std::is_enum_v<T>
    DiagnosticEntry* report(Severity sev, MapperRange range, T opt, std::format_string<Args...> fmt, Args&&... args) {
        return emitExplicit(sev, range, diagName(opt), std::format(fmt, std::forward<Args>(args)...));
    }

    /// БЕЗ id - вариант УБРАН: каждая пользовательская диагностика обязана нести пер-компонентный
    /// id (единый формат, модель Clang/Rust). Внутренние note/fatal — reportNote/reportFatal.
    template <typename... Args>
    DiagnosticEntry* report(Severity sev, MapperRange /*range*/, std::format_string<Args...> /*fmt*/, Args&&... /*args*/) = delete;

    /// ЕДИНАЯ точка отчёта по пер-компонентному id ([diag.single-model]): severity разрешается здесь ровно один раз,
    /// запись сохраняет cli-имя (optName) — источник `code`/`ruleId` для json/sarif. Прямые вызовы
    /// `report(sev, id, …)` с явной severity сохраняют применение `-W` в emitExplicit.
    template <typename T, typename... Args>
        requires std::is_enum_v<T>
    DiagnosticEntry* reportWithOptions(const Options& opts, T kind, MapperRange range, std::format_string<Args...> fmt, Args&&... args) {
        return emitUser(opts.getAt(kind, range), range, std::nullopt, diagName(kind), std::format(fmt, std::forward<Args>(args)...));
    }

    /// Эмиссия диагностики-ОШИБКИ по error-коду (TRUST_ERROR_SET). Severity фиксирована `Error`;
    /// опции `-W` НЕ применяются (errors не подавляемы — модель Clang/Rust). Числовой код —
    /// `errorCode` (json `code`/sarif `ruleId`); текст — `errorMessage` (владелец — таблица),
    /// форматируется аргументами в `reportErrorMessage` (format mismatch — ICE, не падение).
    template <typename T, typename... Args>
        requires std::is_enum_v<T>
    DiagnosticEntry* reportError(T code, MapperRange range, Args&&... args) {
        return reportErrorMessage(errorCode(code), range, errorMessage(code), std::make_format_args(args...));
    }

    /// То же по точечной локации (диагностики без диапазона — напр. ошибки разбора CLI).
    template <typename T, typename... Args>
        requires std::is_enum_v<T>
    DiagnosticEntry* reportError(T code, MapperLocation loc, Args&&... args) {
        return reportError(code, MapperRange{loc, loc}, std::forward<Args>(args)...);
    }

    /// Внутренняя note-запись БЕЗ кода (примечание, привязанное к родительской диагностике
    /// или к стеку контекста). Кода нет намеренно: note не является самостоятельной диагностикой.
    template <typename... Args>
    DiagnosticEntry* reportNote(MapperRange range, std::format_string<Args...> fmt, Args&&... args) {
        return emitInternal(Severity::Note, range, std::format(fmt, std::forward<Args>(args)...));
    }

    /// Внутренняя fatal-запись БЕЗ кода (неподавляемый ICE-канал).
    template <typename... Args>
    DiagnosticEntry* reportFatal(MapperRange range, std::format_string<Args...> fmt, Args&&... args) {
        return emitInternal(Severity::Fatal, range, std::format(fmt, std::forward<Args>(args)...));
    }

    /// Внутренняя fatal-запись с fix-it: рендерит диагностику и подсказку замены, затем бросает FatalError.
    void reportFatalFixit(MapperRange range, MapperRange fixitRange, std::string_view replacement, std::string_view message);

    /// Id + явная severity по точечной локации (пер-компонентный id обязателен).
    template <typename T, typename... Args>
        requires std::is_enum_v<T>
    DiagnosticEntry* report(Severity sev, MapperLocation loc, T opt, std::format_string<Args...> fmt, Args&&... args) {
        return report(sev, MapperRange{loc, loc}, opt, std::move(fmt), std::forward<Args>(args)...);
    }

    /// Зафиксировать fixit для указанной диагностики. entry может быть nullptr (тогда ничего не делается).
    void fixit(DiagnosticEntry* entry, MapperRange range, std::string_view replacement);

    /// Кадр стека контекста диагностики ([diag.context-stack-owner]): диапазон точки контекста (инстанциация, раскрытие
    /// макроса) и её текст. Стек — состояние ВЛАДЕЛЬЦА диагностики (`diag`), не AST/узла: иначе
    /// диагностическое состояние осело бы в синтаксисе ([diag.context-stack-owner]).
    struct ContextFrame {
        MapperRange range;
        std::string label;
    };

    /// RAII-кадр стека контекста: добавлен на входе в контекст, снят при любом выходе (включая
    /// исключение EXPECT), чтобы состояние не «протекало» между вызовами (LSP-режим).
    class ContextScope {
      public:
        ContextScope(DiagnosticEngine& engine, MapperRange range, std::string label)
        : m_engine(&engine) {
            m_engine->pushContext(range, std::move(label));
        }
        ~ContextScope() {
            if (m_engine != nullptr) {
                m_engine->popContext();
            }
        }
        ContextScope(const ContextScope&) = delete;
        ContextScope& operator=(const ContextScope&) = delete;
        ContextScope(ContextScope&&) = delete;
        ContextScope& operator=(ContextScope&&) = delete;

      private:
        DiagnosticEngine* m_engine;
    };

    void pushContext(MapperRange range, std::string label);
    void popContext();
    [[nodiscard]] bool contextEmpty() const noexcept { return m_contextStack.empty(); }

    int errorCount() const;
    int warningCount() const;

    // Доступ к накопленным диагностикам. `deque` даёт стабильные адреса записей: `report()`
    // возвращает указатель, который переживает добавление Note-кадров контекста.
    const std::deque<DiagnosticEntry>& diagnostics() const { return m_diagnostics; }

    void clear();

  private:
    /// Пользовательская диагностика с УЖЕ разрешённой severity (reportWithOptions/reportError):
    /// применяются только фильтры ignore/лимита/minSeverity.
    DiagnosticEntry* emitUser(Severity sev, MapperRange range, std::optional<std::uint32_t> code, std::string_view optName, std::string_view msg);

    /// Пользовательская диагностика с ЯВНОЙ severity сайта: сначала применяется политика `-W`
    /// (подавление/повышение, без понижения явной severity), затем emitUser.
    DiagnosticEntry* emitExplicit(Severity sev, MapperRange range, std::string_view optName, std::string_view msg);

    /// Внутренняя запись (note/fatal): в обход опций/лимита/minSeverity.
    DiagnosticEntry* emitInternal(Severity sev, MapperRange range, std::string_view msg);

    /// Форматирование табличного текста ошибки; рассинхронизация `{}`/аргументов — FAULT (ICE),
    /// а не необработанный `std::format_error`.
    DiagnosticEntry* reportErrorMessage(std::uint32_t code, MapperRange range, std::string_view fmt, std::format_args args);

    /// Единственная эмиссия итогового Note о лимите ошибок (в обход severity/minSeverity).
    void emitErrorLimitNote(MapperRange range);

    Severity m_minSeverity = Severity::Remark;
    Options* m_opts = nullptr;
    int m_errorCount = 0;
    int m_warningCount = 0;
    std::size_t m_errorLimit = kDefaultErrorLimit;
    bool m_errorLimitReported = false;
    const SourceTextProvider* m_source = nullptr;     ///< источник текста для печати (внедряет session)
    std::unique_ptr<DiagnosticFormatter> m_formatter; ///< рендеринг диагностик (default: text)
    std::deque<DiagnosticEntry> m_diagnostics;        // стабильные адреса: report() отдаёт указатель наружу
    std::vector<ContextFrame> m_contextStack;         ///< стек контекста диагностики ([diag.context-stack-owner]: инстанциация/раскрытие)
    bool m_emittingChain = false;                     ///< защита от рекурсии при выводе цепочки Notes контекста
};

} // namespace trust