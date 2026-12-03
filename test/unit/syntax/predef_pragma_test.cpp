// Тест полноты реализации предопределённых макросов и прагм.
//
// Единственный источник списков - x-macro TRUST_VALUE_MACROS / TRUST_CONTEXT_MACROS
// (predef_macro_x.hpp) и TRUST_PRAGMA_MACROS (pragma_macro_x.hpp). Из них генерируются enum,
// таблицы имён/описаний и раскрытие. Тест проверяет, что:
//   1) каждый значение-макрос действительно РАСКРЫВАЕТСЯ (не падает в «not implemented»);
//   2) каждый контекст-макрос штампуется транзитным маркером (не падает и не остаётся MACRO);
//   3) каждый предопределённый макрос присутствует в реестре (predefMacroNames);
//   4) каждая прагма присутствует в списке прагм (pragmaMacroNames) и распознаётся pragmaEval
//      (не выводит «Unknown pragma»).

#include "syntax/util/warning_push.h"
#include <gtest/gtest.h>
#include "syntax/util/warning_pop.h"

#include "syntax/predef_macro.hpp"
#include "syntax/macro/pragma_evaluator.hpp"
#include "syntax/term/term.h"
#include "session/context.hpp"

#include <algorithm>
#include <string>

using namespace trust;

namespace {

// Валидный диапазон в зарегистрированном in-memory исходнике (для макросов, требующих location).
MapperRange makeValidRange(trust::Context& ctx, MapperFile f) {
    return MapperRange(ctx.source().makeLoc(f, 1), ctx.source().makeLoc(f, 2));
}

} // namespace

TEST(PredefPragmaCompleteness, AllPredefMacrosImplemented) {
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);

    for (int i = 0; i < static_cast<int>(trust::syntax::PredefMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::PredefMacroId>(i);
        const std::string name = trust::syntax::predefMacroName(id);
        auto term = Term::Create(TermID::MACRO, name, makeValidRange(ctx, f), parser::token_type::MACRO);
        ctx.diag().clear();
        resolver.expandPredefMacro(term);
        EXPECT_NE(term->m_id, TermID::MACRO) << "predef macro not implemented: " << name;
    }
}

TEST(PredefPragmaCompleteness, AllContextMacrosStamped) {
    // Каждый контекст-макрос (информация анализатора) штампуется транзитным маркером
    // (MACRO_CONTEXT/NAMESPACE/NAME/MODULE) и не остаётся «сырым» MACRO и не даёт «not implemented».
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);

    for (int i = 0; i < static_cast<int>(trust::syntax::ContextMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::ContextMacroId>(i);
        const std::string name = trust::syntax::contextMacroName(id);
        // @_CHECK_AREA_(...) - особый контекст-макрос С АРГУМЕНТАМИ: он НЕ штампуется
        // транзитным маркером, а захватывается в GetNextToken (PragmaEvaluator::evalCheckArea)
        // и превращается в единый терм-маркер CheckAreaStmt. Голый @_CHECK_AREA_ (без скобок)
        // штамповать нечему - это ошибка разбора, а не значение/имя.
        // @_DEBUG_/@_DEBUG_SCOPE_ - аналогичные маркеры с аргументами: захватываются
        // в PragmaEvaluator::evalDebug и превращаются в узел DebugStmt.
        if (name == "@_CHECK_AREA_" || name == "@_DEBUG_" || name == "@_DEBUG_SCOPE_") {
            continue;
        }
        auto term = Term::Create(TermID::MACRO, name, makeValidRange(ctx, f), parser::token_type::MACRO);
        ctx.diag().clear();
        resolver.expandPredefMacro(term);
        EXPECT_NE(term->m_id, TermID::MACRO) << "context macro not stamped: " << name;
    }
}

TEST(PredefPragmaCompleteness, AllContextMacrosInRegistry) {
    const auto& names = trust::syntax::PredefMacroResolver::predefMacroNames();
    for (int i = 0; i < static_cast<int>(trust::syntax::ContextMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::ContextMacroId>(i);
        const std::string name = trust::syntax::contextMacroName(id);
        EXPECT_NE(std::find(names.begin(), names.end(), name), names.end()) << "context macro missing from registry: " << name;
    }
}

TEST(PredefPragmaCompleteness, AllPredefMacrosInRegistry) {
    const auto& names = trust::syntax::PredefMacroResolver::predefMacroNames();
    for (int i = 0; i < static_cast<int>(trust::syntax::PredefMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::PredefMacroId>(i);
        const std::string name = trust::syntax::predefMacroName(id);
        EXPECT_NE(std::find(names.begin(), names.end(), name), names.end()) << "predef macro missing from registry: " << name;
    }
}

TEST(PredefPragmaCompleteness, AllPragmasInRegistry) {
    const auto& names = trust::syntax::PredefMacroResolver::pragmaMacroNames();
    for (int i = 0; i < static_cast<int>(trust::syntax::PragmaMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::PragmaMacroId>(i);
        const std::string name = trust::syntax::pragmaMacroName(id);
        EXPECT_NE(std::find(names.begin(), names.end(), name), names.end()) << "pragma missing from pragmaMacroNames: " << name;
    }
}

TEST(PredefPragmaCompleteness, UnknownPredefMacroReportsDiagnostic) {
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);

    auto term = Term::Create(TermID::MACRO, "@_UNKNOWN_MACRO_", makeValidRange(ctx, f), parser::token_type::MACRO);
    ctx.diag().clear();
    resolver.expandPredefMacro(term);

    // Токен вида @__...__, но не определён - остаётся макросом и даёт диагностику «not implemented».
    EXPECT_EQ(term->m_id, TermID::MACRO);
    bool found = false;
    for (const auto& d : ctx.diag().diagnostics()) {
        if (d.message.find("not implemented") != std::string::npos) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found) << "expected 'not implemented' diagnostic for unknown predef macro";
}

TEST(PredefPragmaCompleteness, PragmaTokenInExpandPredefNoDiagnostic) {
    // Прагма (@_OPTION_ и т.п.) не является преdef-макросом: expandPredefMacro должен
    // оставить её без изменений и БЕЗ диагностики (её обрабатывает PragmaEvaluator).
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);

    auto term = Term::Create(TermID::MACRO, "@_OPTION_", makeValidRange(ctx, f), parser::token_type::MACRO);
    ctx.diag().clear();
    resolver.expandPredefMacro(term);

    EXPECT_EQ(term->m_id, TermID::MACRO);
    bool hasDiag = !ctx.diag().diagnostics().empty();
    EXPECT_FALSE(hasDiag) << "pragma token must not be flagged as unknown predef macro";
}

TEST(PredefPragmaCompleteness, UnknownPragmaReportsDiagnostic) {
    trust::Context ctx;
    trust::syntax::PredefMacroResolver resolver(ctx);
    trust::syntax::PragmaEvaluator evaluator(ctx, resolver);

    auto term = Term::Create(TermID::NAME, "@_UNKNOWN_PRAGMA_", {}, parser::token_type::NAME);
    SequenceType buffer;
    ctx.diag().clear();
    evaluator.pragmaEval(term, buffer);

    bool found = false;
    for (const auto& d : ctx.diag().diagnostics()) {
        if (d.message.find("Unknown pragma") != std::string::npos) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found) << "expected 'Unknown pragma' diagnostic for unknown pragma";
}

TEST(PredefPragmaCompleteness, UnsupportedPragmaInEmbedReportsDiagnostic) {
    // Прагмы, не транслируемые в C++ (@_PRAGMA_MESSAGE_, @_OPTION_), внутри {% %} - ошибка.
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);

    std::string text = "@_PRAGMA_MESSAGE_";
    ctx.diag().clear();
    resolver.expandEmbedPredefMacros(text, makeValidRange(ctx, f));

    bool found = false;
    for (const auto& d : ctx.diag().diagnostics()) {
        if (d.message.find("cannot be used inside") != std::string::npos) {
            found = true;
            break;
        }
    }
    EXPECT_TRUE(found) << "expected diagnostic for unsupported pragma inside {% %}";
}

TEST(PredefPragmaCompleteness, AllPragmasHandled) {
    trust::Context ctx;
    MapperFile f = ctx.source().addSource("test.src", "x := 1;");
    trust::syntax::PredefMacroResolver resolver(ctx);
    trust::syntax::PragmaEvaluator evaluator(ctx, resolver);

    for (int i = 0; i < static_cast<int>(trust::syntax::PragmaMacroId::Count); ++i) {
        const auto id = static_cast<trust::syntax::PragmaMacroId>(i);
        const std::string name = trust::syntax::pragmaMacroName(id);
        ctx.diag().clear();

        // Контекст-макросу @_MODULE_NAME_ нужен валидный диапазон (moduleName) - даём его всем.
        auto term = Term::Create(TermID::NAME, name, makeValidRange(ctx, f), parser::token_type::NAME);
        SequenceType buffer;
        evaluator.pragmaEval(term, buffer);

        bool unknown = false;
        for (const auto& d : ctx.diag().diagnostics()) {
            if (d.message.find("Unknown pragma") != std::string::npos) {
                unknown = true;
                break;
            }
        }
        EXPECT_FALSE(unknown) << "pragma not recognized by pragmaEval: " << name;
    }
}
