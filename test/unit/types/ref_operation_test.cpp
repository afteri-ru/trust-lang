// test/unit/types/ref_operation_test.cpp
// [reference.operation-contract]: таблица `RefType × операция` — полнота (каждая пара определена ровно один раз),
// ключевые ячейки контракта.

#include "types/type/ref_operation.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cstddef>
#include <optional>
#include <set>
#include <utility>

namespace trust {
namespace {

constexpr RefType kAllKinds[] = {
#define TRUST_REF_OPERATION_TEST_KIND(kind, name, value) RefType::kind,
    TRUST_REF_TYPE_TYPES(TRUST_REF_OPERATION_TEST_KIND)
#undef TRUST_REF_OPERATION_TEST_KIND
};

constexpr RefOperation kAllOperations[] = {
#define TRUST_REF_OPERATION_TEST_OP(kind, name) RefOperation::kind,
    TRUST_REF_OPERATION_TYPES(TRUST_REF_OPERATION_TEST_OP)
#undef TRUST_REF_OPERATION_TEST_OP
};

constexpr std::optional<RefType> kAllForms[] = {std::nullopt,
#define TRUST_REF_OPERATION_TEST_FORM(kind, name, value) RefType::kind,
                                                TRUST_REF_TYPE_TYPES(TRUST_REF_OPERATION_TEST_FORM)
#undef TRUST_REF_OPERATION_TEST_FORM
};

TEST(RefOperationTableTest, CompleteAndUnique) {
    std::set<std::pair<int, int>> seen;
    for (const RefOperationEntry& entry : kRefOperationTable) {
        const int kindSlot = entry.kind.has_value() ? static_cast<int>(*entry.kind) : 0;
        ASSERT_TRUE(seen.emplace(kindSlot, static_cast<int>(entry.op)).second)
            << "duplicate table cell for " << refKindLabel(entry.kind) << " x " << refOperationName(entry.op);
        const RefOperationRule rule = refOperationRule(entry.kind, entry.op);
        EXPECT_EQ(rule.allowed, entry.rule.allowed);
        EXPECT_EQ(rule.diagnostic, entry.rule.diagnostic);
        EXPECT_EQ(rule.lowering, entry.rule.lowering);
    }
    EXPECT_EQ(std::size(kRefOperationTable), std::size(kAllForms) * std::size(kAllOperations));
    for (const std::optional<RefType> kind : kAllForms) {
        for (const RefOperation op : kAllOperations) {
            const int kindSlot = kind.has_value() ? static_cast<int>(*kind) : 0;
            EXPECT_EQ(seen.count({kindSlot, static_cast<int>(op)}), 1U) << "missing table cell for " << refKindLabel(kind) << " x " << refOperationName(op);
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
    EXPECT_EQ(refOperationRule(RefType::kUnique, RefOperation::kDeref).lowering, RefOpLowering::kUniqueDirect);
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kDeref).lowering, RefOpLowering::kDirect);

    const RefOperationRule refDeref = refOperationRule(RefType::kRef, RefOperation::kDeref);
    EXPECT_FALSE(refDeref.allowed);
    EXPECT_EQ(refDeref.diagnostic, RefOpDiagnostic::kNativeRefDeref);
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kDeref));
    EXPECT_FALSE(refOpAllowed(RefType::kMptr, RefOperation::kDeref));
    EXPECT_FALSE(refOpAllowed(RefType::kRref, RefOperation::kDeref));
}

TEST(RefOperationTableTest, ValueOperationSemantics) {
    // Тип-значение (вида ссылки нет): C++-правила значения — копия/адрес/запись/член/обёртка
    // разрешены, разыменование и weak-наблюдение — нет.
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kDeref));
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kDeref).diagnostic, RefOpDiagnostic::kDerefNotReference);
    for (const RefOperation op : {RefOperation::kCopyToValue, RefOperation::kBindMutableRef, RefOperation::kWriteThrough, RefOperation::kReset,
                                  RefOperation::kMemberAccess, RefOperation::kWrapFromValue}) {
        EXPECT_TRUE(refOpAllowed(std::nullopt, op)) << refOperationName(op);
        EXPECT_EQ(refOperationRule(std::nullopt, op).diagnostic, RefOpDiagnostic::kNone) << refOperationName(op);
    }
    const RefOperationRule addr = refOperationRule(std::nullopt, RefOperation::kAddressOfLvalue);
    EXPECT_TRUE(addr.allowed);
    EXPECT_EQ(addr.lowering, RefOpLowering::kMakeReference);
    const RefOperationRule weak = refOperationRule(std::nullopt, RefOperation::kObserveWeak);
    EXPECT_FALSE(weak.allowed);
    EXPECT_EQ(weak.diagnostic, RefOpDiagnostic::kWeakRequiresShared);
    const RefOperationRule cov = refOperationRule(std::nullopt, RefOperation::kCovariantUpcast);
    EXPECT_FALSE(cov.allowed);
    EXPECT_EQ(cov.diagnostic, RefOpDiagnostic::kPointeeMismatch);
    for (const RefOperation op : {RefOperation::kInitTracking, RefOperation::kExpiredCatch}) {
        EXPECT_FALSE(refOpAllowed(std::nullopt, op)) << refOperationName(op);
        EXPECT_EQ(refOperationRule(std::nullopt, op).diagnostic, RefOpDiagnostic::kNotApplicable) << refOperationName(op);
    }
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kPromote).diagnostic, RefOpDiagnostic::kPromoteRequiresUnique);
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kDemote).diagnostic, RefOpDiagnostic::kDemoteRequiresShared);
}

TEST(RefOperationTableTest, ConversionContract) {
    // Копия ref в значение — только нативные C++-ссылки (как copy semantics C++).
    EXPECT_TRUE(refOpAllowed(RefType::kRef, RefOperation::kCopyToValue));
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
    // `&` от `unique` допустим (заём хендла `T&` под flow-инвалидацией); от shared/значения/прочих — заём `T&` (weak — только `&?`).
    const RefOperationRule uniqueAddr = refOperationRule(RefType::kUnique, RefOperation::kAddressOfLvalue);
    EXPECT_TRUE(uniqueAddr.allowed);
    EXPECT_EQ(uniqueAddr.lowering, RefOpLowering::kMakeReference);
    EXPECT_TRUE(refOpAllowed(RefType::kUnique, RefOperation::kBindMutableRef));
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kAddressOfLvalue));
    EXPECT_EQ(refOperationRule(RefType::kShared, RefOperation::kAddressOfLvalue).lowering, RefOpLowering::kMakeReference);
    EXPECT_TRUE(refOpAllowed(std::nullopt, RefOperation::kAddressOfLvalue));
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kAddressOfLvalue).lowering, RefOpLowering::kMakeReference);

    // `&?` создаёт weak только из shared; прочие виды — ошибка kWeakRequiresShared.
    const RefOperationRule observeShared = refOperationRule(RefType::kShared, RefOperation::kObserveWeak);
    EXPECT_TRUE(observeShared.allowed);
    EXPECT_EQ(observeShared.lowering, RefOpLowering::kMakeWeak);
    for (const RefType denied : {RefType::kWeak, RefType::kUnique, RefType::kPtr, RefType::kMptr, RefType::kRef, RefType::kRref}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kObserveWeak);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kWeakRequiresShared) << refTypeName(denied);
    }

    // Доступ к члену без разыменования: запрещён для умных/сырых указателей.
    for (const RefType denied : {RefType::kShared, RefType::kWeak, RefType::kUnique, RefType::kPtr}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kMemberAccess);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kReferenceMember);
    }
    EXPECT_TRUE(refOpAllowed(RefType::kRef, RefOperation::kMemberAccess));
    EXPECT_TRUE(refOpAllowed(std::nullopt, RefOperation::kMemberAccess));
}

TEST(RefOperationTableTest, ResetTrackingAndRuntimeContract) {
    for (const RefType handle : {RefType::kShared, RefType::kWeak, RefType::kUnique}) {
        EXPECT_EQ(refOperationRule(handle, RefOperation::kReset).lowering, RefOpLowering::kResetHandle);
        EXPECT_TRUE(refOpAllowed(handle, RefOperation::kInitTracking));
        EXPECT_TRUE(refOpAllowed(handle, RefOperation::kExpiredCatch));
    }
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kInitTracking));
    EXPECT_FALSE(refOpAllowed(RefType::kPtr, RefOperation::kInitTracking));
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kReset).lowering, RefOpLowering::kNone);
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(RefType::kRef, RefOperation::kExpiredCatch));
    EXPECT_FALSE(refOpAllowed(RefType::kMptr, RefOperation::kWriteThrough));
    EXPECT_EQ(refOperationRule(RefType::kMptr, RefOperation::kWriteThrough).diagnostic, RefOpDiagnostic::kWriteNotAllowed);
}

TEST(RefOperationTableTest, DeniedCellsCarryDiagnostic) {
    for (const RefOperationEntry& entry : kRefOperationTable) {
        if (!entry.rule.allowed) {
            EXPECT_NE(entry.rule.diagnostic, RefOpDiagnostic::kNone) << refKindLabel(entry.kind) << " x " << refOperationName(entry.op);
        }
    }
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kInitTracking).diagnostic, RefOpDiagnostic::kNotApplicable);
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kExpiredCatch).diagnostic, RefOpDiagnostic::kNotApplicable);
}

TEST(RefOperationTableTest, OwnershipConversionContract) {
    const RefOperationRule promote = refOperationRule(RefType::kUnique, RefOperation::kPromote);
    EXPECT_TRUE(promote.allowed);
    EXPECT_EQ(promote.lowering, RefOpLowering::kNone);
    for (const RefType kind : kAllKinds) {
        if (kind == RefType::kUnique) {
            continue;
        }
        EXPECT_FALSE(refOpAllowed(kind, RefOperation::kPromote)) << refTypeName(kind);
        EXPECT_EQ(refOperationRule(kind, RefOperation::kPromote).diagnostic, RefOpDiagnostic::kPromoteRequiresUnique);
    }
    const RefOperationRule demote = refOperationRule(RefType::kShared, RefOperation::kDemote);
    EXPECT_TRUE(demote.allowed);
    EXPECT_EQ(demote.lowering, RefOpLowering::kNone);
    for (const RefType kind : kAllKinds) {
        if (kind == RefType::kShared) {
            continue;
        }
        EXPECT_FALSE(refOpAllowed(kind, RefOperation::kDemote)) << refTypeName(kind);
        EXPECT_EQ(refOperationRule(kind, RefOperation::kDemote).diagnostic, RefOpDiagnostic::kDemoteRequiresShared);
    }
}

TEST(RefOperationTableTest, IdentityEqualityContract) {
    EXPECT_TRUE(refOpAllowed(RefType::kShared, RefOperation::kIdentityEq));
    for (const RefType kind : kAllKinds) {
        if (kind == RefType::kShared) {
            continue;
        }
        EXPECT_FALSE(refOpAllowed(kind, RefOperation::kIdentityEq)) << refTypeName(kind);
        EXPECT_EQ(refOperationRule(kind, RefOperation::kIdentityEq).diagnostic, RefOpDiagnostic::kNotApplicable) << refTypeName(kind);
    }
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kIdentityEq));
}

TEST(RefOperationTableTest, OwnershipAxisClassifiersConsistent) {
    for (const RefType kind : kAllKinds) {
        const RefOwnership ownership = refOwnershipOf(kind);
        const RefAxis axis = refAxisOf(ownership);
        EXPECT_EQ(refAxisOf(kind), axis) << refTypeName(kind);
        EXPECT_EQ(refAxisOf(kind), refAxisOf(refOwnershipOf(kind))) << refTypeName(kind);
        EXPECT_EQ(isSmartRefKind(kind), axis == RefAxis::Shared || axis == RefAxis::Unique) << refTypeName(kind);
        EXPECT_EQ(isViewRefKind(kind), ownership == RefOwnership::kRawPtr || ownership == RefOwnership::kNativeRef) << refTypeName(kind);
        EXPECT_EQ(isLvalueNativeRefKind(kind), kind == RefType::kRef) << refTypeName(kind);
        EXPECT_EQ(isTrivialRefKind(kind), kind == RefType::kPtr || kind == RefType::kMptr) << refTypeName(kind);
    }
#define REF_OPERATION_TEST_OWNERSHIP_ROUNDTRIP(kind, name, axis) \
    EXPECT_EQ(refOwnershipFromString(name), RefOwnership::kind); \
    EXPECT_EQ(refAxisOf(RefOwnership::kind), RefAxis::axis);
    TRUST_REF_OWNERSHIP_TABLE(REF_OPERATION_TEST_OWNERSHIP_ROUNDTRIP)
#undef REF_OPERATION_TEST_OWNERSHIP_ROUNDTRIP
    EXPECT_FALSE(refOwnershipFromString("bogus").has_value());
    EXPECT_FALSE(refOwnershipFromString("").has_value());
}

TEST(RefOperationTableTest, SubscriptDowncastAndMatchBindContracts) {
    // kSubscript — только сырой указатель (C-семантика элемента p[i]); прочие виды — not-applicable.
    EXPECT_TRUE(refOpAllowed(RefType::kPtr, RefOperation::kSubscript));
    for (const RefType kind : kAllKinds) {
        if (kind == RefType::kPtr) {
            continue;
        }
        EXPECT_FALSE(refOpAllowed(kind, RefOperation::kSubscript)) << refTypeName(kind);
        EXPECT_EQ(refOperationRule(kind, RefOperation::kSubscript).diagnostic, RefOpDiagnostic::kNotApplicable) << refTypeName(kind);
    }
    EXPECT_FALSE(refOpAllowed(std::nullopt, RefOperation::kSubscript));

    // kDowncast — форма эмиссии каста по виду РЕЗУЛЬТАТА (семантика допускает value/ptr/shared/weak;
    // прочие виды — не применимы, fail-closed до кодогена).
    EXPECT_TRUE(refOpAllowed(std::nullopt, RefOperation::kDowncast));
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kDowncast).lowering, RefOpLowering::kDowncastValue);
    EXPECT_EQ(refOperationRule(RefType::kShared, RefOperation::kDowncast).lowering, RefOpLowering::kDowncastShared);
    EXPECT_EQ(refOperationRule(RefType::kWeak, RefOperation::kDowncast).lowering, RefOpLowering::kDowncastWeak);
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kDowncast).lowering, RefOpLowering::kDowncastPtr);
    for (const RefType denied : {RefType::kUnique, RefType::kMptr, RefType::kRef, RefType::kRref}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kDowncast);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kNotApplicable) << refTypeName(denied);
    }

    // kMatchBind — категория match-биндинга; weak/unique/mptr не поддержаны (диагностический ключ).
    EXPECT_EQ(refOperationRule(RefType::kShared, RefOperation::kMatchBind).lowering, RefOpLowering::kBindShared);
    EXPECT_EQ(refOperationRule(RefType::kPtr, RefOperation::kMatchBind).lowering, RefOpLowering::kBindPtr);
    EXPECT_EQ(refOperationRule(RefType::kRef, RefOperation::kMatchBind).lowering, RefOpLowering::kBindRef);
    EXPECT_EQ(refOperationRule(std::nullopt, RefOperation::kMatchBind).lowering, RefOpLowering::kBindRef);
    for (const RefType denied : {RefType::kWeak, RefType::kUnique, RefType::kMptr}) {
        const RefOperationRule rule = refOperationRule(denied, RefOperation::kMatchBind);
        EXPECT_FALSE(rule.allowed) << refTypeName(denied);
        EXPECT_EQ(rule.diagnostic, RefOpDiagnostic::kMatchBindUnsupported) << refTypeName(denied);
    }
}

TEST(RefOperationTableTest, EveryOperationHasAName) {
    for (const RefOperation op : kAllOperations) {
        EXPECT_FALSE(refOperationName(op).empty()) << static_cast<int>(op);
    }
}
} // namespace
} // namespace trust
