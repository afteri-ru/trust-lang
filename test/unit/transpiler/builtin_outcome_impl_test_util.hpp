#ifndef BUILTIN_OUTCOME_IMPL_TEST_UTIL_HPP
#define BUILTIN_OUTCOME_IMPL_TEST_UTIL_HPP
// test/unit/transpiler/builtin_outcome_impl_test_util.hpp
// Реализации типов исходов (OutcomeAny/OutcomePlus/OutcomeMinus) для юнит-тестов кодогенерации
// без загрузчика stdlib.
#include "support/cpp_facts_test_util.hpp"

namespace trust {

/// Реализации типов модуля `exceptions` для юнит-тестов без загрузчика stdlib.
/// В реальной сборке — stdlib/core/exceptions.src (`OutcomeMinus = %trust::OutcomeMinus`, ...).
inline void seedOutcomeRuntimeImpl(Context& ctx) {
    const auto defineOnce = [&ctx](std::string_view name, std::string_view cpp) {
        if (!test::builtinImplemented(ctx.readTypes(), ctx.target(), name)) {
            test::defineBuiltinImpl(ctx.readTypes(), ctx.target(), name, std::string(cpp), {"@stdlib/outcomes.hpp"}, {});
        }
    };
    defineOnce("OutcomeAny", "trust::OutcomeAny");
    defineOnce("OutcomePlus", "trust::OutcomePlus");
    defineOnce("OutcomeMinus", "trust::OutcomeMinus");
}

} // namespace trust
#endif // BUILTIN_OUTCOME_IMPL_TEST_UTIL_HPP
