#pragma once

// Режим контроля переполнения стека (`--stack-check=<mode>`, FlagKind::StackCheck).
// Поведенческий value-флаг по аналогии с `--solver-mode`: монотонная шкала
//   off < explicit < recursion < auto
//   - off       - контроль выключен (атрибуты/макросы - no-op, рекурсия не анализируется);
//   - explicit  - проверки только явно размеченных функций (@[stack_check@]/@[stack_check(N)@])
//                 и явных вызовов trust_stack_check / trust_stack_check_set_limit;
//   - recursion - как explicit + диагностика (-Wstack-check-infer) незащищённых рекурсивных функций;
//   - auto      - как explicit + авто-маркировка рекурсивных функций stack_guard-маркером.
// Значение по умолчанию - explicit. Владелец флага - semantic; VALUE-тип режима и чистые хелперы —
// в `analysis/modes.hpp` (разделяются анализом и кодогеном как данные).
// Защитный запас (reserve) задаётся value-флагом FlagKind::StackCheckReserve (`--stack-check-reserve=<bytes>`);
// значение - целое число байт; по умолчанию (пусто) используется рантайм-дефолт kDefaultStackReserve (8192).

#include "analysis/modes.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace semantic {

// Value-типы и имена нативных функций — только из `analysis` (единый источник):
// здесь они используются с полной квалификацией, отдельных имён в `semantic` нет.

/// Режим контроля стека из diag::Options (значение флага StackCheck). По умолчанию - kExplicit.
/// Если флаг отключён (`-Wno-stack-check` / `@_OPTION_("stack-check","off")`, значение сброшено) -
/// режим kOff (контроль выключен).
[[nodiscard]] inline analysis::StackCheckMode stackCheckModeFromOptions(const Options& opts) noexcept {
    if (opts.isEnabled(semantic::FlagKind::StackCheck)) {
        if (auto val = opts.flagValue(semantic::FlagKind::StackCheck)) {
            if (auto m = analysis::parseStackCheckMode(*val)) {
                return *m;
            }
        }
    }
    return analysis::StackCheckMode::kOff;
}

/// Контроль стека активен (режим != off).
[[nodiscard]] inline bool stackCheckActive(const Options& opts) noexcept {
    return stackCheckModeFromOptions(opts) != analysis::StackCheckMode::kOff;
}

/// Минимальный резерв стека (reserve) из diag::Options (значение флага StackCheckReserve, байты).
/// nullopt - не задан (использовать рантайм-дефолт kDefaultStackReserve = 8192).
[[nodiscard]] inline std::optional<std::size_t> stackCheckReserveFromOptions(const Options& opts) noexcept {
    if (auto val = opts.flagValue(semantic::FlagKind::StackCheckReserve)) {
        std::size_t n = 0;
        const std::string_view s = *val;
        for (const char c : s) {
            if (c < '0' || c > '9') {
                return std::nullopt; // невалидное число - отсутствие значения (не тихий fallback,
                                     // а невыполнимость; валидатор должен был отсечь раньше)
            }
            n = n * 10 + static_cast<std::size_t>(c - '0');
        }
        return n;
    }
    return std::nullopt;
}

/// Разбор списка имён функций (флаг StackCheckFunctions, comma/space-separated). Имя эмитится в C++
/// ДОСЛОВНО — его определение может находиться в другой единице трансляции ([antipatterns.forbidden]), поэтому валидной
/// обязана быть ФОРМА имени: квалифицированный идентификатор-путь. `nullopt` — есть невалидный токен.
[[nodiscard]] inline std::optional<std::vector<std::string>> parseStackCheckFunctionNames(std::string_view value) {
    std::vector<std::string> names;
    std::string_view rest = value;
    while (!rest.empty()) {
        const std::size_t sep = rest.find_first_of(", \t");
        const std::string_view token = sep == std::string_view::npos ? rest : rest.substr(0, sep);
        if (!token.empty()) {
            if (!utils::isCppQualifiedName(token)) {
                return std::nullopt;
            }
            names.emplace_back(token);
        }
        if (sep == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(sep + 1);
    }
    if (names.empty() && !value.empty()) {
        return std::nullopt; // явно заданный список без имён (",," / пробелы) невалиден
    }
    return names;
}

/// Список имён функций, ограничивающих m_stack_limit для limit-проверок (флаг StackCheckFunctions).
/// Пусто - используются все функции .stack_sizes.
[[nodiscard]] inline std::vector<std::string> stackCheckFunctionsFromOptions(const Options& opts) {
    const auto value = opts.flagValue(semantic::FlagKind::StackCheckFunctions);
    if (!value) {
        return {};
    }
    std::optional<std::vector<std::string>> names = parseStackCheckFunctionNames(*value);
    EXPECT(names.has_value() && "StackCheckFunctions value must be validated when applied to Options");
    return std::move(*names);
}

} // namespace semantic
} // namespace trust
