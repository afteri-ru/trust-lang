#pragma once

// ЕДИНСТВЕННОЕ определение переиспользуемого механизма «набора опций».
// Каждая компонента объявляет СВОИ диагностики/флаги в своём заголовке через
// TRUST_DIAG_SET / TRUST_FLAG_SET (пер-компонентный единственный источник данных).
// Макрос генерирует enum и ADL-доступы (diagName/diagHelp/diagDefaultSeverity/
// diagWarnGroups/diagCategory и flagName/flagHelp/flagCategory) в указанном namespace NS.
// Сам макрос определён здесь ОДИН раз и переиспользуется всеми компонентами — ничего не
// повторяется вручную. Options::add<T> / report<T> в diag используют эти доступы через ADL,
// поэтому diag остаётся листом (не включает заголовки компонентов).

#include "diag/decl/options_decl.hpp"

#include <span>
#include <string_view>

namespace trust {

/// Дескриптор severity-диагностики (генерируется TRUST_DIAG_SET из данных компоненты).
struct DiagDesc {
    std::string_view name;
    std::string_view help;
    Severity default_severity;
    WarnGroup warn_groups;
    DiagGroup category;
};

/// Дескриптор feature-флага (генерируется TRUST_FLAG_SET из данных компоненты).
struct FlagDesc {
    std::string_view name;
    std::string_view help;
    DiagGroup category;
    /// Допустимые значения value-флага — ПЕРЕЧИСЛЕНИЕ (типизированный список имён, генерируется
    /// X-macro компоненты-владельца); пусто — флага-значения нет. ЕДИНСТВЕННЫЙ источник словаря:
    /// его читают валидатор реестра, парсер стадии-владельца, текст ошибки драйвера и справка.
    std::span<const std::string_view> values;
};

} // namespace trust

// Внутренние helper-макросы (определяются один раз, переиспользуются любым набором).
// Формат строки TRUST_DIAG_SET: M(EnumName, "cli", SevName, "help", WarnGroupMask).
#define TRUST_DG_ENUM(name, cli, sev, help, grp) name,
#define TRUST_DG_DESC(name, cli, sev, help, grp) {cli, help, Severity::sev, grp, DiagGroup::Diagnostics},

// Формат строки TRUST_FLAG_SET: M(EnumName, "cli", "default_value", DiagGroup, "help"[, value_names]).
// Значение по умолчанию value-флага идёт СРАЗУ ПОСЛЕ имени опции, описание - последним аргументом.
// Необязательный последний аргумент — ПЕРЕЧИСЛЕНИЕ допустимых значений value-флага (список имён,
// сгенерированный X-macro компоненты; пусто — нет списка).
// Вспомогательные макросы вариадические, чтобы быть совместимыми со списками, не задающими
// значение по умолчанию (пустая строка "" = нет значения по умолчанию).
#define TRUST_FL_ENUM(name, ...) name,
// Выбор формы по арности (5 или 6 аргументов): перегрузка макроса по числу аргументов.
#define TRUST_FL_DESC(...) TRUST_FL_PICK(__VA_ARGS__, TRUST_FL_DESC_WITH_VALUES, TRUST_FL_DESC_PLAIN)(__VA_ARGS__)
#define TRUST_FL_PICK(_1, _2, _3, _4, _5, _6, NAME, ...) NAME
#define TRUST_FL_DESC_PLAIN(name, cli, defval, grp, help) {cli, help, grp, {}},
#define TRUST_FL_DESC_WITH_VALUES(name, cli, defval, grp, help, values) {cli, help, grp, values},

// TRUST_DIAG_SET(NS, ENUM, LIST): в namespace NS генерирует enum ENUM и ADL-доступы
// diagName/diagHelp/diagDefaultSeverity/diagWarnGroups/diagCategory из пер-компонентного LIST.
#define TRUST_DIAG_SET(NS, ENUM, LIST)                                  \
    namespace NS {                                                      \
    enum class ENUM : int { LIST(TRUST_DG_ENUM) };                      \
    inline constexpr DiagDesc k##ENUM##Descs[] = {LIST(TRUST_DG_DESC)}; \
    constexpr std::string_view diagName(ENUM k) {                       \
        return k##ENUM##Descs[static_cast<int>(k)].name;                \
    }                                                                   \
    constexpr std::string_view diagHelp(ENUM k) {                       \
        return k##ENUM##Descs[static_cast<int>(k)].help;                \
    }                                                                   \
    constexpr Severity diagDefaultSeverity(ENUM k) {                    \
        return k##ENUM##Descs[static_cast<int>(k)].default_severity;    \
    }                                                                   \
    constexpr WarnGroup diagWarnGroups(ENUM k) {                        \
        return k##ENUM##Descs[static_cast<int>(k)].warn_groups;         \
    }                                                                   \
    constexpr DiagGroup diagCategory(ENUM) {                            \
        return DiagGroup::Diagnostics;                                  \
    }                                                                   \
    }

// TRUST_FLAG_SET(NS, ENUM, LIST): в namespace NS генерирует enum ENUM и ADL-доступы
// flagName/flagHelp/flagCategory из пер-компонентного LIST.
#define TRUST_FLAG_SET(NS, ENUM, LIST)                                  \
    namespace NS {                                                      \
    enum class ENUM : int { LIST(TRUST_FL_ENUM) };                      \
    inline constexpr FlagDesc k##ENUM##Descs[] = {LIST(TRUST_FL_DESC)}; \
    constexpr std::string_view flagName(ENUM k) {                       \
        return k##ENUM##Descs[static_cast<int>(k)].name;                \
    }                                                                   \
    constexpr std::string_view flagHelp(ENUM k) {                       \
        return k##ENUM##Descs[static_cast<int>(k)].help;                \
    }                                                                   \
    constexpr DiagGroup flagCategory(ENUM k) {                          \
        return k##ENUM##Descs[static_cast<int>(k)].category;            \
    }                                                                   \
    constexpr std::span<const std::string_view> flagValues(ENUM k) {  \
        return k##ENUM##Descs[static_cast<int>(k)].values;              \
    }                                                                   \
    }
