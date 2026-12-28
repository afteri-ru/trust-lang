#ifndef BUILTIN_EXCEPTION_IMPL_TEST_UTIL_HPP
#define BUILTIN_EXCEPTION_IMPL_TEST_UTIL_HPP
// test/unit/transpiler/builtin_exception_impl_test_util.hpp
// Реализации типов исключений (Exception) для юнит-тестов кодогенерации
// без загрузчика stdlib.
#include "support/cpp_facts_test_util.hpp"

namespace trust {

/// Реализации типов модуля `<exception>` для юнит-тестов без загрузчика stdlib.
/// В реальной сборке — stdlib/core/stdcpp/exception.src (`exception = %std::exception`).
inline void seedExceptionRuntimeImpl(Context& ctx) {
    const auto defineOnce = [&ctx](std::string_view name, std::string_view cpp, std::string_view inc) {
        if (!test::builtinImplemented(ctx.readTypes(), ctx.target(), name)) {
            test::defineBuiltinImpl(ctx.readTypes(), ctx.target(), name, std::string(cpp), {std::string(inc)}, {});
        }
    };
    defineOnce("std::exception", "std::exception", "#include <exception>");
}

} // namespace trust
#endif // BUILTIN_EXCEPTION_IMPL_TEST_UTIL_HPP
