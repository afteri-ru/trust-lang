// test/unit/runtime/type_info_test.cpp
// Регистрация runtime-дескрипторов: duplicate TypeId и duplicate canonical name — явные ошибки.
#include "trust/type_info.hpp"
#include <gtest/gtest.h>
#include <stdexcept>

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

} // namespace
} // namespace trust