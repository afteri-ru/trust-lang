// ICE-канал (include/utils/ice.hpp): идентификация внутренней ошибки (id/место/условие/контекст)
// и политика «печать до завершения» — аналог GCC internal_error / LLVM report_fatal_error /
// rustc bug!/span_bug!.
#include "utils/ice.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <string>
#include <string_view>

namespace {

class TestContextProvider final : public trust::ice::ContextProvider {
  public:
    explicit TestContextProvider(std::string text)
    : m_text(std::move(text)) {}

    [[nodiscard]] std::string describe() const override { return m_text; }

  private:
    std::string m_text;
};

TEST(IceTest, FailPrintsIdentification) {
    try {
        trust::ice::fail(trust::ice::Kind::kInvariant, "type.alias.canonical_missing", "desc->canonicalType != INVALID_TYPE_ID", "canonical root is missing");
        FAIL() << "fail() must throw InternalCompilerError";
    } catch (const trust::ice::InternalCompilerError& error) {
        const std::string_view text(error.what());
        EXPECT_NE(text.find("internal compiler error [invariant: type.alias.canonical_missing]"), std::string_view::npos);
        EXPECT_NE(text.find("ice_test.cpp:"), std::string_view::npos);
        EXPECT_NE(text.find("check: desc->canonicalType != INVALID_TYPE_ID"), std::string_view::npos);
        EXPECT_NE(text.find("message: canonical root is missing"), std::string_view::npos);
        EXPECT_NE(text.find("backtrace:"), std::string_view::npos);
    }
}

TEST(IceTest, FailThrowsInternalCompilerError) {
    EXPECT_THROW(trust::ice::fail(trust::ice::Kind::kContract, "test.contract", "1 == 2", "contract violated"), trust::ice::InternalCompilerError);
}

TEST(IceTest, ScopedProviderIsReadAtFailureAndRestored) {
    TestContextProvider outer("outer-context");
    TestContextProvider inner("inner-context");
    {
        trust::ice::ScopedContextProvider outer_scope(&outer);
        try {
            trust::ice::fail(trust::ice::Kind::kContract, "test.outer", "false", {});
            FAIL() << "fail() must throw InternalCompilerError";
        } catch (const trust::ice::InternalCompilerError& error) {
            EXPECT_NE(std::string_view(error.what()).find("outer-context"), std::string_view::npos);
        }
        {
            trust::ice::ScopedContextProvider inner_scope(&inner);
            try {
                trust::ice::fail(trust::ice::Kind::kContract, "test.inner", "false", {});
                FAIL() << "fail() must throw InternalCompilerError";
            } catch (const trust::ice::InternalCompilerError& error) {
                EXPECT_NE(std::string_view(error.what()).find("inner-context"), std::string_view::npos);
            }
        }
        try {
            trust::ice::fail(trust::ice::Kind::kContract, "test.restored", "false", {});
            FAIL() << "fail() must throw InternalCompilerError";
        } catch (const trust::ice::InternalCompilerError& error) {
            EXPECT_NE(std::string_view(error.what()).find("outer-context"), std::string_view::npos);
        }
    }
    try {
        trust::ice::fail(trust::ice::Kind::kContract, "test.no-context", "false", {});
        FAIL() << "fail() must throw InternalCompilerError";
    } catch (const trust::ice::InternalCompilerError& error) {
        EXPECT_EQ(std::string_view(error.what()).find("compilation context"), std::string_view::npos);
    }
}

class PublishingContextProvider final : public trust::ice::ContextProvider {
  public:
    [[nodiscard]] std::string describe() const override { return "published-context"; }

    [[nodiscard]] bool publishIce(std::string_view text) const override {
        m_published_text.assign(text);
        return true;
    }

    mutable std::string m_published_text;
};

TEST(IceTest, PublishingProviderReceivesIceText) {
    PublishingContextProvider provider;
    trust::ice::ScopedContextProvider scope(&provider);
    try {
        trust::ice::fail(trust::ice::Kind::kUnreachable, "test.publish", "false", "published message");
        FAIL() << "fail() must throw InternalCompilerError";
    } catch (const trust::ice::InternalCompilerError& error) {
        EXPECT_TRUE(error.published());
        EXPECT_NE(provider.m_published_text.find("test.publish"), std::string::npos);
        EXPECT_NE(provider.m_published_text.find("published-context"), std::string::npos);
    }
}

class ThrowingContextProvider final : public trust::ice::ContextProvider {
  public:
    [[nodiscard]] std::string describe() const override {
        // Провайдер, который сам нарушает контракт: канал обязан не рекурсировать (иначе stack overflow).
        trust::ice::fail(trust::ice::Kind::kContract, "test.provider", "false", {});
    }
};

TEST(IceTest, ProviderFailureDoesNotRecurse) {
    ThrowingContextProvider provider;
    trust::ice::ScopedContextProvider scope(&provider);
    try {
        trust::ice::fail(trust::ice::Kind::kContract, "test.outer", "false", {});
        FAIL() << "fail() must throw InternalCompilerError";
    } catch (const trust::ice::InternalCompilerError& error) {
        EXPECT_NE(std::string_view(error.what()).find("context unavailable"), std::string_view::npos);
    }
}

// noexcept-зона: сообщение печатается ДО завершения (не теряется в std::terminate).
TEST(IceDeathTest, TerminatePrintsIdentificationAndExits) {
    EXPECT_EXIT(trust::ice::terminate(trust::ice::Kind::kInvariant, "test.terminate", "false", "noexcept invariant"), ::testing::ExitedWithCode(EXIT_FAILURE),
                "internal compiler error \\[invariant: test.terminate\\]");
}

} // namespace