#ifndef PARSER_TEST_FIXTURE_HPP
#define PARSER_TEST_FIXTURE_HPP
// Shared ParserTest fixture for parser unit tests
// (parser_test.cpp, parser_stmt_test.cpp, parser_expr_test.cpp,
//  parser_decl_test.cpp, parser_trust_test.cpp).
#include "syntax/util/warning_push.h"
#include <gtest/gtest.h>
#include "syntax/util/warning_pop.h"

#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token_type.hpp"
#include "ast/term_to_ast.hpp"
#include "syntax/parser.h"
#include "syntax/term/term.h"
#include "trust/version.h"
#include "syntax/macro.h"
#include "session/context.hpp"
#include "module_loader/module_loader.hpp"
#include "utils/strings.hpp"

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using trust::MacroPtr;
using trust::ModuleLoader;
using trust::Parser;
using trust::TermID;
using trust::TermPtr;

namespace {
// Рекурсивный подсчёт DOCUMENT-термов в дереве Term (используется doc-тестами).
inline int countDocTerms(const trust::TermPtr& t) {
    if (!t) {
        return 0;
    }
    int n = (t->getTermID() == TermID::DOCUMENT) ? 1 : 0;
    for (const auto& c : t->m_sequence) {
        n += countDocTerms(c);
    }
    if (t->m_left) {
        n += countDocTerms(t->m_left);
    }
    if (t->m_right) {
        n += countDocTerms(t->m_right);
    }
    if (t->m_args) {
        for (const auto& [name, v] : *t->m_args) {
            (void)name, n += countDocTerms(v);
        }
    }
    return n;
}

// Рекурсивный подсчёт доков, привязанных грамматикой к термам-идентификаторам (m_docs).
inline int countDeclDocs(const trust::TermPtr& t) {
    if (!t) {
        return 0;
    }
    int n = static_cast<int>(t->m_docs.size());
    for (const auto& c : t->m_sequence) {
        n += countDeclDocs(c);
    }
    if (t->m_left) {
        n += countDeclDocs(t->m_left);
    }
    if (t->m_right) {
        n += countDeclDocs(t->m_right);
    }
    if (t->m_args) {
        for (const auto& [name, v] : *t->m_args) {
            (void)name, n += countDeclDocs(v);
        }
    }
    return n;
}
// Рекурсивный поиск term-узла по TermID и тексту (без лямбд в тестах).
inline const trust::Term* findTermWithText(const trust::TermPtr& t, TermID id, std::string_view text) {
    if (!t) {
        return nullptr;
    }
    if (t->getTermID() == id && t->getText() == text) {
        return t.get();
    }
    for (const auto& c : t->m_sequence) {
        if (const trust::Term* found = findTermWithText(c, id, text)) {
            return found;
        }
    }
    if (t->m_left) {
        if (const trust::Term* found = findTermWithText(t->m_left, id, text)) {
            return found;
        }
    }
    if (t->m_right) {
        if (const trust::Term* found = findTermWithText(t->m_right, id, text)) {
            return found;
        }
    }
    if (t->m_type) {
        if (const trust::Term* found = findTermWithText(t->m_type, id, text)) {
            return found;
        }
    }
    if (t->m_args) {
        for (const auto& [name, v] : *t->m_args) {
            (void)name;
            if (const trust::Term* found = findTermWithText(v, id, text)) {
                return found;
            }
        }
    }
    return nullptr;
}

inline int countTermsWithText(const trust::TermPtr& t, TermID id, std::string_view text) {
    if (!t) {
        return 0;
    }
    int n = (t->getTermID() == id && t->getText() == text) ? 1 : 0;
    for (const auto& c : t->m_sequence) {
        n += countTermsWithText(c, id, text);
    }
    if (t->m_left) {
        n += countTermsWithText(t->m_left, id, text);
    }
    if (t->m_right) {
        n += countTermsWithText(t->m_right, id, text);
    }
    if (t->m_type) {
        n += countTermsWithText(t->m_type, id, text);
    }
    if (t->m_args) {
        for (const auto& [name, v] : *t->m_args) {
            (void)name;
            n += countTermsWithText(v, id, text);
        }
    }
    return n;
}
} // namespace

class ParserTest : public ::testing::Test {
  protected:
    trust::Context m_ctx;
    std::unique_ptr<ModuleLoader> m_loader;
    std::vector<std::string> m_postlex;

    std::string m_output;

    void SetUp() {
        m_ctx.diag().clear();
        // Парсер обрабатывает import-модули через ctx.moduleResolver().
        m_loader = std::make_unique<ModuleLoader>(m_ctx);
        m_ctx.setModuleResolver(m_loader.get());
    }

    void TearDown() {}

    TermPtr Parse(std::string str, MacroPtr buffer = nullptr) {
        m_postlex.clear();
        if (buffer) {
            m_ctx.setMacro(buffer);
        }
        Parser p(m_ctx, &m_postlex);
        ast = p.ParseText(str);
        return ast;
    }

    int Count(TermID token_id) {
        int result = 0;
        for (int c = 0; c < ast->size(); c++) {
            if (ast->at(c).second->m_id == token_id) {
                result++;
            }
        }
        return result;
    }

    std::string LexOut() {
        std::string result;
        for (int i = 0; i < m_postlex.size(); i++) {
            if (!result.empty()) {
                result += " ";
            }
            result += m_postlex[i];
        }
        result = std::string(trust::utils::trim(result));
        return result;
    }

    TermPtr ast;
};

#endif // PARSER_TEST_FIXTURE_HPP
