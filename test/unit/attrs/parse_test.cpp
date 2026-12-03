// test/unit/attrs/parse_test.cpp - тесты разбора атрибутов (@[...]) и битмаски AttrId.
#include "ast/nodes/attr_parser.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
#include "ast/token_base.hpp"
#include "session/context.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <string>

namespace trust {

class AttrParserTest : public ::testing::Test {
  protected:
    void SetUp() override {
        // Register a source file so we can build valid MapperRanges.
        m_file = m_ctx.source().addSource("attr_test.src", "test source");
        ASSERT_FALSE(m_file.isInvalid());
        m_range = MapperRange(m_file, 1, 4);
    }

    Context m_ctx;
    MapperFile m_file{};
    MapperRange m_range{};
};

TEST_F(AttrParserTest, ParseSimpleNameAttr) {
    auto result = parseAttr(m_ctx, m_range, "readonly");
    ASSERT_TRUE(result.has_value());

    // Should match built-in readonly (единый атрибут иммутабельности)
    const Attr& attr = m_ctx.attrs().get(*result);
    EXPECT_EQ(attr.m_name, "readonly");
}

TEST_F(AttrParserTest, ParseAttrWithoutParamsDefaultNullopt) {
    // parseAttr(ctx, range, name) - params defaults to nullopt
    auto result = parseAttr(m_ctx, m_range, "readonly");
    ASSERT_TRUE(result.has_value());

    const Attr& attr = m_ctx.attrs().get(*result);
    EXPECT_EQ(attr.m_name, "readonly");
}

TEST_F(AttrParserTest, ParseAttrWithStringParam) {
    // @[my_attr(42)] - the attribute must be registered first.
    AttrId reg = m_ctx.attrs().registerAttr("my_attr", {"42"}, m_range);
    ASSERT_FALSE(detail::is_builtin(reg));

    std::vector<std::string_view> params = {"42"};
    auto result = parseAttr(m_ctx, m_range, "my_attr", params);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, reg);

    const Attr& attr = m_ctx.attrs().get(*result);
    EXPECT_EQ(attr.m_name, "my_attr");
    ASSERT_TRUE(attr.has_params());
    EXPECT_EQ(attr.m_default_params.size(), 1u);
    EXPECT_EQ(attr.m_default_params[0], "42");
}

TEST_F(AttrParserTest, ParseAttrWithStringParamFromString) {
    // @[labeled("warning")] - the attribute must be registered first.
    AttrId reg = m_ctx.attrs().registerAttr("labeled", {"warning"}, m_range);
    ASSERT_FALSE(detail::is_builtin(reg));

    std::vector<std::string_view> params = {"warning"};
    auto result = parseAttr(m_ctx, m_range, "labeled", params);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, reg);
}

TEST_F(AttrParserTest, ParseLinkAttrWithArbitraryValue) {
    // @[link("m")] - имя нативной библиотеки; произвольное строковое значение.
    auto result = parseAttr(m_ctx, m_range, "link", std::vector<std::string_view>{"m"});
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(m_ctx.attrs().get(*result).m_name, attr::Link);

    auto z = parseAttr(m_ctx, m_range, "link", std::vector<std::string_view>{"z"});
    ASSERT_TRUE(z.has_value());

    // Без параметров (голый @[link]) атрибут резолвится (валидация выполняется только
    // при предоставлении параметров), но значения не несёт.
    auto none = parseAttr(m_ctx, m_range, "link");
    ASSERT_TRUE(none.has_value());
    // Неверная арность (2 параметра при зарегистрированной 1) - не совпадает → ошибка.
    auto two = parseAttr(m_ctx, m_range, "link", std::vector<std::string_view>{"a", "b"});
    EXPECT_FALSE(two.has_value());
}

TEST_F(AttrParserTest, AttrValueStorageOnNode) {
    // setAttrArgs/attr_args - хранение списка аргументов атрибута на узле.
    auto link_id = m_ctx.attrs().lookup(attr::Link);
    ASSERT_TRUE(link_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::FuncDecl);
    node->addAttr(link_id.value());
    EXPECT_EQ(node->attr_args(link_id.value()), nullptr);

    node->setAttrArgs(link_id.value(), {"m"});
    const std::vector<std::string>* v = node->attr_args(link_id.value());
    ASSERT_NE(v, nullptr);
    ASSERT_EQ(v->size(), 1u);
    EXPECT_EQ((*v)[0], "m");

    // Несколько аргументов.
    node->setAttrArgs(link_id.value(), {"a", "b"});
    ASSERT_EQ(node->attr_args(link_id.value())->size(), 2u);
    EXPECT_EQ((*node->attr_args(link_id.value()))[1], "b");

    // Перезапись.
    node->setAttrArgs(link_id.value(), {"z"});
    ASSERT_EQ(node->attr_args(link_id.value())->size(), 1u);
    EXPECT_EQ((*node->attr_args(link_id.value()))[0], "z");

    // Аргументы индексируются по индексу атрибута (биты маски игнорируются).
    AttrId bare = link_id.value() & detail::kAttrIndexMask;
    EXPECT_EQ(node->attr_args(bare), node->attr_args(link_id.value()));
}

TEST_F(AttrParserTest, ParseEmptyNameReturnsNullopt) {
    auto result = parseAttr(m_ctx, m_range, "");
    EXPECT_FALSE(result.has_value());
}

TEST_F(AttrParserTest, ParseUnknownAttrReturnsNulloptWithDiagnostic) {
    auto before = m_ctx.diag().errorCount();
    auto result = parseAttr(m_ctx, m_range, "definitely_unknown_attr");
    EXPECT_FALSE(result.has_value());
    EXPECT_GT(m_ctx.diag().errorCount(), before) << "unknown attribute must produce a diagnostic";
}

TEST_F(AttrParserTest, ParseTwiceWithSameNameReturnsSameId) {
    // Register dynamic(1) - the same name always maps to the same AttrId.
    AttrId reg = m_ctx.attrs().registerAttr("dynamic", {"1"}, m_range);

    std::vector<std::string_view> p1 = {"1"};
    std::vector<std::string_view> pBad = {"2"};

    auto r1 = parseAttr(m_ctx, m_range, "dynamic", p1);
    auto rBad = parseAttr(m_ctx, m_range, "dynamic", pBad);
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(*r1, reg);
    // Mismatched params must fail with a diagnostic.
    EXPECT_FALSE(rBad.has_value());
}

TEST_F(AttrParserTest, BuiltinAttrsHaveBuiltinBit) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());
    EXPECT_TRUE(detail::is_builtin(readonly_id.value())) << "built-in attribute must have the builtin bit set";
    EXPECT_FALSE(detail::is_manual(readonly_id.value())) << "registered attribute must not be manual by default";
}

TEST_F(AttrParserTest, UserDefinedAttrsDoNotHaveBuiltinBit) {
    AttrId reg = m_ctx.attrs().registerAttr("my_user_attr", {}, m_range);
    EXPECT_FALSE(detail::is_builtin(reg)) << "user-defined attribute must not have the builtin bit set";

    auto result = parseAttr(m_ctx, m_range, "my_user_attr");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, reg);
}

TEST_F(AttrParserTest, RegisterUserAttrHasNoBuiltinBit) {
    AttrId id = m_ctx.attrs().registerAttr("custom_attr", {}, m_range);
    EXPECT_FALSE(detail::is_builtin(id));
}

TEST_F(AttrParserTest, RegisterBuiltinAttrHasBuiltinBit) {
    AttrId id = m_ctx.attrs().registerBuiltinAttr("my_builtin_attr");
    EXPECT_TRUE(detail::is_builtin(id));
    EXPECT_FALSE(detail::is_manual(id));
}

TEST_F(AttrParserTest, UserDefinedAttrStoresRange) {
    AttrId id = m_ctx.attrs().registerAttr("custom_attr", {}, m_range);
    const Attr& attr = m_ctx.attrs().get(id);
    EXPECT_FALSE(attr.m_def_range.isInvalid());
    EXPECT_EQ(attr.m_def_range, m_range);
    EXPECT_FALSE(detail::is_builtin(id));
}

TEST_F(AttrParserTest, ParseAttrReturnsSameRangeAsRegistered) {
    AttrId reg = m_ctx.attrs().registerAttr("parsed_user_attr", {}, m_range);
    ASSERT_FALSE(detail::is_builtin(reg));
    const Attr& attr = m_ctx.attrs().get(reg);
    EXPECT_FALSE(attr.m_def_range.isInvalid());
    EXPECT_EQ(attr.m_def_range, m_range);
}

TEST_F(AttrParserTest, BuiltinAttrHasInvalidRange) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());
    const Attr& attr = m_ctx.attrs().get(*readonly_id);
    EXPECT_TRUE(attr.m_def_range.isInvalid());
    EXPECT_TRUE(detail::is_builtin(readonly_id.value()));
}

TEST_F(AttrParserTest, RegisterBuiltinAttrHasInvalidRange) {
    AttrId id = m_ctx.attrs().registerBuiltinAttr("my_builtin_attr");
    const Attr& attr = m_ctx.attrs().get(id);
    EXPECT_TRUE(attr.m_def_range.isInvalid());
    EXPECT_TRUE(detail::is_builtin(id));
}

TEST_F(AttrParserTest, AddAttrSetsManualBit) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(readonly_id.value());

    ASSERT_EQ(node->attrs().size(), 1u);
    EXPECT_TRUE(detail::is_manual(node->attrs()[0])) << "addAttr must set the manual bit automatically";
    // The base index must match the registered id
    EXPECT_EQ(node->attrs()[0] & detail::kAttrIndexMask, readonly_id.value() & detail::kAttrIndexMask);
}

TEST_F(AttrParserTest, AddAttrAutoDoesNotSetManualBit) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(readonly_id.value(), false);

    ASSERT_EQ(node->attrs().size(), 1u);
    EXPECT_FALSE(detail::is_manual(node->attrs()[0])) << "addAttr(id, false) must not set the manual bit";
}

TEST_F(AttrParserTest, PublicAttrIsManualMatchesStoredBit) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(readonly_id.value());
    node->addAttr(readonly_id.value(), /*manual=*/false);

    ASSERT_EQ(node->attrs().size(), 2u);
    EXPECT_TRUE(attrIsManual(node->attrs()[0])) << "source-level attribute keeps the manual bit";
    EXPECT_FALSE(attrIsManual(node->attrs()[1])) << "analysis-derived attribute must report automatic origin";
}

TEST_F(AttrParserTest, HasAttrMatchesByIndexIgnoringBits) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(readonly_id.value());

    // Query by the same index but with different flag bits must still match.
    AttrId bare = readonly_id.value() & detail::kAttrIndexMask;
    EXPECT_TRUE(node->has_attr(bare));
    EXPECT_TRUE(node->has_attr(detail::with_manual(bare)));
    EXPECT_TRUE(node->has_attr(detail::with_builtin(bare)));

    // Query by name resolves through the pool.
    EXPECT_TRUE(node->has_attr(m_ctx.attrs(), attr::ReadOnly));
    EXPECT_FALSE(node->has_attr(m_ctx.attrs(), "nonexistent_attr"));
}

TEST_F(AttrParserTest, RemoveAutoAttrDropsOnlyAutomaticVariant) {
    auto readonly_id = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(readonly_id.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(readonly_id.value());
    node->addAttr(readonly_id.value(), /*manual=*/false);
    ASSERT_EQ(node->attrs().size(), 2u);

    // removeAutoAttr снимает только автоматический вариант: ручной атрибут — код пользователя.
    node->removeAutoAttr(readonly_id.value());
    EXPECT_TRUE(node->has_attr(readonly_id.value())) << "manual attribute must survive automatic cleanup";
    ASSERT_EQ(node->attrs().size(), 1u);
    EXPECT_TRUE(attrIsManual(node->attrs()[0]));
}

TEST_F(AttrParserTest, AttrIdHelpers) {
    AttrId idx = 42;
    AttrId b = detail::with_builtin(idx);
    EXPECT_TRUE(detail::is_builtin(b));
    EXPECT_FALSE(detail::is_builtin(idx));

    AttrId m = detail::with_manual(idx);
    EXPECT_TRUE(detail::is_manual(m));
    EXPECT_FALSE(detail::is_manual(idx));

    // Clearing works too
    EXPECT_FALSE(detail::is_builtin(detail::with_builtin(b, false)));
    EXPECT_FALSE(detail::is_manual(detail::with_manual(m, false)));
}

TEST_F(AttrParserTest, AttrCapabilityHelpers) {
    AttrId idx = 7;
    EXPECT_FALSE(detail::is_analyzer_supported(idx));
    EXPECT_FALSE(detail::is_codegen_supported(idx));
    EXPECT_FALSE(detail::is_handled(idx));

    AttrId a = detail::with_analyzer(idx);
    EXPECT_TRUE(detail::is_analyzer_supported(a));
    EXPECT_FALSE(detail::is_codegen_supported(a));
    EXPECT_TRUE(detail::is_handled(a)) << "analyzer-only attribute must be handled";

    AttrId g = detail::with_codegen(idx);
    EXPECT_TRUE(detail::is_codegen_supported(g));
    EXPECT_FALSE(detail::is_analyzer_supported(g));
    EXPECT_TRUE(detail::is_handled(g));

    AttrId both = detail::with_analyzer(detail::with_codegen(idx));
    EXPECT_TRUE(detail::is_handled(both));

    // Clearing works
    EXPECT_FALSE(detail::is_analyzer_supported(detail::with_analyzer(a, false)));
    EXPECT_FALSE(detail::is_codegen_supported(detail::with_codegen(g, false)));

    // Capability bits must not disturb the index / manual bits.
    EXPECT_EQ(both & detail::kAttrIndexMask, idx);
    AttrId ma = detail::with_manual(a);
    EXPECT_TRUE(detail::is_manual(ma));
    EXPECT_TRUE(detail::is_analyzer_supported(ma));
    EXPECT_TRUE(detail::is_handled(ma));
}

TEST_F(AttrParserTest, RegisterAttrWithCapabilityFlags) {
    AttrId both = m_ctx.attrs().registerBuiltinAttr("cap_both", {}, /*analyzer=*/true, /*codegen=*/true);
    EXPECT_TRUE(detail::is_builtin(both));
    EXPECT_TRUE(detail::is_analyzer_supported(both));
    EXPECT_TRUE(detail::is_codegen_supported(both));
    EXPECT_TRUE(detail::is_handled(both));

    AttrId analyzer = m_ctx.attrs().registerBuiltinAttr("cap_analyzer", {}, /*analyzer=*/true, /*codegen=*/false);
    EXPECT_TRUE(detail::is_analyzer_supported(analyzer));
    EXPECT_FALSE(detail::is_codegen_supported(analyzer));
    EXPECT_TRUE(detail::is_handled(analyzer));

    AttrId codegen = m_ctx.attrs().registerBuiltinAttr("cap_codegen", {}, /*analyzer=*/false, /*codegen=*/true);
    EXPECT_FALSE(detail::is_analyzer_supported(codegen));
    EXPECT_TRUE(detail::is_codegen_supported(codegen));

    AttrId none = m_ctx.attrs().registerBuiltinAttr("cap_none", {});
    EXPECT_FALSE(detail::is_analyzer_supported(none));
    EXPECT_FALSE(detail::is_codegen_supported(none));
    EXPECT_FALSE(detail::is_handled(none)) << "attribute without any processing stage is unhandled";

    // User-defined attribute: not processed by the built-in stages -> unhandled by default.
    AttrId user = m_ctx.attrs().registerAttr("cap_user", {}, m_range);
    EXPECT_FALSE(detail::is_handled(user));
}

TEST_F(AttrParserTest, BuiltinHandlingFlags) {
    // readonly обрабатывается и анализатором, и кодогенератором.
    auto ro = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(ro.has_value());
    EXPECT_TRUE(detail::is_analyzer_supported(*ro));
    EXPECT_TRUE(detail::is_codegen_supported(*ro));
    EXPECT_TRUE(detail::is_handled(*ro));

    // format обрабатывается только анализатором.
    auto fmt = m_ctx.attrs().lookup(attr::Format);
    ASSERT_TRUE(fmt.has_value());
    EXPECT_TRUE(detail::is_analyzer_supported(*fmt));
    EXPECT_FALSE(detail::is_codegen_supported(*fmt));
    EXPECT_TRUE(detail::is_handled(*fmt));

    // func_const/func_pure: анализатор выводит/проверяет эффекты тела, кодоген эмитит квалификаторы.
    for (std::string_view name : {std::string_view(attr::FuncConst), std::string_view(attr::FuncPure)}) {
        auto id = m_ctx.attrs().lookup(name);
        ASSERT_TRUE(id.has_value()) << name;
        EXPECT_TRUE(detail::is_analyzer_supported(*id)) << name;
        EXPECT_TRUE(detail::is_codegen_supported(*id)) << name;
        EXPECT_TRUE(detail::is_handled(*id)) << name;
    }

    // pure пока не обрабатывается ни одной стадией -> необработан.
    auto pure = m_ctx.attrs().lookup(attr::Pure);
    ASSERT_TRUE(pure.has_value());
    EXPECT_FALSE(detail::is_handled(*pure));
}

TEST_F(AttrParserTest, PinAndLifetimeRegistered) {
    // pin: без параметров; обрабатывается анализатором (pin-механика - отдельная ветка).
    auto pin = m_ctx.attrs().lookup(attr::Pin);
    ASSERT_TRUE(pin.has_value());
    EXPECT_TRUE(detail::is_builtin(*pin));
    EXPECT_TRUE(detail::is_analyzer_supported(*pin));
    EXPECT_FALSE(detail::is_codegen_supported(*pin));
    EXPECT_TRUE(detail::is_handled(*pin));

    // lifetime: 1..2 аргумента (area[, name]); обрабатывается анализатором.
    auto lt = m_ctx.attrs().lookup(attr::Lifetime);
    ASSERT_TRUE(lt.has_value());
    EXPECT_TRUE(detail::is_builtin(*lt));
    EXPECT_TRUE(detail::is_analyzer_supported(*lt));
    EXPECT_TRUE(detail::is_handled(*lt));
    const Attr& attr = m_ctx.attrs().get(*lt);
    EXPECT_EQ(attr.m_default_params.size(), 2u);
    EXPECT_TRUE(attr.matches_params({"self"}));
    EXPECT_TRUE(attr.matches_params({"param", "x"}));
    EXPECT_FALSE(attr.matches_params({}));
    EXPECT_FALSE(attr.matches_params({"a", "b", "c"}));
}

TEST_F(AttrParserTest, AddAttrKeepsCapabilityFlags) {
    auto ro = m_ctx.attrs().lookup(attr::ReadOnly);
    ASSERT_TRUE(ro.has_value());

    auto node = std::make_shared<AstNodeAttr>(ParserToken::Kind::SemicolonStmt);
    node->addAttr(*ro); // manual=true по умолчанию
    ASSERT_EQ(node->attrs().size(), 1u);
    // addAttr выставляет ручной бит, но НЕ должен затирать capability-флаги атрибута.
    EXPECT_TRUE(detail::is_manual(node->attrs()[0]));
    EXPECT_TRUE(detail::is_analyzer_supported(node->attrs()[0]));
    EXPECT_TRUE(detail::is_codegen_supported(node->attrs()[0]));
    EXPECT_TRUE(detail::is_handled(node->attrs()[0]));
}

TEST_F(AttrParserTest, CoroutineRegistered) {
    // @coroutine - маркер корутинной функции. Маркер корутины в TrustLang - именно атрибут
    // (а не наличие `co_*`-операции): анализатор проверяет допустимость await/yield, а кодоген
    // выбирает co_return вместо return. Поэтому атрибут поддерживают ОБА потребителя.
    auto cor = m_ctx.attrs().lookup(attr::Coroutine);
    ASSERT_TRUE(cor.has_value());
    EXPECT_TRUE(detail::is_builtin(*cor));
    EXPECT_TRUE(detail::is_analyzer_supported(*cor));
    EXPECT_TRUE(detail::is_codegen_supported(*cor));
    EXPECT_TRUE(detail::is_handled(*cor));

    // Разбор @[coroutine] резолвится в зарегистрированный атрибут (не unknown).
    auto parsed = parseAttr(m_ctx, m_range, attr::Coroutine);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(*parsed, *cor);
}

TEST_F(AttrParserTest, StandardAndGnuAttributesRegistered) {
    // ISO-атрибуты и GNU-набор обрабатываются анализатором И кодогеном (иначе -Wunhandled-attr).
    for (std::string_view name :
         {std::string_view(attr::NoDiscard), std::string_view(attr::Deprecated), std::string_view(attr::MaybeUnused), std::string_view(attr::NoUniqueAddress),
          std::string_view(attr::Likely), std::string_view(attr::Unlikely), std::string_view(attr::AlwaysInline), std::string_view(attr::NoInline),
          std::string_view(attr::Flatten), std::string_view(attr::Used), std::string_view(attr::Unused), std::string_view(attr::Packed)}) {
        const auto id = m_ctx.attrs().lookup(name);
        ASSERT_TRUE(id.has_value()) << name;
        EXPECT_TRUE(detail::is_analyzer_supported(*id)) << name;
        EXPECT_TRUE(detail::is_codegen_supported(*id)) << name;
        EXPECT_TRUE(detail::is_handled(*id)) << name;
        EXPECT_TRUE(parseAttr(m_ctx, m_range, name).has_value()) << name;
    }
    // Атрибуты с обязательным строковым/числовым аргументом принимают ОДИН аргумент.
    for (std::string_view name : {std::string_view(attr::Visibility), std::string_view(attr::Aligned), std::string_view(attr::Section)}) {
        const auto id = m_ctx.attrs().lookup(name);
        ASSERT_TRUE(id.has_value()) << name;
        EXPECT_TRUE(detail::is_codegen_supported(*id)) << name;
        EXPECT_TRUE(parseAttr(m_ctx, m_range, name, std::vector<std::string_view>{"x"}).has_value()) << name;
        EXPECT_FALSE(parseAttr(m_ctx, m_range, name, std::vector<std::string_view>{"a", "b"}).has_value()) << name;
    }
    // hot/cold теперь эмитятся как [[gnu::hot]]/[[gnu::cold]] — codegen-флаг обязателен.
    for (std::string_view name : {std::string_view(attr::Hot), std::string_view(attr::Cold)}) {
        const auto id = m_ctx.attrs().lookup(name);
        ASSERT_TRUE(id.has_value()) << name;
        EXPECT_TRUE(detail::is_codegen_supported(*id)) << name;
    }
}

} // namespace trust