#include "llvmgen/llvmgen.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace trust {
namespace {

TEST(LlvmgenMangleTest, ManglesRuntimePrintSymbolLikeClang) {
    const std::optional<std::string> mangled = llvmgen::mangleFunction("namespace trust { void _llvm_print_cstr(const char* text); }", "_llvm_print_cstr", "");
    ASSERT_TRUE(mangled.has_value());
    EXPECT_EQ(*mangled, "_ZN5trust16_llvm_print_cstrEPKc");
}

TEST(LlvmgenMangleTest, MissingFunctionReturnsNullopt) {
    const std::optional<std::string> mangled = llvmgen::mangleFunction("namespace trust { void _llvm_print_cstr(const char* text); }", "_other_symbol", "");
    EXPECT_FALSE(mangled.has_value());
}

} // namespace
} // namespace trust
