// test/unit/ast/contract_term_test.cpp
// Нейтральный словарь контрактных терминов: один X-macro список -> enum/имя/арность/разбор.
#include "ast/nodes/contract_term.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <string_view>

namespace trust {
namespace {

TEST(ContractTermTest, NameRoundTripForEveryTerm) {
    for (std::size_t i = 0; i < kContractTermCount; ++i) {
        const ContractTermKind kind = static_cast<ContractTermKind>(i);
        const std::string_view name = contractTermName(kind);
        EXPECT_FALSE(name.empty());
        const std::optional<ContractTermKind> parsed = parseContractTerm(name);
        ASSERT_TRUE(parsed.has_value()) << name;
        EXPECT_EQ(*parsed, kind);
    }
}

TEST(ContractTermTest, KnownArities) {
    EXPECT_EQ(contractTermArity(ContractTermKind::Result), 0);
    EXPECT_EQ(contractTermArity(ContractTermKind::Old), 1);
    EXPECT_EQ(contractTermArity(ContractTermKind::Unroll), 1);
    EXPECT_EQ(contractTermArity(ContractTermKind::Forall), 2);
    EXPECT_EQ(contractTermArity(ContractTermKind::Exists), 2);
    EXPECT_EQ(contractTermArity(ContractTermKind::kUnknown), -1);
}

TEST(ContractTermTest, UnknownMarkerIsAbsentNotFallback) {
    EXPECT_FALSE(parseContractTerm("nope").has_value());
    EXPECT_FALSE(parseContractTerm("").has_value());
    EXPECT_EQ(contractTermName(ContractTermKind::kUnknown), std::string_view{"unknown"});
}

} // namespace
} // namespace trust