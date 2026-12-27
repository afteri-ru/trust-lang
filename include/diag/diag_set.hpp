#pragma once

// ЕДИНСТВЕННОЕ определение переиспользуемого механизма «набора опций/диагностик».
// Каждая компонента объявляет СВОИ диагностики/флаги в своём заголовке через
// TRUST_DIAG_SET / TRUST_FLAG_SET (warnings/флаги) и TRUST_ERROR_SET (errors) —
// пер-компонентный единственный источник данных. Макросы генерируют enum и ADL-доступы
// (diagName/diagHelp/... и flagName/... ; errorCode/errorMessage) в указанном namespace NS.
// Определены здесь ОДИН раз и переиспользуются — ничего не повторяется вручную.
// Options::add<T> / report<T> в diag используют эти доступы через ADL, поэтому diag остаётся
// листом (не включает заголовки компонентов).

#include "diag/decl/options_decl.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace trust {

/// Дескриптор severity-диагностики (генерируется TRUST_DIAG_SET из данных компоненты).
/// Категория `-Whelp` у severity-диагностик одна (`DiagGroup::Diagnostics`) и задаётся в
/// `Options::add`, а не хранится в каждой записи ([fact.owner]).
struct DiagDesc {
    std::string_view name;
    std::string_view help;
    Severity default_severity;
    WarnGroup warn_groups;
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

/// Дескриптор error-кода (генерируется TRUST_ERROR_SET). `code` — СТАБИЛЬНЫЙ внешний числовой
/// идентификатор (единственное хранилище, [fact.owner]); `message` — человеческий текст (владелец — таблица;
/// call-site передаёт только аргументы). Enum — ключ-индекс этой же таблицы (одна запись на код).
struct ErrorDesc {
    std::uint32_t code;
    std::string_view message;
};

/// Плоский вид таблицы error-кодов компоненты (указатель на статический массив; НЕ копия — [fact.owner]).
using ErrorTable = std::span<const ErrorDesc>;

/// Регистрация error-таблицы компоненты (static-init; реестр хранит УКАЗАТЕЛИ, не копии).
/// Возвращает true — значение используется в static-init булевой переменной.
bool registerErrorTable(std::string_view component, ErrorTable table);

/// Обход всех зарегистрированных error-таблиц (единый реестр для CLI-справки по кодам).
void forEachErrorTable(const std::function<void(std::string_view component, ErrorTable table)>& fn);

} // namespace trust

// Внутренние helper-макросы (определяются один раз, переиспользуются любым набором).
// Формат строки TRUST_DIAG_SET: M(EnumName, "cli", SevName, "help", WarnGroupMask).
#define TRUST_DG_ENUM(name, cli, sev, help, grp) name,
#define TRUST_DG_DESC(name, cli, sev, help, grp) {cli, help, Severity::sev, grp},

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
// diagName/diagHelp/diagDefaultSeverity/diagWarnGroups из пер-компонентного LIST.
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
    constexpr std::span<const std::string_view> flagValues(ENUM k) {    \
        return k##ENUM##Descs[static_cast<int>(k)].values;              \
    }                                                                   \
    }

// TRUST_ERROR_SET(NS, ENUM, LIST): error-коды компоненты. Формат строки M(EnumName, id, "message").
// Генерирует enum ENUM : uint32_t (КЛЮЧ-ИНДЕКС записи) и ADL-доступы errorCode/errorMessage.
// ЕДИНСТВЕННОЕ хранилище факта — массив записей k<ENUM>Descs: code (стабильный внешний id) и
// message (владелец текста). Enum-значение не является вторым носителем кода ([fact.owner]).
// Эмиссия — DiagnosticEngine::reportError (severity фиксирована Error, опции -W не применяются);
// регистрация как `-W`-опция не выполняется. ЕДИНЫЙ механизм реестра диагностик компоненты:
// TRUST_DIAG_SET (warnings/messages) + TRUST_ERROR_SET (errors) — в одном заголовке.
#define TRUST_ER_ENUM(name, id, msg) name,
#define TRUST_ER_DESC(name, id, msg) {id, msg},
#define TRUST_ERROR_SET(NS, ENUM, LIST)                                                                                            \
    namespace NS {                                                                                                                 \
    enum class ENUM : std::uint32_t { LIST(TRUST_ER_ENUM) };                                                                       \
    inline constexpr ::trust::ErrorDesc k##ENUM##Descs[] = {LIST(TRUST_ER_DESC)};                                                  \
    constexpr std::string_view errorMessage(ENUM k) noexcept {                                                                     \
        return k##ENUM##Descs[static_cast<std::size_t>(k)].message;                                                                \
    }                                                                                                                              \
    constexpr std::uint32_t errorCode(ENUM k) noexcept {                                                                           \
        return k##ENUM##Descs[static_cast<std::size_t>(k)].code;                                                                   \
    }                                                                                                                              \
    [[maybe_unused]] inline const bool k##ENUM##Registered =                                                                       \
        ::trust::registerErrorTable(#NS, ::trust::ErrorTable{k##ENUM##Descs, sizeof(k##ENUM##Descs) / sizeof(k##ENUM##Descs[0])}); \
    }
