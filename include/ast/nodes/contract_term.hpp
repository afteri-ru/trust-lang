#pragma once

// Нейтральный словарь КОНТРАКТНЫХ терминов, разбираемых в выражениях trust-контрактов
// (`@{ [term:] expr @}`). Это НЕ элементы языка и НЕ принадлежность конкретного решателя:
// каждый proof-бэкенд (SMT/Z3 и будущие) сам отображает терм в свою кодировку. Записываются
// маркером `@( term, args... @)` (пара лексем @(/@), симметрично @{/@); первый аргумент —
// СТРОГО маркер термина из этого списка. Мнемонические макросы (z3_old/z3_forall/...) —
// тонкие обёртки над `@( term, ... @)`.
// Единый источник: один список порождает enum ContractTermKind, имя (contractTermName) и
// обратный разбор (parseContractTerm) - по образцу TRUST_PROP_KIND (ast/trust_prop.hpp).

#include <cstddef>
#include <optional>
#include <string_view>

#define CONTRACT_TERM_LIST(M) \
    M(Old, "old", 1)         \
    M(Forall, "forall", 2)   \
    M(Exists, "exists", 2)   \
    M(Fresh, "fresh", 1)     \
    M(Length, "length", 1)   \
    M(Result, "result", 0)   \
    M(Unroll, "unroll", 1)

namespace trust {

#define CONTRACT_TERM_ENUM(name, str, arity) name,
enum class ContractTermKind { CONTRACT_TERM_LIST(CONTRACT_TERM_ENUM) kUnknown };
#undef CONTRACT_TERM_ENUM

#define CONTRACT_TERM_NAME(name, str, arity) str,
inline constexpr std::string_view kContractTermNames[] = {CONTRACT_TERM_LIST(CONTRACT_TERM_NAME)};
#undef CONTRACT_TERM_NAME

inline constexpr std::size_t kContractTermCount = sizeof(kContractTermNames) / sizeof(kContractTermNames[0]);

/// Арность термина (число аргументов после маркера): Old=1, Forall=2, Result=0, ...
[[nodiscard]] inline constexpr int contractTermArity(ContractTermKind e) noexcept {
    switch (e) {
#define CONTRACT_TERM_ARITY(name, str, arity) \
    case ContractTermKind::name:              \
        return arity;
        CONTRACT_TERM_LIST(CONTRACT_TERM_ARITY)
#undef CONTRACT_TERM_ARITY
    case ContractTermKind::kUnknown:
        return -1;
    }
}

static_assert(static_cast<std::size_t>(ContractTermKind::kUnknown) == kContractTermCount, "CONTRACT_TERM_LIST and kContractTermNames must stay in sync");

/// Имя термина (для диагностик/печати). Известное значение обязательно.
[[nodiscard]] inline constexpr std::string_view contractTermName(ContractTermKind e) noexcept {
    const int idx = static_cast<int>(e);
    return (idx >= 0 && idx < static_cast<int>(kContractTermCount)) ? kContractTermNames[idx] : "unknown";
}

/// Разбор строкового маркера термина. Неизвестное имя - nullopt.
[[nodiscard]] inline constexpr std::optional<ContractTermKind> parseContractTerm(std::string_view v) noexcept {
    for (std::size_t i = 0; i < kContractTermCount; ++i) {
        if (kContractTermNames[i] == v) {
            return static_cast<ContractTermKind>(i);
        }
    }
    return std::nullopt;
}

} // namespace trust

#undef CONTRACT_TERM_LIST