// test/unit/transpiler/cpp_name_test.cpp
// Единая точка C++-имени (`cppName`, emit_common.hpp): типы, функции, значения/статические
// члены, поля, операторы, нативные символы, entry. Квалифицированное имя разбирается здесь;
// `nameToCpp` получает только один сегмент.
#include "transpiler/emit/emit_common.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "utils/utils.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <sstream>

namespace trust {
namespace {

class EmitCppNameTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_prevErr = setErrs(&m_stream);
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }
    void TearDown() override { setErrs(m_prevErr); }

    std::ostream* m_prevErr = nullptr;
    std::ostringstream m_stream;
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST_F(EmitCppNameTest, QualifiedTypeFunctionAndValue) {
    const TypeReadModel& reg = m_ctx.readTypes();
    EXPECT_EQ(cppName(reg, "Point", CppEntityKind::kType), "Point");
    EXPECT_EQ(cppName(reg, "ns::Point", CppEntityKind::kType), "ns::Point");
    EXPECT_EQ(cppName(reg, "ns::sub::Point", CppEntityKind::kType), "ns::sub::Point");
    EXPECT_EQ(cppName(reg, "ns::f", CppEntityKind::kFunction), "ns::f");
    EXPECT_EQ(cppName(reg, "ns::x", CppEntityKind::kValue), "ns::x");
    EXPECT_EQ(cppName(reg, "ns::Class::field", CppEntityKind::kValue), "ns::Class::field");
    EXPECT_EQ(cppName(reg, "::f", CppEntityKind::kFunction), "f");
}

TEST_F(EmitCppNameTest, FieldNeverQualified) {
    EXPECT_EQ(cppName(m_ctx.readTypes(), "field", CppEntityKind::kField), "field");
}

TEST_F(EmitCppNameTest, EntryUsesRawName) {
    EXPECT_EQ(cppName(m_ctx.readTypes(), "mod_main_", CppEntityKind::kEntry), "mod_main_");
}

/// Extension-namespace (namespace повторяет имя типа в той же области) получает `$`; обычные
/// namespace и соседний `I_ns` не переименовываются (инъективность целевого кодека).
TEST_F(EmitCppNameTest, ExtensionNamespaceSuffixIsInjective) {
    const TypeId cls =
        m_types->registrar().declareRecord("I", Group::kClassDefs, /*isTemplate=*/false, MapperRange{}, /*hasTrust=*/false, exportedKey("", "I"));
    ASSERT_NE(cls, INVALID_TYPE_ID);
    const TypeReadModel& reg = m_ctx.readTypes();
    EXPECT_EQ(namespaceCppPath(reg, "I"), "I$");
    EXPECT_EQ(namespaceCppPath(reg, "I::sub"), "I$::sub");
    EXPECT_EQ(namespaceCppPath(reg, "I_ns"), "I_ns");
    EXPECT_EQ(cppName(reg, "I::add", CppEntityKind::kFunction), "I$::add");
}

/// Единственная точка маппинга namespace-сегментов: маркеры области (`::` в начале/конце) и
/// пустые сегменты отбрасываются, поэтому отдельного «нормализатора» пути в кодогене нет.
TEST_F(EmitCppNameTest, NamespacePathNormalizesAreaMarkers) {
    const TypeReadModel& reg = m_ctx.readTypes();
    EXPECT_EQ(namespaceCppPath(reg, "ns"), "ns");
    EXPECT_EQ(namespaceCppPath(reg, "::ns"), "ns");
    EXPECT_EQ(namespaceCppPath(reg, "ns::"), "ns");
    EXPECT_EQ(namespaceCppPath(reg, "::ns::sub::"), "ns::sub");
    EXPECT_EQ(namespaceCppPath(reg, "::"), "");
}

} // namespace
} // namespace trust
