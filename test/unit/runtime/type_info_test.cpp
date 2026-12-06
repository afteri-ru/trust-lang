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

// Производные строковые классы — как генерируемый trust::TString<Elem, Alloc> (базис — строковый класс).
struct DerivedString : std::string {};
struct DerivedU8String : std::u8string {};
struct DerivedU16String : std::u16string {};
struct DerivedU32String : std::u32string {};
struct DerivedWString : std::wstring {};

TEST(RuntimeTypeInfo, AnyTypeMatchesDerivedStringFamilies) {
    // Носитель обобщает строку до базового C++-типа, поэтому проверка по C++-типу производного
    // класса обязана сопоставляться с базой (иначе `~` на стёртом теге ложно false).
    EXPECT_TRUE(anyTypeMatches<DerivedString>(std::any(std::string("x"))));
    EXPECT_TRUE(anyTypeMatches<DerivedU8String>(std::any(std::u8string(u8"x"))));
    EXPECT_TRUE(anyTypeMatches<DerivedU16String>(std::any(std::u16string(u"x"))));
    EXPECT_TRUE(anyTypeMatches<DerivedU32String>(std::any(std::u32string(U"x"))));
    EXPECT_TRUE(anyTypeMatches<DerivedWString>(std::any(std::wstring(L"x"))));
    EXPECT_FALSE(anyTypeMatches<DerivedU16String>(std::any(std::u8string(u8"x"))));
    EXPECT_FALSE(anyTypeMatches<DerivedString>(std::any(std::u8string(u8"x"))));
}

} // namespace
} // namespace trust