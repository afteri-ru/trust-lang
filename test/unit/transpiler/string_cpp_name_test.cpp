// test/unit/transpiler/string_cpp_name_test.cpp
// C++-spelling семейств строк — проекция ЕДИНОГО перечня `TRUST_STRING_FAMILY_TABLE`
// (`runtime/trust/type_state.hpp`): фиксированные семейства → runtime-алиасы, 0 → параметр
// шаблона `Family`, TChar (код 6) → зависимая от провайдера элемента форма.

#include "transpiler/type/string_cpp_name.hpp"

#include "runtime/trust/type_state.hpp"

#include <gtest/gtest.h>
#include <stdexcept>
#include <string>

namespace trust {
namespace {

TEST(StringFamilyCppNameTest, FixedFamiliesRenderRuntimeAliases) {
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char", kStringFamilyChar), "trust::StrChar");
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char8_t", kStringFamilyChar8), "trust::StrChar8");
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char16_t", kStringFamilyChar16), "trust::StrChar16");
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char32_t", kStringFamilyChar32), "trust::StrChar32");
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "wchar_t", kStringFamilyWChar), "trust::StrWChar");
}

TEST(StringFamilyCppNameTest, TemplateAndProviderFamiliesUseTemplateArguments) {
    // Код 0 — сигнатура самого шаблона (элемент ещё типовой параметр): второй аргумент — `Family`.
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "Elem", 0), "trust::Str<Elem, Family>");
    // TChar (код 6) — проекцию C++-элемента задаёт provider-модуль программы.
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char16_t", kStringFamilyTChar), "trust::Str<char16_t, 6>");
    EXPECT_EQ(transpiler::stringFamilyCppName("trust::Str", "char32_t", kStringFamilyTChar), "trust::Str<char32_t, 6>");
}

TEST(StringFamilyCppNameTest, UnknownFamilyCodeIsRejected) {
    // Неизвестный код семейства — нарушение контракта представления, а не silent fallback в
    // шаблонную форму с числом: новая проекция обязана быть добавлена явно.
    EXPECT_THROW((void)transpiler::stringFamilyCppName("trust::Str", "char", 7), std::runtime_error);
}

} // namespace
} // namespace trust