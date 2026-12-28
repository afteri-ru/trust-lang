// test/unit/runtime/type_info_test.cpp
// Регистрация runtime-дескрипторов: duplicate TypeId и duplicate canonical name — явные ошибки.
#include "trust/type_info.hpp"
#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

namespace trust {
namespace {

TEST(RuntimeTypeInfo, DuplicateTypeIdRejected) {
    static const RuntimeTypeInfo first{TypeId::fromRaw(0x00000123000000f1ULL), nullptr, nullptr, nullptr, 0, nullptr, 0};
    static const RuntimeTypeInfo duplicateId{TypeId::fromRaw(0x00000123000000f1ULL), nullptr, nullptr, nullptr, 0, nullptr, 0};
    registerRuntimeType(&first);
    EXPECT_THROW(registerRuntimeType(&duplicateId), std::runtime_error);
}

TEST(RuntimeTypeInfo, DuplicateNameRejected) {
    static const RuntimeTypeInfo first{TypeId::fromRaw(0x00000123000000f2ULL), "runtime_test::Dup", nullptr, nullptr, 0, nullptr, 0};
    static const RuntimeTypeInfo sameName{TypeId::fromRaw(0x00000123000000f3ULL), "runtime_test::Dup", nullptr, nullptr, 0, nullptr, 0};
    registerRuntimeType(&first);
    EXPECT_THROW(registerRuntimeType(&sameName), std::runtime_error);
}

// Строковые типы — std::basic_string<Elem, Traits, Alloc> (базис — строковый класс).
struct DerivedString : std::string {};
struct DerivedU8String : std::u8string {};
struct DerivedU16String : std::u16string {};
struct DerivedU32String : std::u32string {};
struct DerivedWString : std::wstring {};

// Строковые типы — точные C++-классы std::basic_string<Elem, Traits, Alloc>; TrustLang-обёрток нет.
TEST(RuntimeTypeInfo, AnyTypeMatchesExactStringFamilies) {
    EXPECT_TRUE(anyTypeMatches<std::string>(std::any(std::string("x"))));
    EXPECT_TRUE(anyTypeMatches<std::u8string>(std::any(std::u8string(u8"x"))));
    EXPECT_TRUE(anyTypeMatches<std::u16string>(std::any(std::u16string(u"x"))));
    EXPECT_TRUE(anyTypeMatches<std::u32string>(std::any(std::u32string(U"x"))));
    EXPECT_TRUE(anyTypeMatches<std::wstring>(std::any(std::wstring(L"x"))));
    EXPECT_FALSE(anyTypeMatches<std::u16string>(std::any(std::u8string(u8"x"))));
    EXPECT_FALSE(anyTypeMatches<std::string>(std::any(std::u8string(u8"x"))));
    // Производные классы-обёртки не являются строковыми типами модели (точное typeid-совпадение).
    EXPECT_FALSE(anyTypeMatches<DerivedString>(std::any(std::string("x"))));
}

} // namespace
} // namespace trust