#include "diag/options.hpp"

#include "diag/base_diags.hpp"
#include "diag/diag.hpp"
#include "location/location.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace trust {

namespace {
// Поиск переопределения severity по cli-имени в отсортированном векторе состояния.
constexpr const Severity* findOverride(const std::vector<std::pair<std::string_view, Severity>>& values, std::string_view name) noexcept {
    auto it = std::lower_bound(values.begin(), values.end(), name, [](const auto& p, std::string_view n) { return p.first < n; });
    if (it != values.end() && it->first == name) {
        return &it->second;
    }
    return nullptr;
}
} // namespace

// Конструктор: с привязкой к DiagnosticEngine для отчётов об ошибках.
Options::Options(DiagnosticEngine& diag)
: m_diag(&diag) {
}

void Options::setErrorLimit(std::size_t limit) {
    EXPECT(m_diag && "Options::setErrorLimit: DiagnosticEngine must be bound");
    m_diag->setErrorLimit(limit);
}

// Регистрация severity-диагностики (по cli-имени). Проверяет дубликаты, сохраняет метаданные.
void Options::addImpl(std::string_view name, std::string_view help, Severity default_severity, WarnGroup warn_groups, DiagGroup category) {
    if (by_name_.count(name)) {
        auto loc = MapperLocation();
        if (m_diag) {
            m_diag->reportError(diag::ErrorId::DuplicateOption, loc, name);
        }
        throw std::invalid_argument("Duplicate option name");
    }
    by_name_[name] = OptionEntry{
        .name = name, .help = help, .default_severity = default_severity, .severity = default_severity, .warn_groups = warn_groups, .category = category};
}

// Регистрация булевого feature-флага (по cli-имени; по умолчанию выключен).
void Options::addFlagImpl(std::string_view name, std::string_view help, DiagGroup category, std::string_view default_value,
                          std::span<const std::string_view> values) {
    if (flags_.count(name)) {
        auto loc = MapperLocation();
        if (m_diag) {
            m_diag->reportError(diag::ErrorId::DuplicateFlag, loc, name);
        }
        throw std::invalid_argument("Duplicate flag name");
    }
    // Значение по умолчанию задаётся здесь, В МОМЕНТ РЕГИСТРАЦИИ (флаг только что создан и
    // гарантированно существует; невалидная регистрация уже отсечена выше - duplicate бросает).
    // Пустой default_value = флаг без значения по умолчанию (boolean/нет дефолта) - это не ошибка.
    flags_[name] = FlagEntry{.name = name,
                             .help = help,
                             .category = category,
                             .values = values,
                             .enabled = false,
                             .w_diagnostic = true,
                             .value = default_value.empty() ? std::optional<std::string>{} : std::optional<std::string>(std::string(default_value))};
}

// Регистрация feature-флага, НЕ управляемого через -W (см. addFlagNonw). Та же запись, w_diagnostic=false.
void Options::addFlagNonwImpl(std::string_view name, std::string_view help, DiagGroup category, std::string_view default_value,
                              std::span<const std::string_view> values) {
    addFlagImpl(name, help, category, default_value, values);
    auto it = flags_.find(name);
    EXPECT(it != flags_.end() && "addFlagNonwImpl: flag just registered");
    it->second.w_diagnostic = false;
}

bool Options::flagAllowsW(std::string_view name) const {
    auto it = flags_.find(name);
    return it != flags_.end() && it->second.w_diagnostic;
}

bool Options::isFlagByName(std::string_view name) const {
    return flags_.count(name) != 0;
}

bool Options::isEnabledByName(std::string_view name) const {
    auto it = flags_.find(name);
    return it != flags_.end() && it->second.enabled;
}

bool Options::setEnabledByName(std::string_view name, bool enabled) {
    auto it = flags_.find(name);
    if (it == flags_.end()) {
        return false;
    }
    it->second.enabled = enabled;
    if (!enabled) {
        it->second.value.reset();
    }
    return true;
}

std::optional<std::string_view> Options::flagValueByName(std::string_view name) const {
    auto it = flags_.find(name);
    if (it == flags_.end() || !it->second.value.has_value()) {
        return std::nullopt;
    }
    return std::string_view{*it->second.value};
}

std::span<const std::string_view> Options::flagValuesByName(std::string_view name) const noexcept {
    auto it = flags_.find(name);
    if (it == flags_.end()) {
        return {};
    }
    return it->second.values;
}

bool Options::setFlagValueByName(std::string_view name, std::string_view value) {
    auto it = flags_.find(name);
    if (it == flags_.end()) {
        return false;
    }
    // Валидатор допустимых значений (если зарегистрирован): невалидно → false (вызывающий ошибка).
    if (it->second.validator && !it->second.validator(value)) {
        return false;
    }
    it->second.enabled = true;
    it->second.value = std::string(value);
    return true;
}

bool Options::setFlagValidatorByName(std::string_view name, FlagValidator validator) {
    auto it = flags_.find(name);
    if (it == flags_.end()) {
        return false;
    }
    it->second.validator = std::move(validator);
    return true;
}

Severity Options::severityWithWerror(Severity sev) const noexcept {
    if (m_werror && sev == Severity::Warning) {
        return Severity::Error;
    }
    return sev;
}

void Options::failUnknownOption(std::string_view name) const {
    auto loc = MapperLocation();
    if (m_diag) {
        m_diag->reportError(diag::ErrorId::UnknownOption, loc, name);
    }
    throw std::invalid_argument("Unknown option name");
}

const Options::OptionEntry& Options::requireOption(std::string_view name) const {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) {
        failUnknownOption(name);
    }
    return it->second;
}

Options::OptionEntry& Options::requireOption(std::string_view name) {
    auto it = by_name_.find(name);
    if (it == by_name_.end()) {
        failUnknownOption(name);
    }
    return it->second;
}

Severity Options::resolveSeverity(std::string_view name, const SourceOverrides* overrides) const {
    const OptionEntry& entry = requireOption(name);
    Severity sev = entry.severity;
    if (overrides != nullptr) {
        if (const Severity* ov = findOverride(overrides->values, entry.name)) {
            sev = *ov;
        }
    }
    return severityWithWerror(sev);
}

Severity Options::getByName(std::string_view name) const {
    return resolveSeverity(name, &source_states_[current_source_state_]);
}

const Options::SourceOverrides* Options::overridesAtLocation(MapperRange range) const {
    if (range.begin.isInvalid()) {
        return nullptr;
    }
    if (range.begin.isOutput()) {
        return nullptr;
    }
    const std::uint32_t fileIdx = range.begin.fileIdx().as_index();
    auto fit = source_transitions_.find(fileIdx);
    if (fit == source_transitions_.end()) {
        return nullptr;
    }
    const auto& tr = fit->second;
    if (tr.empty()) {
        return nullptr;
    }
    const std::uint32_t off = range.begin.offset();
    auto it = std::upper_bound(tr.begin(), tr.end(), off, [](std::uint32_t value, const SourceTransition& t) { return value < t.offset; });
    if (it == tr.begin()) {
        return &source_states_[0]; // диагностика до первого перехода → база
    }
    --it;
    return &source_states_[it->state];
}

Severity Options::getByNameAt(std::string_view name, MapperRange range) const {
    const SourceOverrides* ov = overridesAtLocation(range);
    if (ov == nullptr) {
        ov = &source_states_[current_source_state_];
    }
    return resolveSeverity(name, ov);
}

void Options::recordSourceTransition(MapperRange range, std::size_t state) {
    if (range.begin.isInvalid()) {
        return;
    }
    if (range.begin.isOutput()) {
        return;
    }
    const std::uint32_t fileIdx = range.begin.fileIdx().as_index();
    const std::uint32_t off = range.begin.offset();
    auto& tr = source_transitions_[fileIdx];
    auto it = std::upper_bound(tr.begin(), tr.end(), off, [](std::uint32_t value, const SourceTransition& t) { return value < t.offset; });
    tr.insert(it, SourceTransition{off, state});
}

void Options::setSourceByName(std::string_view name, Severity severity, MapperRange range) {
    const OptionEntry& entry = requireOption(name);
    SourceOverrides next = source_states_[current_source_state_];
    auto vit = std::lower_bound(next.values.begin(), next.values.end(), entry.name, [](const auto& p, std::string_view n) { return p.first < n; });
    if (vit != next.values.end() && vit->first == entry.name) {
        vit->second = severity;
    } else {
        next.values.insert(vit, {entry.name, severity});
    }
    source_states_.push_back(std::move(next));
    current_source_state_ = source_states_.size() - 1;
    recordSourceTransition(range, current_source_state_);
}

void Options::setByName(std::string_view name, Severity severity) {
    requireOption(name).severity = severity;
}

bool Options::isExplicitlySetByName(std::string_view name) const {
    auto it = by_name_.find(name);
    return it != by_name_.end() && it->second.explicitly_set;
}

void Options::promoteIfNotExplicit(std::string_view name, Severity severity) {
    auto it = by_name_.find(name);
    if (it == by_name_.end() || it->second.explicitly_set) {
        return;
    }
    it->second.default_severity = severity;
    it->second.severity = severity;
}

bool Options::isRegisteredByName(std::string_view name) const {
    return by_name_.count(name) != 0;
}

WarnGroup Options::warnGroupsByName(std::string_view name) const {
    auto it = by_name_.find(name);
    return (it == by_name_.end()) ? WG_None : it->second.warn_groups;
}

// Парсинг CLI-аргументов формата -Wname[=value]. Останавливается на первом аргументе без -W.
std::span<char*> Options::parseArgv(std::span<char*> argv) {
    auto it = argv.begin();
    while (it != argv.end()) {
        std::string_view s(*it);
        if (!s.starts_with("-W")) {
            break;
        }
        std::string_view name = s.substr(2);

        // Команды вывода справки (стиль rustc): `-Whelp` — диагностики,
        // `-Whelp-dsl` — макросы загруженного dsl.src (первая строка дока), `-Whelp-dsl-full` — они же
        // с ПОЛНЫМ доком, `-Whelp-predef-macros` — предопределённые макросы @_..._. Options (diag) —
        // «лист» и не знает про DSL, поэтому здесь фиксируется только тема; печать выполняет приложение
        // (trustc.cpp) по helpTopic().
        if (name == "help" || name == "help-dsl" || name == "help-dsl-full" || name == "help-predef-macros" || name == "help-check-areas" ||
            name == "help-reflect" || name == "help-keywords") {
            help_topic_ = (name == "help-dsl")             ? HelpTopic::DslMacros
                          : (name == "help-dsl-full")      ? HelpTopic::DslMacrosFull
                          : (name == "help-predef-macros") ? HelpTopic::PredefMacros
                          : (name == "help-check-areas")   ? HelpTopic::CheckAreas
                          : (name == "help-reflect")       ? HelpTopic::ReflectBuiltins
                          : (name == "help-keywords")      ? HelpTopic::Keywords
                                                           : HelpTopic::Diagnostics;
            ++it;
            continue;
        }

        const auto eq = name.find('=');
        std::string_view arg_name = (eq == std::string_view::npos) ? name : name.substr(0, eq);

        bool negate = false;
        if (arg_name.starts_with("no-")) {
            negate = true;
            arg_name = arg_name.substr(3);
        }

        // Агрегаты и группы (стиль clang): -Wall/-Wextra/-Wpedantic и -W<group> включают все
        // диагностики, привязанные к данной группе (WarnGroup); -Wno-<group> выключает (ignore).
        if (eq == std::string_view::npos) {
            if (WarnGroup grp = warnGroupFromCli(arg_name); grp != WG_None) {
                for (auto& [nm, entry] : by_name_) {
                    if ((entry.warn_groups & grp) == WG_None) {
                        continue;
                    }
                    const Severity target = negate ? Severity::Ignore : entry.default_severity;
                    entry.explicitly_set = true; // выбор пользователя (группа) — политика не перетирает
                    setByName(nm, target);
                }
                ++it;
                continue;
            }
        }

        // -Werror / -Wno-error: глобальный переключатель (стиль clang/gcc).
        if (arg_name == "error") {
            m_werror = !negate;
            ++it;
            continue;
        }

        // Булев feature-флаг (управляемый через -W):
        //   -W<flag> → включить; -Wno-<flag> → выключить (сброс значения);
        //   -W<flag>=<value> → включить + задать строковое значение.
        // Флаги с w_diagnostic=false управляются ТОЛЬКО через -f<name>/-fno-<name> и здесь
        // не распознаются (-W<name> для них — неизвестная опция).
        if (isFlagByName(arg_name) && flagAllowsW(arg_name)) {
            if (negate) {
                setEnabledByName(arg_name, false);
            } else if (eq != std::string_view::npos) {
                // Валидация значения (валидатор флага): невалидно → ошибка (no silent fallback).
                if (!setFlagValueByName(arg_name, name.substr(eq + 1))) {
                    auto loc = MapperLocation();
                    if (m_diag) {
                        m_diag->reportError(diag::ErrorId::InvalidFlag, loc, name.substr(eq + 1), arg_name);
                    }
                    throw std::invalid_argument(std::string("Invalid flag value for -W").append(arg_name));
                }
            } else {
                setEnabledByName(arg_name, true);
            }
            ++it;
            continue;
        }

        if (eq != std::string_view::npos) {
            const auto val_str = name.substr(eq + 1);
            // Значения severity берутся из x-macro SEVERITIES (severityFromName), в т.ч. "ignore".
            const auto parsed = severityFromName(val_str);
            if (!parsed.has_value()) {
                auto loc = MapperLocation();
                if (m_diag) {
                    m_diag->reportError(diag::ErrorId::UnknownStatus, loc, val_str);
                }
                throw std::invalid_argument(std::string("Unknown status value: ").append(val_str));
            }
            setByName(arg_name, *parsed);
            if (auto entry = by_name_.find(arg_name); entry != by_name_.end()) {
                entry->second.explicitly_set = true; // -W<name>=<sev> — явный выбор пользователя
            }
        } else {
            // `-W<name>` / `-Wno-<name>` для severity-диагностики (стиль clang/gcc):
            //   -W<name>    -> уровень по умолчанию (включить);
            //   -Wno-<name> -> Severity::Ignore (выключить).
            auto entry = by_name_.find(arg_name);
            if (entry == by_name_.end()) {
                auto loc = MapperLocation();
                if (m_diag) {
                    m_diag->reportError(diag::ErrorId::UnknownOption3, loc, name);
                }
                throw std::invalid_argument(std::string("Unknown option: -W").append(name));
            }
            entry->second.explicitly_set = true; // -W<name>/ -Wno-<name> — явный выбор пользователя
            setByName(arg_name, negate ? Severity::Ignore : entry->second.default_severity);
        }
        ++it;
    }

    return {it, argv.end()};
}

namespace {
// Имя severity для справки (Severity::Ignore -> "ignore").
const char* sevToName(Severity s) {
    return severityName(s).data();
}
// CLI-суффиксы групп, к которым привязана диагностика (через запятую).
std::string groupNames(WarnGroup wg) {
    std::string s;
    for (WarnGroup g : kAllWarnGroups) {
        if ((wg & g) != WG_None) {
            if (!s.empty()) {
                s += ",";
            }
            s += std::string(warnGroupCli(g));
        }
    }
    return s;
}
} // namespace

// Печать списка диагностик для `-Whelp` (единый формат, сгруппирован по DiagGroup).
void Options::printHelp(std::ostream& os) const {
    os << "Diagnostics (-W<name>, -Wno-<name>, -W<name>=<severity>):\n";

    os << "\nGroups (-W<group>, -Wno-<group>):\n";
    for (WarnGroup g : kAllWarnGroups) {
        os << "  -W" << warnGroupCli(g) << "  (" << warnGroupName(g) << ")\n";
    }
    os << "  -Werror / -Wno-error   treat warnings as errors\n";

    for (int g = 0; g <= static_cast<int>(DiagGroup::Codegen); ++g) {
        const auto grp = static_cast<DiagGroup>(g);
        bool any = false;

        std::vector<const OptionEntry*> diags;
        for (const auto& [name, entry] : by_name_) {
            (void)name;
            if (entry.category == grp) {
                diags.push_back(&entry);
            }
        }
        std::sort(diags.begin(), diags.end(), [](const OptionEntry* a, const OptionEntry* b) { return a->name < b->name; });
        for (const OptionEntry* e : diags) {
            if (!any) {
                os << "\n" << diagGroupName(grp) << ":\n";
                any = true;
            }
            os << "  -W" << e->name << "  " << e->help;
            const std::string grps = groupNames(e->warn_groups);
            if (!grps.empty()) {
                os << "  [in: " << grps << "]";
            }
            os << "  (default: " << sevToName(e->severity) << ")\n";
        }

        std::vector<const FlagEntry*> flgs;
        for (const auto& [name, entry] : flags_) {
            (void)name;
            if (entry.category == grp && entry.w_diagnostic) {
                flgs.push_back(&entry);
            }
        }
        std::sort(flgs.begin(), flgs.end(), [](const FlagEntry* a, const FlagEntry* b) { return a->name < b->name; });
        for (const FlagEntry* f : flgs) {
            if (!any) {
                os << "\n" << diagGroupName(grp) << ":\n";
                any = true;
            }
            os << "  -W" << f->name << " / -Wno-" << f->name << "  " << f->help << "  (" << (f->enabled ? "on" : "off") << ")\n";
        }
    }

    os << "\n  -Whelp                show this list\n";
    os << "  -Whelp-dsl            list DSL macros (from the loaded stdlib/dsl.src) with the first line of their doc comments\n";
    os << "  -Whelp-dsl-full       list DSL macros with their FULL doc comments\n";
    os << "  -Whelp-predef-macros  list predefined macros (@_..._) with their descriptions\n";
    os << "  -Whelp-check-areas    list syntactic areas checkable via @_CHECK_AREA_\n";
    os << "  -Whelp-reflect        list compiler builtins (static reflection, name form _<имя>_) with their descriptions\n";
    os << "  -Whelp-keywords       list effective keywords (macros usable without '@' sigil)\n";
}

std::vector<std::string> Options::allWNames() const {
    std::vector<std::string> out;
    for (const auto& [name, entry] : by_name_) {
        (void)entry;
        out.push_back(std::string("-W") + std::string(name));
    }
    for (const auto& [name, entry] : flags_) {
        (void)entry;
        if (!entry.w_diagnostic) {
            continue; // флаг управляется через -f<name>, а не -W<name>
        }
        out.push_back(std::string("-W") + std::string(name));
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Сохраняет текущее лексическое состояние (source-overrides явных severity + снимок feature-флагов).
void Options::pushSource() {
    SourceFrame frame;
    frame.state = current_source_state_;
    frame.flags.reserve(flags_.size());
    for (const auto& [key, flag] : flags_) {
        (void)key;
        frame.flags.push_back({flag.name, flag.enabled, flag.value});
    }
    source_stack_.push_back(std::move(frame));
}

// Восстанавливает состояние на `@_OPTION_POP_` и фиксирует переход в таблице локации.
void Options::popSource(MapperRange range) {
    if (source_stack_.empty()) {
        throw std::runtime_error("Options::popSource: stack is empty");
    }
    SourceFrame frame = std::move(source_stack_.back());
    source_stack_.pop_back();
    for (const FlagSnapshot& snap : frame.flags) {
        auto it = flags_.find(snap.name);
        if (it != flags_.end()) {
            it->second.enabled = snap.enabled;
            it->second.value = snap.value;
        }
    }
    current_source_state_ = frame.state;
    recordSourceTransition(range, current_source_state_);
}

WarnGroup Options::warnGroupFromCli(std::string_view cli) {
    // Принимаем и суффикс (`-Wall` → "all"), и имя группы (`-Wno-Wall` → "Wall") - регистронезависимо.
    std::string s(cli);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (WarnGroup g : kAllWarnGroups) {
        auto lower = [](std::string_view v) {
            std::string r(v);
            std::transform(r.begin(), r.end(), r.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return r;
        };
        if (s == lower(warnGroupCli(g)) || s == lower(warnGroupName(g))) {
            return g;
        }
    }
    return WG_None;
}

} // namespace trust
