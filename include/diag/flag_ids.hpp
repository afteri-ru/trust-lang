#pragma once

// Нейтральные идентификаторы (cli-имена) поведенческих флагов, которые применяет драйвер.
// Владельцы флагов (semantic, transpiler, verify) объявляют СВОИ списки
// (TRUST_FLAG_SET) и берут cli-имя из этого заголовка: строка определяется ОДИН раз здесь,
// а метаданные (значение по умолчанию, группа, help) и регистрация остаются у владельца.
// Благодаря этому `driver` применяет флаги по имени, не включая заголовки владельцев
// (иначе появляется ребро driver->semantic / driver->transpiler).

#include <string>
#include <string_view>

namespace trust {
namespace diag {

namespace flag_id {

inline constexpr std::string_view kSolverMode = "solver-mode";
inline constexpr std::string_view kSolverLoopUnroll = "solver-loop-unroll";
inline constexpr std::string_view kRuntimeTypeInfo = "runtime-type-info";
inline constexpr std::string_view kMethodTables = "method-tables";
inline constexpr std::string_view kReflection = "reflection";
inline constexpr std::string_view kKeywords = "keywords";
inline constexpr std::string_view kStackCheck = "stack-check";
inline constexpr std::string_view kStackCheckReserve = "stack-check-reserve";
inline constexpr std::string_view kStackCheckFunctions = "stack-check-functions";
inline constexpr std::string_view kComments = "comments";
inline constexpr std::string_view kOverflowCheck = "overflow-check";
inline constexpr std::string_view kMacroIsolation = "macro-isolation";
inline constexpr std::string_view kVerify = "verify";
inline constexpr std::string_view kArgTypeDerive = "arg-type-derive";
inline constexpr std::string_view kArgTypeLimit = "arg-type-limit";
inline constexpr std::string_view kArgTypeWidenDiag = "arg-type-widen";
inline constexpr std::string_view kArgTypeLimitDiag = "arg-type-limit";
inline constexpr std::string_view kArgWideArgDiag = "arg-wide-arg";

} // namespace flag_id

/// Каноничное написание булева `-f`-флага: `-f<name>` / `-fno-<name>`. ЕДИНСТВЕННОЕ место
/// форматирования синтаксической формы (парсер, драйвер, диагностики); имя — из `flag_id`.
[[nodiscard]] inline std::string boolFlagSpelling(std::string_view name, bool enabled) {
    return std::string(enabled ? "-f" : "-fno-") + std::string(name);
}

} // namespace diag
} // namespace trust
