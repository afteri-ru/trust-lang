#pragma once

#include "diag/severity.hpp"
#include "diag/decl/options_decl.hpp"
#include "location/location.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

class DiagnosticEngine;

// Options - реестр диагностик/флагов, ключуется по cli-имени.
// Каждая компонента объявляет СВОИ диагностики/флаги в своём заголовке через
// TRUST_DIAG_SET/TRUST_FLAG_SET (diag/diag_set.hpp) и регистрирует их через
// Options::add<T> / Options::addFlag<T> (метаданные берутся через ADL из пер-компонентной
// декларации; diag остаётся листом - не включает заголовки компонентов).
class Options {
  public:
    explicit Options(DiagnosticEngine& diag);

    /// Регистрирует severity-диагностику. Метаданные через ADL: diagName/diagHelp/
    /// diagDefaultSeverity/diagWarnGroups (id - пер-компонентный enum). Категория `-Whelp`
    /// у severity-диагностик одна — `DiagGroup::Diagnostics`.
    template <typename T>
        requires std::is_enum_v<T>
    void add(T id) {
        addImpl(diagName(id), diagHelp(id), diagDefaultSeverity(id), diagWarnGroups(id), DiagGroup::Diagnostics);
    }

    /// Регистрирует feature-флаг (по умолчанию выключен). Метаданные через ADL:
    /// flagName/flagHelp/flagCategory (id - пер-компонентный enum). Необязательное default_value -
    /// значение по умолчанию value-флага (пусто = нет значения по умолчанию).
    template <typename T>
        requires std::is_enum_v<T>
    void addFlag(T id, std::string_view default_value = {}) {
        addFlagImpl(flagName(id), flagHelp(id), flagCategory(id), default_value, flagValues(id));
    }

    /// Регистрирует feature-флаг, НЕ управляемый через `-W<name>`/`-Wno-<name>` (w_diagnostic=false).
    /// Такой флаг включается/выключается ТОЛЬКО поведенческим флагом драйвера (`-f<name>`/`-fno-<name>`),
    /// а `-W<name>` для него — неизвестная опция. isEnabled/setEnabled работают как обычно.
    template <typename T>
        requires std::is_enum_v<T>
    void addFlagNonw(T id, std::string_view default_value = {}) {
        addFlagNonwImpl(flagName(id), flagHelp(id), flagCategory(id), default_value, flagValues(id));
    }

    /// Текущий уровень severity (учитывает -Werror). Severity::Ignore = диагностика выключена.
    template <typename T>
        requires std::is_enum_v<T>
    Severity get(T id) const {
        return getByName(diagName(id));
    }
    /// Текущий уровень severity по cli-имени; Severity::Ignore = выключена; бросает, если не зарегистрирована.
    [[nodiscard]] Severity getByName(std::string_view name) const;
    /// Позиционно-зависимый уровень severity: состояние source-прагм, действовавшее в локации `range`
    /// (таблица переходов `@_OPTION_`/`@_OPTION_PUSH_/POP_`), наложенное на базу CLI. Для файла без
    /// переходов/invalid range — текущее состояние (`getByName`). Единая точка для поздних проходов.
    [[nodiscard]] Severity getByNameAt(std::string_view name, MapperRange range) const;
    template <typename T>
        requires std::is_enum_v<T>
    [[nodiscard]] Severity getAt(T id, MapperRange range) const {
        return getByNameAt(diagName(id), range);
    }

    template <typename T>
        requires std::is_enum_v<T>
    void set(T id, Severity severity) {
        setByName(diagName(id), severity);
    }
    void setByName(std::string_view name, Severity severity);
    /// Задана ли severity пользователем явно (`-W<name>` / `-W<name>=sev` / группа).
    [[nodiscard]] bool isExplicitlySetByName(std::string_view name) const;
    /// Политика повышает default severity, но НЕ перетирает явный выбор пользователя.
    void promoteIfNotExplicit(std::string_view name, Severity severity);

    template <typename T>
        requires std::is_enum_v<T>
    bool isRegistered(T id) const {
        return isRegisteredByName(diagName(id));
    }
    [[nodiscard]] bool isRegisteredByName(std::string_view name) const;

    template <typename T>
        requires std::is_enum_v<T>
    WarnGroup warnGroups(T id) const {
        return warnGroupsByName(diagName(id));
    }
    /// Группы-агрегаты, к которым привязана диагностика (из зарегистрированной записи).
    [[nodiscard]] WarnGroup warnGroupsByName(std::string_view name) const;

    /// true, если cli-имя является флагом (а не severity-опцией).
    [[nodiscard]] bool isFlagByName(std::string_view name) const;

    template <typename T>
        requires std::is_enum_v<T>
    bool isEnabled(T id) const {
        return isEnabledByName(flagName(id));
    }
    /// Текущее состояние флага по cli-имени (незарегистрированный = false).
    [[nodiscard]] bool isEnabledByName(std::string_view name) const;

    /// Включить/выключить флаг; false, если флаг не найден.
    template <typename T>
        requires std::is_enum_v<T>
    bool setEnabled(T id, bool enabled) {
        return setEnabledByName(flagName(id), enabled);
    }
    bool setEnabledByName(std::string_view name, bool enabled);

    template <typename T>
        requires std::is_enum_v<T>
    std::optional<std::string_view> flagValue(T id) const {
        return flagValueByName(flagName(id));
    }
    [[nodiscard]] std::optional<std::string_view> flagValueByName(std::string_view name) const;

    /// ПЕРЕЧИСЛЕНИЕ допустимых значений value-флага (метаданные флага, типизированный список имён);
    /// пустой список — флаг объявлен без значений либо не зарегистрирован.
    [[nodiscard]] std::span<const std::string_view> flagValuesByName(std::string_view name) const noexcept;

    /// Установить значение флага (неявно включает); false, если флаг не найден.
    template <typename T>
        requires std::is_enum_v<T>
    bool setFlagValue(T id, std::string_view value) {
        return setFlagValueByName(flagName(id), value);
    }
    bool setFlagValueByName(std::string_view name, std::string_view value);

    /// Валидатор допустимых значений value-флага. Если зарегистрирован, setFlagValueByName
    /// отклоняет недопустимые значения (возвращает false - вызывающий выдаёт ошибку). Это
    /// гарантирует «no silent fallback»: потребитель флага видит только валидные значения.
    using FlagValidator = std::function<bool(std::string_view)>;
    template <typename T>
        requires std::is_enum_v<T>
    bool setFlagValidator(T id, FlagValidator validator) {
        return setFlagValidatorByName(flagName(id), std::move(validator));
    }
    bool setFlagValidatorByName(std::string_view name, FlagValidator validator);

    std::span<char*> parseArgv(std::span<char*> argv);

    /// Тема справки, запрошенной через `-Whelp` / `-Whelp-dsl` / `-Whelp-predef-macros` /
    /// `-Whelp-check-areas`.
    /// Options (diag) — «лист» и не знает про DSL/макросы/области, поэтому печать самой справки
    /// выполняется ВНЕ Options (в приложении, trustc.cpp); здесь фиксируется только факт
    /// и тема запроса.
    enum class HelpTopic : int {
        None = 0,        ///< справка не запрашивалась
        Diagnostics,     ///< `-Whelp` — список диагностик (printHelp)
        DslMacros,       ///< `-Whelp-dsl` — список макросов из загруженного dsl.src
        DslMacrosFull,   ///< `-Whelp-dsl-full` — то же, но с ПОЛНЫМ текстом док-комментария (не только первая строка)
        PredefMacros,    ///< `-Whelp-predef-macros` — список предопределённых макросов @_..._
        CheckAreas,      ///< `-Whelp-check-areas` — список синтаксических областей @_CHECK_AREA_
        ReflectBuiltins, ///< `-Whelp-reflect` — список встроенных рефлекторов компилятора `_name_`
        Keywords,        ///< `-Whelp-keywords` — эффективный список ключевых слов (без `@`)
    };

    /// true, если встретилась любая команда справки (`-Whelp` / `-Whelp-dsl` / ... ).
    [[nodiscard]] bool helpRequested() const { return help_topic_ != HelpTopic::None; }
    /// Тема запрошенной справки (None — справка не запрашивалась). Печать по теме — обязанность
    /// приложения (см. helpRequested).
    [[nodiscard]] HelpTopic helpTopic() const { return help_topic_; }

    /// Печатает список всех зарегистрированных диагностик (severity-опции и feature-флаги)
    /// в едином формате. Используется для `-Whelp` (HelpTopic::Diagnostics).
    void printHelp(std::ostream& os) const;

    /// Все зарегистрированные cli-имена (severity-опции и флаги) с префиксом `-W` — для
    /// shell-completion (`trustc --complete-options`).
    [[nodiscard]] std::vector<std::string> allWNames() const;

    /// Позиционно-зависимое управление severity из исходного кода (прагмы `@_OPTION_*`). Стек
    /// push/pop — лексический; результат материализуется в таблицу переходов «локация→состояние»
    /// (модель Clang DiagStateMap / GCC diagnostic_option_classifier), поэтому поздние проходы
    /// (finalize и др.), репортующие с диапазоном, видят состояние, действовавшее в этой локации.
    void setSourceByName(std::string_view name, Severity severity, MapperRange range);
    template <typename T>
        requires std::is_enum_v<T>
    void setSource(T id, Severity severity, MapperRange range) {
        setSourceByName(diagName(id), severity, range);
    }
    void pushSource();
    void popSource(MapperRange range);

    /// Единая точка применения лимита ошибок из CLI: делегирует DiagnosticEngine
    /// (0 = без лимита; значение по умолчанию — kDefaultErrorLimit).
    void setErrorLimit(std::size_t limit);

    /// CLI-суффикс группы → WarnGroup ("all"→WG_Wall, "unused"→WG_Wunused, ...);
    /// WG_None, если имя не является группой.
    [[nodiscard]] static WarnGroup warnGroupFromCli(std::string_view cli);

  private:
    struct OptionEntry {
        std::string_view name;
        std::string_view help;                         ///< подсказка для `-Whelp`
        Severity default_severity = Severity::Warning; ///< уровень по умолчанию (для -Wall сброса)
        Severity severity = Severity::Warning;         ///< БАЗОВЫЙ уровень (CLI/драйвер); source-прагмы его НЕ меняют
        WarnGroup warn_groups = WG_None;               ///< группы-агрегаты
        DiagGroup category = DiagGroup::Diagnostics;   ///< категория `-Whelp`
        bool explicitly_set = false;                   ///< severity задана пользователем (`-W...`); политика не перетирает
    };

    /// Запись булевого feature-флага: вкл/выкл + необязательное строковое значение + метаданные.
    struct FlagEntry {
        std::string_view name;
        std::string_view help;                    ///< подсказка для `-Whelp`
        DiagGroup category = DiagGroup::Analysis; ///< категория `-Whelp`
        std::span<const std::string_view> values; ///< ПЕРЕЧИСЛЕНИЕ допустимых значений value-флага
        bool enabled = false;
        bool w_diagnostic = true; ///< true — управляется через -W<name>; false — только -f<name>
        std::optional<std::string> value;
        FlagValidator validator; ///< валидатор допустимых значений value-флага (nullptr = нет)
    };

    /// Снимок source-переопределений severity (по cli-именам; только отличные от базы). Иммутабелен:
    /// создаётся при изменении `@_OPTION_`/pop и разделяется таблицей переходов.
    struct SourceOverrides {
        std::vector<std::pair<std::string_view, Severity>> values; ///< сортировано по name
    };
    /// Переход состояния в файле: с offset-а действует состояние `state`.
    struct SourceTransition {
        std::uint32_t offset = 0;
        std::size_t state = 0;
    };
    /// Снимок feature-флага для восстановления на `@_OPTION_POP_`.
    struct FlagSnapshot {
        std::string_view name;
        bool enabled = false;
        std::optional<std::string> value;
    };
    /// Кадр лексического стека `@_OPTION_PUSH_`: состояние severity + флаги.
    struct SourceFrame {
        std::size_t state = 0;
        std::vector<FlagSnapshot> flags;
    };

    /// Применяет глобальный `-Werror` к разрешённой severity.
    [[nodiscard]] Severity severityWithWerror(Severity sev) const noexcept;
    /// Зарегистрированная запись опции; неизвестное имя — диагностика + исключение (единая точка).
    [[nodiscard]] const OptionEntry& requireOption(std::string_view name) const;
    [[nodiscard]] OptionEntry& requireOption(std::string_view name);
    /// Неизвестное имя опции: диагностика `UnknownOption` + исключение (единая точка для requireOption).
    [[noreturn]] void failUnknownOption(std::string_view name) const;
    /// Severity опции с наложением source-overrides `overrides` (nullptr — без overlay) + `-Werror`.
    [[nodiscard]] Severity resolveSeverity(std::string_view name, const SourceOverrides* overrides) const;
    /// Состояние source-overrides, действующее в локации `range`; nullptr — локация не покрыта
    /// таблицей переходов (файл без прагм/invalid range) → вызывающий использует текущее состояние.
    [[nodiscard]] const SourceOverrides* overridesAtLocation(MapperRange range) const;
    /// Запись перехода `(file, offset) → state` в отсортированную таблицу файла.
    void recordSourceTransition(MapperRange range, std::size_t state);

    /// Регистрирует severity-диагностику (по cli-имени). Проверяет дубликаты, сохраняет метаданные.
    void addImpl(std::string_view name, std::string_view help, Severity default_severity, WarnGroup warn_groups, DiagGroup category);
    /// default_value - значение по умолчанию value-флага (пусто = нет); задаётся в момент регистрации.
    /// values - ПЕРЕЧИСЛЕНИЕ допустимых значений value-флага (пустой список = нет).
    void addFlagImpl(std::string_view name, std::string_view help, DiagGroup category, std::string_view default_value,
                     std::span<const std::string_view> values = {});
    /// Как addFlagImpl, но флаг НЕ управляется через -W (w_diagnostic=false; см. addFlagNonw).
    void addFlagNonwImpl(std::string_view name, std::string_view help, DiagGroup category, std::string_view default_value,
                         std::span<const std::string_view> values = {});

    /// true, если флаг с данным cli-именем управляется через `-W<name>` (w_diagnostic).
    [[nodiscard]] bool flagAllowsW(std::string_view name) const;

    std::unordered_map<std::string_view, OptionEntry> by_name_;
    std::unordered_map<std::string_view, FlagEntry> flags_;
    /// Иммутабельные состояния source-overrides; `[0]` — пустое (база CLI/драйвера).
    std::vector<SourceOverrides> source_states_{SourceOverrides{}};
    /// Состояние, действующее в текущей точке разбора (для `getByName`/fallback).
    std::size_t current_source_state_ = 0;
    /// Таблица переходов по файлам: fileIdx (raw input index) → отсортированные по offset переходы.
    std::unordered_map<std::uint32_t, std::vector<SourceTransition>> source_transitions_;
    /// Лексический стек `@_OPTION_PUSH_/POP_` (состояние severity + снимок флагов).
    std::vector<SourceFrame> source_stack_;
    /// Тема запрошенной справки (None = справка не запрашивалась; -Whelp/-Whelp-dsl/-Whelp-predef-macros).
    HelpTopic help_topic_ = HelpTopic::None;
    /// Глобальный `-Werror`: повышает все предупреждения до ошибок (стиль clang/gcc).
    bool m_werror = false;
    DiagnosticEngine* m_diag = nullptr;
};

} // namespace trust
