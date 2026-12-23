#include "utils/strings.hpp"

#include <gtest/gtest.h>

#include <cstring>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust::utils {

TEST(StringsTest, Trim) {
    EXPECT_EQ(trim(""), "");
    EXPECT_EQ(trim("hello"), "hello");
    EXPECT_EQ(trim("  hello"), "hello");
    EXPECT_EQ(trim("hello  "), "hello");
    EXPECT_EQ(trim("  hello  "), "hello");
    EXPECT_EQ(trim("\t test\t "), "test");
    EXPECT_EQ(trim("   \t  "), "");
}

TEST(StringsTest, EscapeJson) {
    EXPECT_EQ(escapeJson(""), "");
    EXPECT_EQ(escapeJson("plain"), "plain");
    EXPECT_EQ(escapeJson("a\"b\\c"), "a\\\"b\\\\c");
    EXPECT_EQ(escapeJson("line1\nline2\r\t"), "line1\\nline2\\r\\t");
    EXPECT_EQ(escapeJson(std::string_view("\x01", 1)), "\\u0001");
}

TEST(StringsTest, IsNumber) {
    EXPECT_FALSE(isNumber(""));
    EXPECT_TRUE(isNumber("42"));
    EXPECT_TRUE(isNumber("-42"));
    EXPECT_TRUE(isNumber("0"));
    EXPECT_FALSE(isNumber("abc"));
    EXPECT_FALSE(isNumber("12a34"));
    EXPECT_FALSE(isNumber("-"));
}

TEST(StringsTest, Tokenize) {
    EXPECT_EQ(tokenize(""), std::vector<std::string_view>{});
    EXPECT_EQ(tokenize("hello"), std::vector<std::string_view>({"hello"}));
    EXPECT_EQ(tokenize("a b c"), std::vector<std::string_view>({"a", "b", "c"}));
    EXPECT_EQ(tokenize("  a b"), std::vector<std::string_view>({"a", "b"}));
    EXPECT_EQ(tokenize("a\tb\tc"), std::vector<std::string_view>({"a", "b", "c"}));
    EXPECT_EQ(tokenize("   "), std::vector<std::string_view>{});
    EXPECT_EQ(tokenize("  one  two  "), std::vector<std::string_view>({"one", "two"}));
}

TEST(StringsTest, ExtractName) {
    EXPECT_EQ(extractName("", 0), "");
    EXPECT_EQ(extractName("abc", 10), "");
    EXPECT_EQ(extractName("hello world", 0), "hello");
    EXPECT_EQ(extractName("hello", 0), "hello");
    EXPECT_EQ(extractName(" hello", 3), "hello");
    EXPECT_EQ(extractName("my_var", 2), "my_var");
    EXPECT_EQ(extractName("std::vector", 5), "std::vector");
    EXPECT_EQ(extractName("123 abc", 0), "");
    EXPECT_EQ(extractName("var42", 3), "var42");
    EXPECT_EQ(extractName("_", 0), "_");
}

TEST(StringsTest, ExtractNameUtf8) {
    // "привет" в UTF8 - 12 байт
    const char* s = "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82";
    EXPECT_EQ(extractName(s, 0), std::string_view(s, 12));
    EXPECT_EQ(extractName(s, 6), std::string_view(s, 12));
    EXPECT_EQ(extractName(s, 0), std::string_view(s, std::strlen(s)));
    EXPECT_EQ(extractName(s, 1), std::string_view(s, 12));
}

// ══════════════════════════════════════════════════════════════
//  Конвертация имени в C++ идентификатор и обратно
// ══════════════════════════════════════════════════════════════

TEST(NameToCppTest, AsciiIsIdentity) {
    // Безопасное ASCII-имя - тождественно: trust `hello` -> C++ `hello` (прозрачный ABI).
    EXPECT_EQ(nameToCpp("hello"), "hello");
    EXPECT_EQ(nameToCpp("foo_bar"), "foo_bar");
    EXPECT_EQ(nameToCpp("_private"), "_private");
}

TEST(NameToCppTest, Empty) {
    // Пустое имя → пустая строка (владеющая), не ломает конвертацию.
    EXPECT_EQ(nameToCpp(""), "");
}

TEST(NameToCppTest, CppQualified) {
    // Квалифицированное имя - namespace-путь, а не один экранированный сегмент.
    EXPECT_EQ(nameToCpp("std::vector"), "std::vector");
    EXPECT_EQ(nameToCpp("a::b::c"), "a::b::c");
}

TEST(NameToCppTest, KeywordEscaped) {
    // Ключевое слово C++ экранируется `u_`-hex-схемой (иначе генерируемый C++ не скомпилируется).
    EXPECT_EQ(nameToCpp("int"), "u_696e74");
    EXPECT_EQ(nameToCpp("class"), "u_636c617373");
    EXPECT_EQ(decodeIdent(nameToCpp("int")), "int");
}

TEST(NameToCppTest, UnicodeEscapedReversibly) {
    // Полностью русское имя транслитерируется с `ru_`-префиксом и ОБРАТИМО восстанавливается.
    const char* privet = "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"; // "привет"
    const std::string encoded = nameToCpp(privet);
    EXPECT_EQ(encoded, "ru_privet");
    EXPECT_EQ(decodeIdent(encoded), privet);
    // Смешанный идентификатор (кириллица + ASCII) - `u_`-hex-схема, обратимая.
    const std::string mixed = std::string("\xD0\xAE") + "A"; // "ЮA"
    const std::string mixedEnc = nameToCpp(mixed);
    EXPECT_TRUE(mixedEnc.starts_with(std::string(kUtfIdentMarker)));
    EXPECT_EQ(decodeIdent(mixedEnc), mixed);
}

TEST(NameToCppTest, RoundTrip) {
    // Кодек инъективен и обратим на произвольных именах (в т.ч. спецсимволы и маркер).
    for (const std::string_view name :
         {"f", "_tmp", "ns_x", "int", "operator", "\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "_u_x", "a$b", "with space"}) {
        EXPECT_EQ(decodeIdent(encodeIdent(name)), name) << "name: " << name;
    }
}

TEST(StripNativePrefixTest, SlicesLeadingPercent) {
    EXPECT_EQ(stripNativePrefix("%add"), "add");
    EXPECT_EQ(stripNativePrefix("%std::max"), "std::max");
    EXPECT_EQ(stripNativePrefix("x"), "x");
    EXPECT_EQ(stripNativePrefix(""), "");
    // Срезается только ВЕДУЩИЙ '%'.
    EXPECT_EQ(stripNativePrefix("%a%"), "a%");
}

// -- Вставки C++ (EmbedExpr): маркеры $/@ → nameToCpp --

TEST(EmbedCppTest, TransformsLocalAndQualified) {
    // Прозрачное имя: trust-локальная `$msg` -> `msg`, `@x` -> `x`.
    EXPECT_EQ(transformEmbedCpp("printf(\"%s\", $msg);"), "printf(\"%s\", msg);");
    EXPECT_EQ(transformEmbedCpp("return @x == 42;"), "return x == 42;");
    // @-квалификация с :: → namespace-путь C++.
    EXPECT_EQ(transformEmbedCpp("@std::vector"), "std::vector");
    EXPECT_EQ(transformEmbedCpp("@ns::x"), "ns::x");
    // Чистый C++-текст без маркеров остаётся без изменений.
    EXPECT_EQ(transformEmbedCpp("int x = 42;"), "int x = 42;");
    // Маркер не перед именем (в строке/после спецсимвола) - копируется как есть.
    EXPECT_EQ(transformEmbedCpp("printf(\"$%d\", x);"), "printf(\"$%d\", x);");
    // Юникодное trust-имя конвертируется в экранированную (обратимую) форму.
    EXPECT_EQ(decodeIdent(transformEmbedCpp("$привет")), "привет");
}

TEST(EmbedCppTest, ExtractsNames) {
    auto names = extractEmbedNames("a + $x + @y::z");
    ASSERT_EQ(names.size(), 2u);
    // $x - локальная переменная (маркер $ сохраняется: после нормализации локальная хранится с $).
    EXPECT_EQ(names[0], "$x");
    EXPECT_EQ(names[1], "y::z");
    // Маркеры не перед именами не извлекаются.
    EXPECT_TRUE(extractEmbedNames("printf(\"$%d\", x);").empty());
}

TEST(StringsTest, EscapeCppStringAllSpecial) {
    // Кавычка, backslash и все управляющие символами в C++-escape.
    EXPECT_EQ(escapeCppString("\""), "\\\"");
    EXPECT_EQ(escapeCppString("\\"), "\\\\");
    EXPECT_EQ(escapeCppString("\n"), "\\n");
    EXPECT_EQ(escapeCppString("\t"), "\\t");
    EXPECT_EQ(escapeCppString("\r"), "\\r");
    EXPECT_EQ(escapeCppString(std::string("\0", 1)), "\\000");
    EXPECT_EQ(escapeCppString("\a"), "\\a");
    EXPECT_EQ(escapeCppString("\b"), "\\b");
    EXPECT_EQ(escapeCppString("\f"), "\\f");
    EXPECT_EQ(escapeCppString("\v"), "\\v");
    EXPECT_EQ(escapeCppString("?"), "\\?");
    // Прочие управляющие (0x1B, 0x01) → octal-escape фиксированной ширины.
    EXPECT_EQ(escapeCppString(std::string("\x1B", 1)), "\\033");
    EXPECT_EQ(escapeCppString(std::string("\x01", 1)), "\\001");
    // UTF-8 / печатные - без изменений.
    EXPECT_EQ(escapeCppString("abc_123"), "abc_123");
}

TEST(StringsTest, UnescapeCppString) {

    EXPECT_EQ(unescapeCppString("\\\""), "\"");
    EXPECT_EQ(unescapeCppString("\\\\"), "\\");
    EXPECT_EQ(unescapeCppString("\\n"), "\n");
    EXPECT_EQ(unescapeCppString("\\t"), "\t");
    EXPECT_EQ(unescapeCppString("\\x1B"), "\x1B");
    // Неизвестная escape-последовательность сохраняется как символ.
    EXPECT_EQ(unescapeCppString("\\q"), "q");
    // Строка без escapes - без изменений.
    EXPECT_EQ(unescapeCppString("plain"), "plain");
}

TEST(StringsTest, EscapeCppStringDigitBoundary) {
    // Escape фиксированной octal-ширины не поглощает следующую цифру/hex-символ.
    const std::string nulDigit("\0"
                               "1",
                               2);
    EXPECT_EQ(escapeCppString(nulDigit), "\\0001");
    EXPECT_EQ(unescapeCppString(escapeCppString(nulDigit)), nulDigit);

    const std::string escA("\x1B"
                           "A",
                           2);
    EXPECT_EQ(escapeCppString(escA), "\\033A");
    EXPECT_EQ(unescapeCppString(escapeCppString(escA)), escA);
}

TEST(StringsTest, EscapeUnescapeRoundTrip) {
    const std::string src("a\"b\\c\nd\te\rf\0g\ah\bi\fj\vk?l\x1Bm", 25);
    EXPECT_EQ(unescapeCppString(escapeCppString(src)), src);
}

// -- Сокращение пути и префиксация строк (отладочный вывод) --

TEST(StringsTest, FileNameOfAndShortenedPath) {
    EXPECT_EQ(fileNameOf("a/b/c.src"), "c.src");
    EXPECT_EQ(fileNameOf("c.src"), "c.src");
    EXPECT_EQ(shortenedPath("test/lit/pipeline/debug.src"), ".../debug.src");
    EXPECT_EQ(shortenedPath("debug.src"), "debug.src");
}

TEST(StringsTest, PrefixEachLine) {
    EXPECT_EQ(prefixEachLine("scope: depth=2\n  [1] ModuleDecl", ".../f.src:7: "), ".../f.src:7: scope: depth=2\n.../f.src:7:   [1] ModuleDecl\n");
}

TEST(StringsTest, PrefixEachLineTrailingNewline) {
    EXPECT_EQ(prefixEachLine("one\n", "p: "), "p: one\n");
}

TEST(StringsTest, PrefixEachLineSingleLine) {
    EXPECT_EQ(prefixEachLine("msg", "p: "), "p: msg\n");
}

TEST(StringsTest, CppQualifiedNameForm) {
    // Форма spelling, который эмитится в C++ дословно (данные для линкера, [antipatterns.forbidden]).
    EXPECT_TRUE(isCppQualifiedName("f"));
    EXPECT_TRUE(isCppQualifiedName("_f2"));
    EXPECT_TRUE(isCppQualifiedName("ns::f"));
    EXPECT_TRUE(isCppQualifiedName("A::B::c"));
    EXPECT_TRUE(isCppQualifiedName("имя")); // не-ASCII идентификатор допустим

    EXPECT_FALSE(isCppQualifiedName(""));
    EXPECT_FALSE(isCppQualifiedName("::a"));
    EXPECT_FALSE(isCppQualifiedName("a::"));
    EXPECT_FALSE(isCppQualifiedName("1a"));
    EXPECT_FALSE(isCppQualifiedName("a b"));
    EXPECT_FALSE(isCppQualifiedName("a:b"));
    EXPECT_FALSE(isCppQualifiedName("f)"));
    EXPECT_FALSE(isCppQualifiedName("f);x("));
}

TEST(StringsTest, SigilCodec) {
    EXPECT_TRUE(isSigilChar('@'));
    EXPECT_TRUE(isSigilChar('$'));
    EXPECT_TRUE(isSigilChar('%'));
    EXPECT_TRUE(isSigilChar(':'));
    EXPECT_FALSE(isSigilChar('a'));

    EXPECT_EQ(stripLeadingSigil("@f"), "f");
    EXPECT_EQ(stripLeadingSigil("$f"), "f");
    EXPECT_EQ(stripLeadingSigil("%f"), "f");
    EXPECT_EQ(stripLeadingSigil(":f"), "f");
    EXPECT_EQ(stripLeadingSigil("f"), "f");
    EXPECT_EQ(stripLeadingSigil(""), "");
    EXPECT_EQ(stripLeadingSigil("@@f"), "@f");
}

TEST(StringsTest, NameBytePredicates) {
    EXPECT_TRUE(isIdentifierByte('_'));
    EXPECT_TRUE(isIdentifierByte('Z'));
    EXPECT_FALSE(isIdentifierByte('@'));

    EXPECT_TRUE(isMacroNameByte('@'));
    EXPECT_TRUE(isMacroNameByte('_'));
    EXPECT_FALSE(isMacroNameByte(':'));
    EXPECT_FALSE(isMacroNameByte('$'));

    EXPECT_TRUE(isQualifiedNameExtentByte(':'));
    EXPECT_TRUE(isQualifiedNameExtentByte('\\'));
    EXPECT_TRUE(isQualifiedNameExtentByte('%'));
    EXPECT_TRUE(isQualifiedNameExtentByte('$'));
    EXPECT_TRUE(isQualifiedNameExtentByte('@'));
    EXPECT_FALSE(isQualifiedNameExtentByte(' '));
}

TEST(StringsTest, HexEncode) {
    const std::uint8_t bytes[] = {0x00, 0x0f, 0xa5, 0xff};
    EXPECT_EQ(hexEncode(std::span<const std::uint8_t>(bytes, sizeof bytes)), "000fa5ff");
    EXPECT_EQ(hexEncode(std::string_view("\x01\x02", 2)), "0102");
    EXPECT_EQ(hexEncode(std::span<const std::uint8_t>()), "");
}

TEST(StringsTest, DecodeUtf8CodePoint) {
    const char* text = "A\xD0\x96"; // 'A' + U+0416 (Ж)
    const char* p = text;
    const char* end = text + 3;
    const auto first = decodeUtf8CodePoint(p, end);
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(*first, static_cast<char32_t>('A'));
    const auto second = decodeUtf8CodePoint(p, end);
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(*second, static_cast<char32_t>(0x0416));
    EXPECT_EQ(p, end);

    // Невалидный continuation-байт: p НЕ продвигается.
    const char* bad = "\xD0x";
    const char* bad_p = bad;
    EXPECT_FALSE(decodeUtf8CodePoint(bad_p, bad + 2).has_value());
    EXPECT_EQ(bad_p, bad);
}

TEST(StringsTest, DecodeUtf8AtSkipsInvalidByte) {
    const std::string_view text("\xFF"
                                "A",
                                2);
    std::size_t offset = 0;
    EXPECT_EQ(decodeUtf8At(text, offset), 0xFFFFFFFFu);
    EXPECT_EQ(offset, static_cast<std::size_t>(1));
    EXPECT_EQ(decodeUtf8At(text, offset), static_cast<uint32_t>('A'));
}

TEST(StringsTest, JsonQuote) {
    EXPECT_EQ(jsonQuote("plain"), "\"plain\"");
    EXPECT_EQ(jsonQuote("a<b"), "\"a\\u003cb\"");
    EXPECT_EQ(jsonQuote(std::string_view("\x01", 1)), "\"\\u0001\"");
    EXPECT_EQ(jsonQuote("line\n"), "\"line\\n\"");
}

TEST(StringsTest, IsCppReservedIdent) {
    EXPECT_TRUE(isCppReservedIdent("_Foo"));     // '_' + заглавная ([lex.name]/3.2-bis), любая область
    EXPECT_TRUE(isCppReservedIdent("foo__bar")); // '__' где угодно ([lex.name]/3.1)
    EXPECT_TRUE(isCppReservedIdent("__x"));
    EXPECT_FALSE(isCppReservedIdent("_foo")); // '_' + строчная — запрет только в глобальном ПИ
    EXPECT_FALSE(isCppReservedIdent("foo"));
    EXPECT_FALSE(isCppReservedIdent("_main_")); // системное trust-имя, но C++-допустимо
}

} // namespace trust::utils
