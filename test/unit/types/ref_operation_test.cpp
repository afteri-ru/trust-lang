// test/unit/types/ref_operation_test.cpp
// R64: таблица `RefType × операция` — полнота (каждая пара определена ровно один раз),
// ключевые ячейки контракта.

#include "types/type/ref_operation.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cstddef>
#include <set>
#include <utility>

namespace trust {
namespace {

constexpr std::array<RefType, 11> kAllKinds = {
#define TRUST_REF_OPERATION_TEST_KIND(kind, name, value, cpp) RefType::kind,
    TRUST_REF_TYPE_TYPES(TRUST_REF_OPERATION_TEST_KIND)
#undef TRUST_REF_OPERATION_TEST_KIND
};

constexpr std::array<RefOperation, 12> kAllOperations = {
    RefOperation::kDeref,           RefOperation::kCopyToValue,     RefOperation::kBindMutableRef, RefOperation::kWriteThrough,
    RefOperation::kReset,           RefOperation::kAddressOfLvalue, RefOperation::kObserveWeak,    RefOperation::kMemberAccess,
    RefOperation::kCovariantUpcast, RefOperation::kInitTracking,    RefOperation::kExpiredCatch,   RefOperation::kWrapFromValue,
};

TEST(RefOperationTableTest, CompleteAndUnique) {
    std::set<std::pair<int, int>> seen;
    for (const RefOperationEntry& entry : kRefOperationTable) {
        ASSERT_TRUE(seen.emplace(static_cast<int>(entry.kind), static_cast<int>(entry.op)).second)
            << "duplicate table cell for " << refTypeName(entry.kind) << " x " << refOperationName(entry.op);
        const RefOperationRule rule = refOperationRule(entry.kind, entry.op);
        EXPECT_EQ(rule.allowed, entry.rule.allowed);
        EXPECT_EQ(rule.diagnostic, entry.rule.diagnostic);
        EXPECT_EQ(rule.lowering, entry.rule.lowering);
    }
    EXPECT_EQ(std::size(kRefOperationTable), kAllKinds.size() * kAllOperations.size());
    for (const RefType kind : kAllKinds) {
        for (const RefOperation op : kAllOperations) {
            EXPECT_EQ(seen.count({static_cast<int>(kind), static_cast<int>(op)}), 1U)
                << "missing table cell for " << refTypeName(kind) << " x " << refOperationName(op);
            const RefOperationRule rule = refOperationRule(kind, op);
            (void)rule;
        }
    }
}

TEST(RefOperationTableTest, DerefContract) {
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kShared, RefOperation::kDeref).lowering, RefOpLowering::kSharedLocked);
    EXPECT_TRUE(refOpAllowed(RefType::kWeak, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kWeak, RefOperation::kDeref).lowering, RefOpLowering::kWeakUpgrade);
    EXPECT_TRUE(refOpAllowed(RefType::kUnique, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kUnique, RefOperation::kDeref).lowering, RefOpLowering::kStaticUnique);
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kDeref).lowering, RefOpLowering::kDirect);
    EXPECT_EQ(refOperationRule(RefType::kPtrPtr, RefOperation::kDeref).lowering, RefOpLowering::kPtrPtrDeref);
    EXPECT_TRUE(refOpAllowed(RefType::kDependent, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kDependent, RefOperation::kDeref).lowering, RefOpLowering::kReferenceDirect);

    const RefOperationRule refDeref = refOperationRule(RefType::kRef, RefOperation::kDeref);
    EXPECT_FALSE(refDeref.allowed);
    EXPECT_EQ(refDeref.diagnostic, RefOpDiagnostic::kNativeRefDeref);
    EXPECT_FALSE(refOpAllowed(RefType::kValue, RefOperation::kDeref));
    EXPECT_FALSE(refOpAllowed(RefType::kMptr, RefOperation::kDeref));
    EXPECT_FALSE(refOpAllowed(RefType::kRref, RefOperation::kDeref));
    EXPECT_FALSE(refOpAllowed(RefType::kLocker, RefOperation::kDeref));
}

TEST(RefOperationTableTest, ConversionContract) {
    // Копия ref в значение — только нативные C++-ссылки (как copy semantics C++).
    EXPECT_TRUE(refOpAllowed(RefType::kRef, RefOperation::kCopyToValue));
    EXPECT_TRUE(refOpAllowed(RefType::kDependent, RefOperation::kCopyToValue));
    EXPECT_FALSE(refOpAllowed(RefType::kShared, RefOperation::kCopyToValue));
    EXPECT_FALSE(refOpAllowed(RefType::kWeak, RefOperation::kCopyToValue));
    EXPECT_FALSE(refOpAllowed(RefType::kUnique, RefOperation::kCopyToValue));
    EXPECT_FALSE(refOpAllowed(RefType::kPtr, RefOperation::kCopyToValue));

    // Обёртка из значения: weak из значения запрещён, shared/unique — допустимы.
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kWrapFromValue));
    EXPECT_TRUE(refOpAllowed(RefType::kUnique, RefOperation::kWrapFromValue));
    const RefOperationRule weakWrap = refOperationRule(RefType::kWeak, RefOperation::kWrapFromValue);
    EXPECT_FALSE(weakWrap.allowed);
    EXPECT_EQ(weakWrap.diagnostic, RefOpDiagnostic::kWeakFromValue);

    // Ковариантный upcast — shared/weak/ptr.
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kCovariantUpcast));
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kCovariantUpcast));
    EXPECT_TRUE(refOpAllowed(RefType::kWeak, RefOperation::kCovariantUpcast));
    EXPECT_FALSE(refOpAllowed(RefType::kUnique, RefOperation::kCovariantUpcast));
    EXPECT_FALSE(refOpAllowed(RefType::kRef, RefOperation::kCovariantUpcast));
}

TEST(RefOperationTableTest, BorrowAndMemberContract) {
    // `&` от unique запрещён; от shared/значения/прочих — dependent-заём (weak — только `&?`).
    const RefOperationRule uniqueAddr = refOperationRule(RefType::kUnique, RefOperation::kAddressOfLvalue);
    EXPECT_FALSE(uniqueAddr.allowed);
    EXPECT_EQ(uniqueAddr.diagnostic, RefOpDiagnostic::kBindMutableRef);
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kAddressOfLvalue));
    EXPECT_EQ(refOperationRule(RefType::kShared, RefOperation::kAddressOfLvalue).lowering, RefOpLowering::kMakeDependent);
    EXPECT_TRUE(refOpAllowed(RefType::kValue, RefOperation::kAddressOfLvalue));
    EXPECT_EQ(refOperationRule(RefType::kValue, RefOperation::kAddressOfLvalue).lowering, RefOpLowering::kMakeDependent);

    // `&?` создаёт weak только из shared; прочие виды — ошибка kWeakRequiresShared.
    const RefOperationRule observeShared = refOperationRule(RefType::kShared, RefOperation::kObserveWeak);
    EXPECT_TRUE(observeShared.allowed);
    EXPECT_EQ(observeShared.lowering, RefOpLowering::kMakeWeak);
    for (const RefType denied : {RefType::kValue, RefType::kWeak, RefType::kUnique, RefType::kPtr, RefType::kMptr, RefType::kRef, RefType::kRref,
                                 RefType::kPtrPtr, RefType::kLocker, RefType::kDependent}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kObserveWeak);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kWeakRequiresShared) << refTypeName(denied);
    }

    // Доступ к члену без разыменования: запрещён для умных/сырых указателей и locker.
    for (const RefType denied : {RefType::kShared, RefType::kWeak, RefType::kUnique, RefType::kPtr, RefType::kPtrPtr, RefType::kLocker}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kMemberAccess);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kReferenceMember);
    }
    EXPECT_TRUE(refOpAllowed(RefType::kRef, RefOperation::kMemberAccess));
    EXPECT_TRUE(refOpAllowed(RefType::kDependent, RefOperation::kMemberAccess));
    EXPECT_TRUE(refOpAllowed(RefType::kValue, RefOperation::kMemberAccess));
}

TEST(RefOperationTableTest, ResetTrackingAndRuntimeContract) {
    for (const RefType handle : {RefType::kShared, RefType::kWeak, RefType::kUnique}) {
        EXPECT_EQ(refOperationRule(handle, RefOperation::kReset).lowering, RefOpLowering::kResetHandle);
        EXPECT_TRUE(refOpAllowed(handle, RefOperation::kInitTracking));
        EXPECT_TRUE(refOpAllowed(handle, RefOperation::kExpiredCatch));
    }
    EXPECT_FALSE(refOpAllowed(RefType::kValue, RefOperation::kInitTracking));
    EXPECT_FALSE(refOpAllowed(RefType::kPtr, RefOperation::kInitTracking));
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kReset).lowering, RefOpLowering::kNone);
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(RefType::kValue, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(RefType::kDependent, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(RefType::kMptr, RefOperation::kWriteThrough));
    EXPECT_EQ(refOperationRule(RefType::kMptr, RefOperation::kWriteThrough).diagnostic, RefOpDiagnostic::kWriteNotAllowed);
}

TEST(RefOperationTableTest, DeniedCellsCarryDiagnostic) {
    for (const RefOperationEntry& entry : kRefOperationTable) {
        if (!entry.rule.allowed) {
            EXPECT_NE(entry.rule.diagnostic, RefOpDiagnostic::kNone) << refTypeName(entry.kind) << " x " << refOperationName(entry.op);
        }
    }
    EXPECT_EQ(refOperationRule(RefType::kValue, RefOperation::kInitTracking).diagnostic, RefOpDiagnostic::kNotApplicable);
    EXPECT_EQ(refOperationRule(RefType::kValue, RefOperation::kExpiredCatch).diagnostic, RefOpDiagnostic::kNotApplicable);
}
} // namespace
} // namespace trust
