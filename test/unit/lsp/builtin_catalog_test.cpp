// -----------------------------------------------------------------------
// Unit tests for BuiltinCatalog - проекции встроенных имён (типы/члены/predef) и кэш DSL-имён
// -----------------------------------------------------------------------

#include "lsp/catalog/builtin_catalog.h"

#include "pipeline/dsl/dsl.hpp"
#include "session/context.hpp"
#include "syntax/macro.h"
#include "syntax/parser.h"
#include "syntax/predef_macro.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using trust::BuiltinCatalog;
using trust::Context;
using trust::Macro;
using trust::Parser;

namespace {

class BuiltinCatalogTest : public ::testing::Test {
  protected:
    const BuiltinCatalog& cat = BuiltinCatalog::instance();

    /// Члены встроенного типа как map (как их видит автодополнение).
    static std::map<std::string, bool> membersByName(const std::string& typeName) {
        std::map<std::string, bool> members;
        for (const std::pair<std::string, bool>& member : BuiltinCatalog::instance().membersOf(typeName)) {
            members[member.first] = member.second;
        }
        return members;
    }
};

// Встроенные типы присутствуют в каталоге (общее иммутабельное ядро).
TEST_F(BuiltinCatalogTest, ContainsBuiltinTypes) {
    const std::vector<std::string> names = BuiltinCatalog::instance().typeNames();
    ASSERT_FALSE(names.empty());
    for (const char* name : {"Int32", "std::string", "Bool", "Dict", "Rational", "BigInteger"}) {
        EXPECT_TRUE(BuiltinCatalog::instance().isBuiltinTypeName(name)) << "missing builtin type: " << name;
        EXPECT_NE(std::find(names.begin(), names.end(), name), names.end()) << "missing builtin type: " << name;
    }
}

// Встроенный тип несёт свои методы (методы функции - true, %-префикс у нативных).
TEST_F(BuiltinCatalogTest, StringHasMethods) {
    const std::map<std::string, bool> methods = membersByName("std::string");
    for (const char* m : {"c_str", "size", "length", "empty", "data"}) {
        EXPECT_TRUE(methods.count(m) != 0) << "missing std::string method: " << m;
        EXPECT_TRUE(methods.at(m)) << "expected function method: " << m;
    }
}

TEST_F(BuiltinCatalogTest, AllStringFamiliesHaveLengthAsSecondName) {
    // `length` — второе имя `size` у всех строковых семейств (`.src`-реализация).
    for (const char* type : {"std::u8string", "std::u16string", "std::u32string", "std::wstring"}) {
        const std::map<std::string, bool> methods = membersByName(type);
        EXPECT_TRUE(methods.count("length") != 0) << type;
        EXPECT_TRUE(methods.count("size") != 0) << type;
    }
    // У TChar-строки нет не-C++ имени-обёртки в каталоге (адресуется только `std::basic_string<TChar>`).
    EXPECT_FALSE(BuiltinCatalog::instance().isBuiltinTypeName("std::basic_string_tchar")); // regress: old seed name removed
}

// Члены нативных методов из `.src` попадают в список имён для LSP: каталог `Range`
// содержит trust-имена методов, включая второе имя `length`, и обычные методы.
TEST_F(BuiltinCatalogTest, RangeHasMethodsWithSecondName) {
    const std::map<std::string, bool> methods = membersByName("Range");
    ASSERT_FALSE(methods.empty()) << "Range must be in the builtin catalog";
    // Обычные и нативные методы + `length` (второе имя `count`).
    for (const char* m : {"count", "size", "length", "empty", "at", "start", "contains", "toVector", "toDict"}) {
        EXPECT_TRUE(methods.count(m) != 0) << "missing Range method: " << m;
        EXPECT_TRUE(methods.at(m)) << "expected function method: " << m;
    }
}

// Каталог определяется встроенным ядром: неизвестное имя не является встроенным и членов не имеет.
TEST_F(BuiltinCatalogTest, UnknownTypeIsNotBuiltin) {
    EXPECT_FALSE(BuiltinCatalog::instance().isBuiltinTypeName("NoSuchType"));
    EXPECT_TRUE(BuiltinCatalog::instance().membersOf("NoSuchType").empty());
}

// Предопределённые макросы парсера доступны из каталога.
TEST_F(BuiltinCatalogTest, HasPredefMacros) {
    const std::vector<std::string> predef = BuiltinCatalog::predefMacros();
    ASSERT_FALSE(predef.empty());
    EXPECT_NE(std::find(predef.begin(), predef.end(), "@_FILE_"), predef.end());
}

// Документирующие комментарии предопределённых @__...__ макросов — в хранилище прогона
// (ключ = первый терм без '@': _FILE_, _LINE_, ...).
TEST_F(BuiltinCatalogTest, HasPredefMacroDocs) {
    Context ctx(".");
    const trust::syntax::PredefMacroResolver resolver(ctx);
    const auto& docs = ctx.macroDocs();
    ASSERT_FALSE(docs.empty());
    for (const char* name : {"_FILE_", "_LINE_", "_COUNTER_", "_TRUST_VERSION_MAJOR_"}) {
        auto it = docs.find(name);
        EXPECT_TRUE(it != docs.end() && !it->second.empty()) << "missing predef macro doc: " << name;
    }
}

// Прагма-макросы (@_OPTION_*, @_HYGIENIC_, @_PRAGMA_*) НЕ входят в реестр предопределённых
// макросов (PredefMacroResolver::pragmaMacroNames), но должны давать hover-справку (доки в
// macroDocs()) и появляться в автодополнении (predefMacros()).
// Доки прагма-макросов сидируются в ветках PragmaEvaluator::pragmaEval (Context::addMacroDoc) -
// при ИСПОЛЬЗОВАНИИ прагмы (addMacroDoc стоит в начале каждой ветки, до проверки аргументов).
// Поэтому прогоняем каждую ветку отдельным Parser (try/catch - часть прагм даёт
// диагностики/исключения по аргументам).
TEST_F(BuiltinCatalogTest, HasPragmaMacroDocs) {
    const char* kPragmas[] = {
        "@_OPTION_PUSH_;",
        "@_OPTION_POP_;",
        "@_OPTION_(\"Wno-foo\",\"ignore\");",
        "@_OPTION_TRUE_(\"Wno-foo\" 1);", // старая форма без запятой
        "@_OPTION_FALSE_(\"Wno-foo\");",
        "@_OPTION_IIF_(\"Wno-foo\" 1 2);",
        "@_HYGIENIC_(x);",
        "@_PRAGMA_MESSAGE_(\"a\");",
        "@_PRAGMA_WARNING_(\"a\");",
        "@_PRAGMA_ERROR_(\"a\");",
        "@_PRAGMA_EXPECTED_(\"foo\");",
        "@_PRAGMA_DOC_(\"@_LINE_\",\"d\");",
    };
    std::set<std::string> documented;
    for (const char* src : kPragmas) {
        trust::Context ctx(".");
        trust::StringInternerScope stringsScope(ctx.strings());
        auto macro = std::make_shared<Macro>(ctx);
        ctx.setMacro(macro);
        Parser p(ctx);
        try {
            p.ParseText(src, "@t");
        } catch (const trust::ParserError&) {
            // Диагностика по аргументам прагмы не должна мешать сидированию дока.
        }
        for (const auto& [key, doc] : ctx.macroDocs()) {
            if (!doc.empty()) {
                documented.insert(key);
            }
        }
    }
    const std::vector<std::string> predef = BuiltinCatalog::predefMacros();
    for (const char* name : {"_OPTION_", "_OPTION_PUSH_", "_OPTION_POP_", "_OPTION_TRUE_", "_OPTION_FALSE_", "_OPTION_IIF_", "_HYGIENIC_", "_PRAGMA_MESSAGE_",
                             "_PRAGMA_WARNING_", "_PRAGMA_ERROR_", "_PRAGMA_EXPECTED_", "_PRAGMA_DOC_"}) {
        EXPECT_TRUE(documented.count(name) != 0) << "missing pragma macro doc: " << name;
        EXPECT_NE(std::find(predef.begin(), predef.end(), std::string("@").append(name)), predef.end())
            << "pragma macro missing from completion names: @" << name;
    }
}

// Встроенные DSL-макросы загружены.
TEST_F(BuiltinCatalogTest, HasDslMacros) {
    EXPECT_FALSE(cat.dslMacros().empty());
    // Мнемоническая команда `macro` присутствует.
    EXPECT_NE(cat.dslMacros().find("macro"), cat.dslMacros().end());
}

// Документирующие комментарии DSL-макросов доступны для подсказки в IDE: `macro`/`func`
// несут непустой док в хранилище прогона.
TEST_F(BuiltinCatalogTest, HasDslMacroDocs) {
    Context ctx(".");
    trust::loadDslMacros(ctx, trust::PipelineOpts{});
    const auto& docs = ctx.macroDocs();
    ASSERT_FALSE(docs.empty());
    for (const char* name : {"macro", "func"}) {
        auto it = docs.find(name);
        EXPECT_TRUE(it != docs.end() && !it->second.empty()) << "missing DSL macro doc: " << name;
    }
}

// Прагма @_PRAGMA_DOC_ переопределяет док СУЩЕСТВУЮЩЕГО макроса в хранилище доков прогона
// (ключ нормализуется - с '@' и без). Неизвестный макрос -> error, не записывается.
TEST_F(BuiltinCatalogTest, PragmaDocOverridesExistingAndErrorsUnknown) {
    trust::Context ctx(".");
    trust::StringInternerScope stringsScope(ctx.strings());
    auto macro = std::make_shared<Macro>(ctx);
    ctx.setMacro(macro);
    Parser p(ctx);
    // Существующий предdef-дефолт переопределяется (с '@' и без - ключ один).
    // Неизвестный макрос -> error. Оба в одном ParseText (см. заметку про повторный ParseText).
    ASSERT_NO_THROW(p.ParseText("@_PRAGMA_DOC_(\"@_LINE_\", \"Номер строки в текущем файле\"); @_PRAGMA_DOC_(\"no_such_macro\", \"текст\");", "@t"));
    const std::string_view* line = ctx.macroDoc("_LINE_");   // без '@'
    const std::string_view* line2 = ctx.macroDoc("@_LINE_"); // с '@' - тот же ключ
    ASSERT_TRUE(line != nullptr);
    ASSERT_TRUE(line2 != nullptr);
    EXPECT_EQ(line, line2);
    EXPECT_EQ("Номер строки в текущем файле", *line);
    // Неизвестный макрос: дока нет, диагностика error выдана.
    EXPECT_EQ(nullptr, ctx.macroDoc("no_such_macro"));
    EXPECT_GT(ctx.diag().errorCount(), 0);
}

} // namespace
