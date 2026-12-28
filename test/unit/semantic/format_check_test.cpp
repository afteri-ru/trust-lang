// test/unit/semantic/format_check_test.cpp
// Юнит-тесты printf-формат проверки (semantic/format_check.hpp): парсер printf-спецификаторов
// и сверка ожидаемой категории аргумента с фактическим типом (атрибут @[format("printf", ...)@]).

#include "semantic/verify/format_check.hpp"
#include "target/type_cpp_facts.hpp"
#include "types/type_system.hpp"
#include "session/context.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace trust {
namespace {

TEST(FormatCheck, ParseDeclArgs) {
    using format_check::FormatDeclError;
    using format_check::FormatKind;
    // Пустые аргументы `@[format@]`: std::format, формат-строка — 1-й аргумент, значения со 2-го.
    {
        const format_check::FormatDeclParse parsed = format_check::parse_format_decl_args(nullptr);
        EXPECT_EQ(parsed.error, FormatDeclError::kNone);
        EXPECT_EQ(parsed.contract.kind, FormatKind::Format);
        EXPECT_EQ(parsed.contract.stringIdx, 1u);
        EXPECT_EQ(parsed.contract.firstToCheck, 2u);
    }
    // printf-архетип: формат-строка может быть ЛЮБЫМ аргументом (strIdx, firstToCheck — 1-based).
    {
        const std::vector<std::string> args{"printf", "2", "3"};
        const format_check::FormatDeclParse parsed = format_check::parse_format_decl_args(&args);
        EXPECT_EQ(parsed.error, FormatDeclError::kNone);
        EXPECT_EQ(parsed.contract.kind, FormatKind::Printf);
        EXPECT_EQ(parsed.contract.stringIdx, 2u);
        EXPECT_EQ(parsed.contract.firstToCheck, 3u);
    }
    // Только strIdx: firstToCheck по умолчанию — СЛЕДУЮЩИЙ за форматом аргумент (strIdx + 1).
    {
        const std::vector<std::string> args{"printf", "3"};
        const format_check::FormatDeclParse parsed = format_check::parse_format_decl_args(&args);
        EXPECT_EQ(parsed.error, FormatDeclError::kNone);
        EXPECT_EQ(parsed.contract.kind, FormatKind::Printf);
        EXPECT_EQ(parsed.contract.stringIdx, 3u);
        EXPECT_EQ(parsed.contract.firstToCheck, 4u);
    }
    // format-стиль: числовые индексы задают позицию формат-строки; дефолт firstToCheck = strIdx + 1.
    {
        const std::vector<std::string> args{"3"};
        const format_check::FormatDeclParse parsed = format_check::parse_format_decl_args(&args);
        EXPECT_EQ(parsed.error, FormatDeclError::kNone);
        EXPECT_EQ(parsed.contract.kind, FormatKind::Format);
        EXPECT_EQ(parsed.contract.stringIdx, 3u);
        EXPECT_EQ(parsed.contract.firstToCheck, 4u);
    }
    // Ошибки контракта объявления.
    const std::vector<std::string> unknown{"bogus"};
    const std::vector<std::string> notInteger{"printf", "x"};
    const std::vector<std::string> notPositive{"printf", "0"};
    const std::vector<std::string> tooMany{"printf", "1", "2", "3"};
    EXPECT_EQ(format_check::parse_format_decl_args(&unknown).error, FormatDeclError::kUnknownArgument);
    EXPECT_EQ(format_check::parse_format_decl_args(&notInteger).error, FormatDeclError::kNotInteger);
    EXPECT_EQ(format_check::parse_format_decl_args(&notPositive).error, FormatDeclError::kNotPositive);
    EXPECT_EQ(format_check::parse_format_decl_args(&tooMany).error, FormatDeclError::kTooManyArguments);
}

TEST(FormatCheck, ParseConversions) {
    std::vector<format_check::Conversion> convs;
    // %% - литерал (аргумент не потребляет); %d/%s/%f/%u/%x - конверсии в порядке аргументов.
    ASSERT_TRUE(format_check::parse_printf_format("x %d %s %% %f %u %x", convs));
    ASSERT_EQ(convs.size(), 5u);
    EXPECT_EQ(convs[0].conv, 'd');
    EXPECT_EQ(convs[0].expect, format_check::Expect::Integer);
    EXPECT_EQ(convs[1].conv, 's');
    EXPECT_EQ(convs[1].expect, format_check::Expect::StrChar);
    EXPECT_EQ(convs[2].conv, 'f');
    EXPECT_EQ(convs[2].expect, format_check::Expect::Float);
    EXPECT_EQ(convs[3].conv, 'u');
    EXPECT_EQ(convs[3].expect, format_check::Expect::Unsigned);
    EXPECT_EQ(convs[4].conv, 'x');
    EXPECT_EQ(convs[4].expect, format_check::Expect::Unsigned);
}

TEST(FormatCheck, ParseFlagsWidthPrecisionLength) {
    std::vector<format_check::Conversion> convs;
    // Флаги/ширина/точность/length-модификаторы не меняют категорию, но должны парситься;
    // `*` (ширина/точность) — отдельный целочисленный аргумент (Expect::Integer, conv='*').
    ASSERT_TRUE(format_check::parse_printf_format("%-5.2f %*d %ld %lld %s", convs));
    ASSERT_EQ(convs.size(), 6u);
    EXPECT_EQ(convs[0].expect, format_check::Expect::Float);
    EXPECT_EQ(convs[1].conv, '*');
    EXPECT_EQ(convs[1].expect, format_check::Expect::Integer);
    EXPECT_EQ(convs[2].conv, 'd');
    EXPECT_EQ(convs[2].expect, format_check::Expect::Integer);
    EXPECT_EQ(convs[3].expect, format_check::Expect::Integer);
    EXPECT_EQ(convs[4].expect, format_check::Expect::Integer);
    EXPECT_EQ(convs[5].expect, format_check::Expect::StrChar);
}

TEST(FormatCheck, ParseWideStringConversion) {
    std::vector<format_check::Conversion> convs;
    ASSERT_TRUE(format_check::parse_printf_format("%ls %s %hs", convs));
    ASSERT_EQ(convs.size(), 3u);
    EXPECT_EQ(convs[0].expect, format_check::Expect::StrWChar);
    EXPECT_EQ(convs[1].expect, format_check::Expect::StrChar);
    EXPECT_EQ(convs[2].expect, format_check::Expect::StrChar);
}

TEST(FormatCheck, ParseInvalid) {
    std::vector<format_check::Conversion> convs;
    EXPECT_FALSE(format_check::parse_printf_format("abc%", convs)); // незакрытый '%'
    EXPECT_FALSE(format_check::parse_printf_format("%q", convs));   // неизвестный конверсионный символ
}

TEST(FormatCheck, ExpectNameAndInvalidFaults) {
    using format_check::Expect;
    EXPECT_STREQ(formatExpectName(Expect::Integer), "integer");
    EXPECT_STREQ(formatExpectName(Expect::Unsigned), "unsigned integer");
    EXPECT_STREQ(formatExpectName(Expect::Float), "floating point");
    EXPECT_STREQ(formatExpectName(Expect::StrChar), "string");
    EXPECT_STREQ(formatExpectName(Expect::StrWChar), "wide string");
    EXPECT_STREQ(formatExpectName(Expect::Pointer), "pointer");
    EXPECT_THROW((void)formatExpectName(static_cast<Expect>(255)), std::runtime_error);
}

class FormatCheckTypeFixture : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TypeCppFacts m_typeFacts;
};

TEST_F(FormatCheckTypeFixture, ArgMatchesExpect) {
    TypeSystem& reg = *m_types;
    const TypeId int32 = reg.read().getType("Int32");
    const TypeId str = reg.read().getType("std::string");
    const TypeId wstr = reg.read().getType("std::wstring");
    const TypeId chr = reg.read().getType("Char");
    const TypeId wchr = reg.read().getType("WChar");
    const TypeId cstr = reg.interner().applyRefType(chr, RefType::kPtr, /*pointeeConst=*/true);
    const TypeId wcstr = reg.interner().applyRefType(wchr, RefType::kPtr, /*pointeeConst=*/true);
    const TypeId flt = reg.read().getType("Float64");
    ASSERT_NE(int32, INVALID_TYPE_ID);
    ASSERT_NE(str, INVALID_TYPE_ID);
    ASSERT_NE(wstr, INVALID_TYPE_ID);
    ASSERT_NE(chr, INVALID_TYPE_ID);
    ASSERT_NE(wchr, INVALID_TYPE_ID);
    ASSERT_NE(cstr, INVALID_TYPE_ID);
    ASSERT_NE(wcstr, INVALID_TYPE_ID);
    ASSERT_NE(flt, INVALID_TYPE_ID);

    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, int32, format_check::Expect::Integer));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, int32, format_check::Expect::StrChar));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, int32, format_check::Expect::Float));

    // %s ожидает C-строку (ptr<const Char>); std::string - только литерал.
    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, cstr, format_check::Expect::StrChar));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, str, format_check::Expect::StrChar));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, str, format_check::Expect::Integer));
    // %ls ожидает широкую C-строку (ptr<const WChar>); StrWChar (std::wstring) - только литерал.
    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, wcstr, format_check::Expect::StrWChar));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, wstr, format_check::Expect::StrWChar));
    // Указатели Char/WChar не взаимозаменяемы.
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, cstr, format_check::Expect::StrWChar));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, wcstr, format_check::Expect::StrChar));
    // Голый Char — не C-строка.
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, chr, format_check::Expect::StrChar));

    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, flt, format_check::Expect::Float));
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, flt, format_check::Expect::Integer));
}

TEST_F(FormatCheckTypeFixture, TCharWideStringRequiresWcharProjection) {
    TypeSystem& reg = *m_types;
    const TypeId tchar = reg.read().getType("TChar");
    const TypeId strTchar = reg.read().store().tcharStringType();
    const TypeId wchr = reg.read().getType("WChar");
    ASSERT_NE(tchar, INVALID_TYPE_ID);
    ASSERT_NE(strTchar, INVALID_TYPE_ID);
    ASSERT_NE(wchr, INVALID_TYPE_ID);
    const TypeId tcharPtr = reg.interner().applyRefType(tchar, RefType::kPtr, /*pointeeConst=*/true);
    const TypeId wcstr = reg.interner().applyRefType(wchr, RefType::kPtr, /*pointeeConst=*/true);
    ASSERT_NE(tcharPtr, INVALID_TYPE_ID);

    const TypeId key = reg.read().store().cppFactsKeyOf(reg.read().store().desugaredTypeId(tchar));
    // wchar_t-проекция: %ls совместим с ptr<const TChar>.
    m_typeFacts.set(key, CppTypeFacts{.cppName = "wchar_t"});
    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, tcharPtr, format_check::Expect::StrWChar));
    EXPECT_EQ(format_check::tcharCppElementOf(reg, m_typeFacts, tcharPtr).value_or(""), "wchar_t");
    EXPECT_EQ(format_check::tcharCppElementOf(reg, m_typeFacts, strTchar).value_or(""), "wchar_t");
    // u16/u32-проекция: %ls (wchar_t*) несовместим — ошибка семейства, не тихое понижение.
    m_typeFacts.set(key, CppTypeFacts{.cppName = "char16_t"});
    EXPECT_FALSE(format_check::arg_matches_expect(reg, m_typeFacts, tcharPtr, format_check::Expect::StrWChar));
    EXPECT_EQ(format_check::tcharCppElementOf(reg, m_typeFacts, tcharPtr).value_or(""), "char16_t");
    // Не-TChar типы проекцией TChar не считаются.
    EXPECT_FALSE(format_check::tcharCppElementOf(reg, m_typeFacts, wcstr).has_value());
    EXPECT_TRUE(format_check::arg_matches_expect(reg, m_typeFacts, wcstr, format_check::Expect::StrWChar));
}

TEST(FormatCheck, ParseFormatStringBasics) {
    const auto r = format_check::parse_format_string("ab{} {$name} {1:d} {{x}} {:>10.2f}");
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_EQ(r.placeholders.size(), 4u);
    EXPECT_TRUE(r.placeholders[0].autoIndexed);
    EXPECT_TRUE(r.placeholders[1].named);
    EXPECT_EQ(r.placeholders[1].name, "name");
    EXPECT_TRUE(r.placeholders[2].hasExplicitIndex);
    EXPECT_EQ(r.placeholders[2].explicitIndex, 1u);
    EXPECT_EQ(r.placeholders[2].type, format_check::FormatArgType::Integer);
    EXPECT_EQ(r.placeholders[3].spec, ">10.2f");
    EXPECT_EQ(r.placeholders[3].type, format_check::FormatArgType::Float);

    EXPECT_FALSE(format_check::parse_format_string("abc{").ok);
    EXPECT_FALSE(format_check::parse_format_string("abc}").ok);
    EXPECT_FALSE(format_check::parse_format_string("{:q}").ok);
    EXPECT_FALSE(format_check::parse_format_string("{:{}}").ok);
}

TEST(FormatCheck, RewriteFormatStringWithIndices) {
    const std::string fmt = "ab{$name}{}";
    const auto parsed = format_check::parse_format_string(fmt);
    ASSERT_TRUE(parsed.ok) << parsed.error;
    const auto rewritten = format_check::rewrite_format_string(fmt, parsed, {1, 0});
    EXPECT_EQ(rewritten, "ab{1}{0}");
}

TEST(FormatCheck, DetectFormatStyle) {
    const auto fmt = format_check::detect_format_style("ab{}{}");
    EXPECT_TRUE(fmt.hasFormat);
    EXPECT_FALSE(fmt.hasPrintf);
    const auto pf = format_check::detect_format_style("ab%d %s");
    EXPECT_FALSE(pf.hasFormat);
    EXPECT_TRUE(pf.hasPrintf);
    const auto both = format_check::detect_format_style("ab%db{}");
    EXPECT_TRUE(both.hasFormat);
    EXPECT_TRUE(both.hasPrintf);
    const auto escaped = format_check::detect_format_style("plain {{}} %%");
    EXPECT_FALSE(escaped.hasFormat);
    EXPECT_FALSE(escaped.hasPrintf);
}

TEST_F(FormatCheckTypeFixture, ArgMatchesFormatType) {
    TypeSystem& reg = *m_types;
    const TypeId int32 = reg.read().getType("Int32");
    const TypeId flt = reg.read().getType("Float64");
    const TypeId str = reg.read().getType("std::string");
    const TypeId chr = reg.read().getType("Char");
    using format_check::FormatArgType;
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, int32, FormatArgType::Any));
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, int32, FormatArgType::Integer));
    EXPECT_FALSE(format_check::arg_matches_format_type(reg, int32, FormatArgType::Float));
    EXPECT_FALSE(format_check::arg_matches_format_type(reg, int32, FormatArgType::String));
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, flt, FormatArgType::Float));
    EXPECT_FALSE(format_check::arg_matches_format_type(reg, flt, FormatArgType::Integer));
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, str, FormatArgType::String));
    EXPECT_FALSE(format_check::arg_matches_format_type(reg, str, FormatArgType::Integer));
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, chr, FormatArgType::Character));
    EXPECT_TRUE(format_check::arg_matches_format_type(reg, INVALID_TYPE_ID, FormatArgType::Integer));
}

} // namespace
} // namespace trust
