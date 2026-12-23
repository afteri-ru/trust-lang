// test/unit/semantic/ref_kind_test.cpp
// Единая точка применения/проверки ЗАЯВЛЕННОГО вида ссылки (semantic/ref/ref_kind.hpp):
// applyDeclaredRefKind, resolveAccessPolicy/resolveImpl, checkQualifierApplicable, validateLifetimeArgs.

#include "semantic/ref/ref_kind.hpp"
#include "semantic/typer/ref_op_diag.hpp"

#include "utils/ice.hpp"
#include "attrs/attr_builtin.hpp"
#include "diag/diag.hpp"
#include "location/location.hpp"
#include "session/context.hpp"
#include "types/names.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_id.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <memory>
#include <string>
#include <vector>

namespace trust {
namespace {

class RefKindTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        m_ctx.diag().clear();
    }

    void TearDown() override { m_ctx.diag().clear(); }

    [[nodiscard]] TypeSystem& reg() { return *m_types; }
    [[nodiscard]] QualType int32() { return QualType::fromTypeId(reg().read().getType(type::Int32)); }
    [[nodiscard]] TypeId int32Id() { return reg().read().getType(type::Int32); }
    [[nodiscard]] TypeId accessMutexId() { return reg().read().getType(type::AccessMutex); }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    MapperRange range{};
};

TEST_F(RefKindTest, ApplyDeclaredRefKindWrapsValue) {
    const QualType wrapped = applyDeclaredRefKind(reg(), m_ctx, int32(), RefType::kShared, range, "x", "type", RefNameStyle::Mnemonic);
    EXPECT_EQ(typeRefOf(wrapped.getTypeId()), RefType::kShared);
    EXPECT_EQ(reg().read().store().getPointeeType(wrapped.getTypeId()), int32Id());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ApplyDeclaredRefKindSameKindIsNoOp) {
    const QualType shared = reg().interner().applyRefType(int32(), RefType::kShared);
    const QualType same = applyDeclaredRefKind(reg(), m_ctx, shared, RefType::kShared, range, "x", "type", RefNameStyle::Mnemonic);
    EXPECT_EQ(same.getTypeId(), shared.getTypeId());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ApplyDeclaredRefKindNestsOnReferenceWhenAllowed) {
    const QualType inner = reg().interner().applyRefType(int32(), RefType::kShared);
    const QualType outer = applyDeclaredRefKind(reg(), m_ctx, inner, RefType::kWeak, range, "x", "type", RefNameStyle::Mnemonic, INVALID_TYPE_ID,
                                                INVALID_TYPE_ID, false, /*nestOnRef=*/true);
    EXPECT_EQ(typeRefOf(outer.getTypeId()), RefType::kWeak);
    EXPECT_EQ(reg().read().store().getPointeeType(outer.getTypeId()), inner.getTypeId());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ApplyDeclaredRefKindMismatchDiagnosesAndKeepsBase) {
    const QualType shared = reg().interner().applyRefType(int32(), RefType::kShared);
    const QualType result = applyDeclaredRefKind(reg(), m_ctx, shared, RefType::kUnique, range, "x", "type", RefNameStyle::Mnemonic);
    EXPECT_EQ(result.getTypeId(), shared.getTypeId());
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, ApplyDeclaredRefKindRebuildsWithAccessPolicy) {
    const QualType shared = reg().interner().applyRefType(int32(), RefType::kShared);
    const QualType guarded = applyDeclaredRefKind(reg(), m_ctx, shared, RefType::kShared, range, "x", "type", RefNameStyle::Mnemonic, accessMutexId());
    EXPECT_NE(guarded.getTypeId(), shared.getTypeId());
    EXPECT_EQ(refAccessPolicyOf(reg().read().store(), guarded.getTypeId()), accessMutexId());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ResolveAccessPolicyAcceptsValidPolicy) {
    const std::vector<std::string> args{"shared", "AccessMutex"};
    EXPECT_EQ(resolveAccessPolicy(m_ctx, &args, RefType::kShared, range), accessMutexId());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ResolveAccessPolicyRejectsPolicyForUnique) {
    const std::vector<std::string> args{"unique", "AccessMutex"};
    EXPECT_EQ(resolveAccessPolicy(m_ctx, &args, RefType::kUnique, range), INVALID_TYPE_ID);
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, ResolveAccessPolicyRejectsUnknownPolicy) {
    const std::vector<std::string> args{"shared", "NoSuchPolicy"};
    EXPECT_EQ(resolveAccessPolicy(m_ctx, &args, RefType::kShared, range), INVALID_TYPE_ID);
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, ResolveAccessPolicyMissingArgumentIsSilent) {
    const std::vector<std::string> args{"shared"};
    EXPECT_EQ(resolveAccessPolicy(m_ctx, &args, RefType::kShared, range), INVALID_TYPE_ID);
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ResolveImplAcceptsRegisteredType) {
    const std::vector<std::string> args{"shared", "AccessMutex", "Int32"};
    EXPECT_EQ(resolveImpl(m_ctx, &args, RefType::kShared, accessMutexId(), range), int32Id());
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ResolveImplRequiresExplicitPolicy) {
    const std::vector<std::string> args{"shared", "AccessMutex", "Int32"};
    EXPECT_EQ(resolveImpl(m_ctx, &args, RefType::kShared, INVALID_TYPE_ID, range), INVALID_TYPE_ID);
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, ResolveImplRejectsKindWithoutSync) {
    const std::vector<std::string> args{"unique", "AccessMutex", "Int32"};
    EXPECT_EQ(resolveImpl(m_ctx, &args, RefType::kUnique, accessMutexId(), range), INVALID_TYPE_ID);
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, ResolveImplRejectsUnknownType) {
    const std::vector<std::string> args{"shared", "AccessMutex", "NoSuchImpl"};
    EXPECT_EQ(resolveImpl(m_ctx, &args, RefType::kShared, accessMutexId(), range), INVALID_TYPE_ID);
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    EXPECT_EQ(m_ctx.diag().diagnostics().back().severity, Severity::Error);
}

TEST_F(RefKindTest, CheckQualifierApplicableMatrix) {
    EXPECT_TRUE(checkQualifierApplicable(m_ctx, attr::Deleter, RefType::kUnique, range));
    EXPECT_TRUE(checkQualifierApplicable(m_ctx, attr::Deleter, RefType::kShared, range));
    EXPECT_TRUE(checkQualifierApplicable(m_ctx, attr::Pin, std::nullopt, range));
    for (const RefType kind : {RefType::kPtr, RefType::kRef, RefType::kRref}) {
        EXPECT_TRUE(checkQualifierApplicable(m_ctx, attr::Lifetime, kind, range)) << refTypeName(kind);
    }
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());

    EXPECT_FALSE(checkQualifierApplicable(m_ctx, attr::Deleter, RefType::kPtr, range));
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    m_ctx.diag().clear();

    EXPECT_FALSE(checkQualifierApplicable(m_ctx, attr::Lifetime, RefType::kShared, range));
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    m_ctx.diag().clear();

    EXPECT_TRUE(checkQualifierApplicable(m_ctx, "unknown_qualifier", RefType::kPtr, range));
    EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
}

TEST_F(RefKindTest, ValidateLifetimeArgsMatrix) {
    {
        const std::vector<std::string> self{"self"};
        EXPECT_TRUE(validateLifetimeArgs(m_ctx, &self, RefType::kPtr, range));
        EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
    }
    {
        const std::vector<std::string> area{"param", "x"};
        EXPECT_TRUE(validateLifetimeArgs(m_ctx, &area, RefType::kRef, range));
        EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
    }
    {
        const std::vector<std::string> elide{"_"};
        EXPECT_TRUE(validateLifetimeArgs(m_ctx, &elide, RefType::kPtr, range));
        EXPECT_TRUE(m_ctx.diag().diagnostics().empty());
    }
    EXPECT_FALSE(validateLifetimeArgs(m_ctx, nullptr, RefType::kPtr, range));
    ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
    m_ctx.diag().clear();
    {
        const std::vector<std::string> many{"self", "x", "y"};
        EXPECT_FALSE(validateLifetimeArgs(m_ctx, &many, RefType::kPtr, range));
        ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
        m_ctx.diag().clear();
    }
    {
        const std::vector<std::string> unknown{"nowhere"};
        EXPECT_FALSE(validateLifetimeArgs(m_ctx, &unknown, RefType::kPtr, range));
        ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
        m_ctx.diag().clear();
    }
    {
        const std::vector<std::string> noName{"param"};
        EXPECT_FALSE(validateLifetimeArgs(m_ctx, &noName, RefType::kPtr, range));
        ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
        m_ctx.diag().clear();
    }
    {
        const std::vector<std::string> extraName{"self", "x"};
        EXPECT_FALSE(validateLifetimeArgs(m_ctx, &extraName, RefType::kPtr, range));
        ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
        m_ctx.diag().clear();
    }
    {
        const std::vector<std::string> self{"self"};
        EXPECT_FALSE(validateLifetimeArgs(m_ctx, &self, RefType::kShared, range));
        ASSERT_EQ(m_ctx.diag().diagnostics().size(), 1u);
        m_ctx.diag().clear();
    }
}

TEST(RefOpDiagnosticMappingTest, MapsEveryDiagnosticKey) {
    // Исчерпывающий маппинг нейтральных ключей таблицы -> ErrorId ([reference.operation-contract]): каждый ключ кроме
    // kNone/kNotApplicable обязан дать ErrorId; kNone/kNotApplicable — внутренняя ошибка (ICE).
    const RefOpDiagnostic all[] = {
        RefOpDiagnostic::kNone,
        RefOpDiagnostic::kNotApplicable,
        RefOpDiagnostic::kDerefNotReference,
        RefOpDiagnostic::kCopyRefToValue,
        RefOpDiagnostic::kCopyUnique,
        RefOpDiagnostic::kBindMutableRefToConst,
        RefOpDiagnostic::kWeakFromValue,
        RefOpDiagnostic::kWeakFromShared,
        RefOpDiagnostic::kWeakRequiresShared,
        RefOpDiagnostic::kWeakToShared,
        RefOpDiagnostic::kMixNativeSmart,
        RefOpDiagnostic::kOwnershipMismatch,
        RefOpDiagnostic::kLockMismatch,
        RefOpDiagnostic::kPointeeMismatch,
        RefOpDiagnostic::kNativeRefDeref,
        RefOpDiagnostic::kReferenceMember,
        RefOpDiagnostic::kWriteNotAllowed,
        RefOpDiagnostic::kPromoteRequiresUnique,
        RefOpDiagnostic::kDemoteRequiresShared,
    };
    for (const RefOpDiagnostic key : all) {
        if (key == RefOpDiagnostic::kNone || key == RefOpDiagnostic::kNotApplicable) {
            EXPECT_THROW((void)semantic::errorIdOf(key), ice::InternalCompilerError) << static_cast<int>(key);
        } else {
            EXPECT_NO_THROW((void)semantic::errorIdOf(key)) << static_cast<int>(key);
        }
    }
}

} // namespace
} // namespace trust
