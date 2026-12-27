#pragma once

// Поведенческие режимы компилятора, разделяемые АНАЛИЗОМ, КОДОГЕНЕРАЦИЕЙ и ВЕРИФИКАТОРОМ как
// ДАННЫЕ:
//   * режим trust-контрактов `--solver-mode` (assert/export/calculate);
//   * режим диагностики циклов без инварианта `-Wsolver-loop` и глобальный unroll;
//   * режим контроля переполнения стека `--stack-check` (off/explicit/recursion/auto);
//   * резерв и перечень функций контроля стека;
//   * имена нативных функций контроля стека (общие для распознавания семантикой и эмиссии кодогеном).
// Владельцы флагов — компоненты, объявившие их (`semantic` — solver/stack-check, `transpiler` —
// кодоген-флаги); каждый разрешает свои значения из `diag::Options` единственной именованной
// функцией и передаёт их потребителям структурой `BehavioralModes`. Ни кодоген, ни верификатор
// НЕ обращаются к `diag::Options`/`FlagKind` — это снимает зависимости transpiler → semantic
// и solver → semantic.

#include "analysis/builtin_catalog.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace analysis {

#define ANALYSIS_SOLVER_MODE_LIST(M) \
    M(kAssert, "assert")             \
    M(kExport, "export")             \
    M(kCalculate, "calculate")

#define ANALYSIS_SOLVER_MODE_ENUM(name, cli) name,
enum class SolverMode { ANALYSIS_SOLVER_MODE_LIST(ANALYSIS_SOLVER_MODE_ENUM) };
#undef ANALYSIS_SOLVER_MODE_ENUM

#define ANALYSIS_SOLVER_MODE_NAME(name, cli) cli,
inline constexpr std::string_view kSolverModeNames[] = {ANALYSIS_SOLVER_MODE_LIST(ANALYSIS_SOLVER_MODE_NAME)};
#undef ANALYSIS_SOLVER_MODE_NAME
#undef ANALYSIS_SOLVER_MODE_LIST

inline constexpr std::size_t kSolverModeCount = sizeof(kSolverModeNames) / sizeof(kSolverModeNames[0]);

/// Имя режима (для диагностик/справки). Известное значение обязательно.
[[nodiscard]] inline std::string_view solverModeName(SolverMode m) noexcept {
    const int idx = static_cast<int>(m);
    return (idx >= 0 && idx < static_cast<int>(kSolverModeCount)) ? kSolverModeNames[idx] : "unknown";
}

/// Разбор строкового значения опции `--solver-mode`. Неизвестное значение - nullopt (без тихого fallback).
[[nodiscard]] inline std::optional<SolverMode> parseSolverMode(std::string_view v) noexcept {
    for (std::size_t i = 0; i < kSolverModeCount; ++i) {
        if (kSolverModeNames[i] == v) {
            return static_cast<SolverMode>(i);
        }
    }
    return std::nullopt;
}

// Значения нужны валидатору флага (`semantic`) и верификатору (severity сообщения о цикле);
// верификатор получает их ДАННЫМИ через `BehavioralModes`.
#define ANALYSIS_SOLVER_LOOP_MODE_LIST(M) \
    M(kIgnore, "ignore")                  \
    M(kWarning, "warning")                \
    M(kError, "error")

#define ANALYSIS_SOLVER_LOOP_MODE_ENUM(name, cli) name,
enum class SolverLoopMode { ANALYSIS_SOLVER_LOOP_MODE_LIST(ANALYSIS_SOLVER_LOOP_MODE_ENUM) };
#undef ANALYSIS_SOLVER_LOOP_MODE_ENUM

#define ANALYSIS_SOLVER_LOOP_MODE_NAME(name, cli) cli,
inline constexpr std::string_view kSolverLoopModeNames[] = {ANALYSIS_SOLVER_LOOP_MODE_LIST(ANALYSIS_SOLVER_LOOP_MODE_NAME)};
#undef ANALYSIS_SOLVER_LOOP_MODE_NAME
#undef ANALYSIS_SOLVER_LOOP_MODE_LIST

inline constexpr std::size_t kSolverLoopModeCount = sizeof(kSolverLoopModeNames) / sizeof(kSolverLoopModeNames[0]);

/// Разбор строкового значения `-Wsolver-loop`. Неизвестное значение - nullopt (без тихого fallback).
[[nodiscard]] inline std::optional<SolverLoopMode> parseSolverLoopMode(std::string_view v) noexcept {
    for (std::size_t i = 0; i < kSolverLoopModeCount; ++i) {
        if (kSolverLoopModeNames[i] == v) {
            return static_cast<SolverLoopMode>(i);
        }
    }
    return std::nullopt;
}

#define ANALYSIS_STACK_CHECK_MODE_LIST(M) \
    M(kOff, "off")                        \
    M(kExplicit, "explicit")              \
    M(kRecursion, "recursion")            \
    M(kAuto, "auto")

#define ANALYSIS_STACK_CHECK_MODE_ENUM(name, cli) name,
enum class StackCheckMode { ANALYSIS_STACK_CHECK_MODE_LIST(ANALYSIS_STACK_CHECK_MODE_ENUM) };
#undef ANALYSIS_STACK_CHECK_MODE_ENUM

#define ANALYSIS_STACK_CHECK_MODE_NAME(name, cli) cli,
inline constexpr std::string_view kStackCheckModeNames[] = {ANALYSIS_STACK_CHECK_MODE_LIST(ANALYSIS_STACK_CHECK_MODE_NAME)};
#undef ANALYSIS_STACK_CHECK_MODE_NAME
#undef ANALYSIS_STACK_CHECK_MODE_LIST

inline constexpr std::size_t kStackCheckModeCount = sizeof(kStackCheckModeNames) / sizeof(kStackCheckModeNames[0]);

/// Имя режима (для диагностик/справки). Известное значение обязательно.
[[nodiscard]] inline std::string_view stackCheckModeName(StackCheckMode m) noexcept {
    const int idx = static_cast<int>(m);
    return (idx >= 0 && idx < static_cast<int>(kStackCheckModeCount)) ? kStackCheckModeNames[idx] : "unknown";
}

/// Разбор строкового значения `--stack-check`. Неизвестное значение - nullopt (без тихого fallback).
[[nodiscard]] inline std::optional<StackCheckMode> parseStackCheckMode(std::string_view v) noexcept {
    for (std::size_t i = 0; i < kStackCheckModeCount; ++i) {
        if (kStackCheckModeNames[i] == v) {
            return static_cast<StackCheckMode>(i);
        }
    }
    return std::nullopt;
}

// Имена сопоставляются ДОСЛОВНО и семантикой (распознавание известного имени), и транспилятором
// (эмиссия вызова), поэтому берутся из `types/intrinsics.hpp`; отдельного списка строк нет.
namespace stack_check_fn {

inline constexpr std::string_view kCheck = intrinsicName(IntrinsicId::kStackCheckCall);
inline constexpr std::string_view kSetReserve = intrinsicName(IntrinsicId::kStackCheckSetReserve);
inline constexpr std::string_view kGetReserve = intrinsicName(IntrinsicId::kStackCheckGetReserve);
inline constexpr std::string_view kGetLimit = intrinsicName(IntrinsicId::kStackCheckGetLimit);
inline constexpr std::string_view kSetLimit = intrinsicName(IntrinsicId::kStackCheckSetLimit);

inline constexpr std::string_view kAll[] = {kCheck, kSetReserve, kGetReserve, kGetLimit, kSetLimit};

} // namespace stack_check_fn

/// Значения, разрешённые владельцем флагов (`semantic`) из `diag::Options` и переданные
/// потребителям (кодоген, верификатор) как ДАННЫЕ.
struct BehavioralModes {
    std::optional<SolverMode> solver;                      ///< `--solver-mode`; nullopt = опция не задана.
    StackCheckMode stackCheck = StackCheckMode::kExplicit; ///< `--stack-check`; default explicit.
    std::optional<std::size_t> stackCheckReserve;          ///< `--stack-check-reserve` (байты).
    std::vector<std::string> stackCheckFunctions;          ///< `--stack-check-functions` (trust-имена).
    SolverLoopMode solverLoop = SolverLoopMode::kWarning;  ///< `-Wsolver-loop`: цикл без инварианта.
    bool solverLoopUnroll = false;                         ///< `-fsolver-loop-unroll`: глобальный unroll.
    bool overflowCheck = true;                             ///< `-foverflow-check` (владелец флага — transpiler).
    bool comments = true;                                  ///< `-fcomments` (владелец флага — transpiler).
    bool macroIsolation = true;                            ///< `-fmacro-isolation` (владелец флага — transpiler).
    bool backtrace = true;                                 ///< `-Wbacktrace` (владелец флага — transpiler).
    bool runtimeTypeInfo = true;                           ///< `-fruntime-type-info` (RTTI/номинальные дескрипторы).
    bool methodTables = true;                              ///< `-fmethod-tables` (method/witness-таблицы `<~`/`<~~`).
    bool reflection = false;                               ///< `-freflection` (name-index строкового имени типа).
};

/// Включены ли рантайм-проверки trust-условий (`--solver-mode=assert`).
[[nodiscard]] inline bool solverAssertEnabled(const BehavioralModes& m) noexcept {
    return m.solver.has_value() && *m.solver == SolverMode::kAssert;
}

/// Включён ли глобальный bounded-unrolling циклов без инварианта (режим верификатора).
[[nodiscard]] inline bool solverLoopUnrollEnabled(const BehavioralModes& m) noexcept {
    return m.solverLoopUnroll;
}

/// Активен ли контроль переполнения стека (режим != off).
[[nodiscard]] inline bool stackCheckActive(const BehavioralModes& m) noexcept {
    return m.stackCheck != StackCheckMode::kOff;
}

} // namespace analysis
} // namespace trust
