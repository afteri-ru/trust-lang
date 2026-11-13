// test/unit/transpiler/cpp_name_test.cpp
// Единая точка C++-имени (`cppName`, emit_common.hpp): типы, функции, значения/статические
// члены, поля, операторы, нативные символы, entry. Квалифицированное имя разбирается здесь;
// `nameToCpp` получает только один сегмент.
#include "transpiler/emit/emit_common.hpp"
#include "target/target.hpp"
#include "types/call.hpp"
#include "gtest/gtest.h"

#include <string_view>

namespace trust {
namespace {

TEST(CppNameTest, QualifiedTypeFunctionAndValue) {
    EXPECT_EQ(cppName("Point", CppEntityKind::kType), "Point");
    EXPECT_EQ(cppName("ns::Point", CppEntityKind::kType), "ns::Point");
    EXPECT_EQ(cppName("ns::sub::Point", CppEntityKind::kType), "ns::sub::Point");
    EXPECT_EQ(cppName("ns::f", CppEntityKind::kFunction), "ns::f");
    EXPECT_EQ(cppName("ns::x", CppEntityKind::kValue), "ns::x");
    EXPECT_EQ(cppName("ns::Class::field", CppEntityKind::kValue), "ns::Class::field");
    EXPECT_EQ(cppName("::f", CppEntityKind::kFunction), "f");
}

TEST(CppNameTest, FieldNeverQualified) {
    EXPECT_EQ(cppName("field", CppEntityKind::kField), "field");
}

TEST(CppNameTest, EntryUsesRawName) {
    EXPECT_EQ(cppName("mod__main__", CppEntityKind::kEntry), "mod__main__");
}

/// C++-написание оператора — кодек контракта цели (R37): символ даёт языковый реестр операторов,
/// написание `operator<sym>` строит `target` (не `emit_common.hpp`).
TEST(CppNameTest, OperatorSpellingIsTargetCodec) {
    const std::string_view symbol = op::symbolOfFunction("__eq__");
    ASSERT_FALSE(symbol.empty());
    EXPECT_EQ(TargetContract::cppOperatorName(symbol), "operator==");
}

/// Единственная точка маппинга namespace-сегментов: маркеры области (`::` в начале/конце) и
/// пустые сегменты отбрасываются здесь, поэтому отдельного «нормализатора» пути в кодогене нет.
TEST(CppNameTest, NamespacePathNormalizesAreaMarkers) {
    EXPECT_EQ(utils::cppNamespacePath("ns"), "ns");
    EXPECT_EQ(utils::cppNamespacePath("::ns"), "ns");
    EXPECT_EQ(utils::cppNamespacePath("ns::"), "ns");
    EXPECT_EQ(utils::cppNamespacePath("::ns::sub::"), "ns::sub");
    EXPECT_EQ(utils::cppNamespacePath("::"), "");
}

} // namespace
} // namespace trust
