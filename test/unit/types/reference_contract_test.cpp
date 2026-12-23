// test/unit/types/reference_contract_test.cpp
// Единый контракт ссылки ([fact.owner]/[fact.single-derivation]/[reference.operation-contract]): проекция встроенных видов RefType в оси-контракт;
// borrow — ортогональная capability (не вид владения); capability согласованы с таблицей операций.

#include "type_registry_fixture.hpp"
#include "types/registry/dependent_type.hpp"
#include "types/registry/reference_contract_of.hpp"
#include "types/type/reference_contract.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <array>

namespace trust {
namespace {

constexpr RefType kAllKinds[] = {
#define TRUST_REF_CONTRACT_TEST_KIND(kind, name, value) RefType::kind,
    TRUST_REF_TYPE_TYPES(TRUST_REF_CONTRACT_TEST_KIND)
#undef TRUST_REF_CONTRACT_TEST_KIND
};

TEST(ReferenceContractTest, EveryKindHasContract) {
    for (const RefType kind : kAllKinds) {
        const ReferenceContract contract = referenceContractOf(kind);
        EXPECT_TRUE(contract.isReference()) << refTypeName(kind);
    }
    // Тип-значение (вида ссылки нет) — отдельный контракт: не ссылка, владение kValue.
    const ReferenceContract value = valueReferenceContract();
    EXPECT_FALSE(value.isReference());
    EXPECT_EQ(value.ownership, RefOwnership::kValue);
}

TEST(ReferenceContractTest, OwnershipProjection) {
    EXPECT_EQ(valueReferenceContract().ownership, RefOwnership::kValue);
    EXPECT_EQ(referenceContractOf(RefType::kUnique).ownership, RefOwnership::kUnique);
    EXPECT_EQ(referenceContractOf(RefType::kShared).ownership, RefOwnership::kShared);
    EXPECT_EQ(referenceContractOf(RefType::kWeak).ownership, RefOwnership::kWeak);
    EXPECT_EQ(referenceContractOf(RefType::kPtr).ownership, RefOwnership::kRawPtr);
    EXPECT_EQ(referenceContractOf(RefType::kRef).ownership, RefOwnership::kNativeRef);
    EXPECT_EQ(referenceContractOf(RefType::kRref).ownership, RefOwnership::kNativeRef);
    EXPECT_EQ(referenceContractOf(RefType::kMptr).ownership, RefOwnership::kMemberPtr);
}

TEST(ReferenceContractTest, BorrowIsOrthogonalCapability) {
    // Зависимость (`kCapBorrow`) — свойство (`@[dependent@]`), а не вид ссылки: встроенные виды
    // её не несут; носитель — класс/тип с аннотацией (см. `BorrowCapabilityForClassContract`).
    for (const RefType kind : kAllKinds) {
        EXPECT_FALSE(referenceContractOf(kind).has(kCapBorrow)) << refTypeName(kind);
    }
    // `kRef` — native-ref ось (`T&`), невладеющий view.
    EXPECT_EQ(referenceContractOf(RefType::kRef).ownership, RefOwnership::kNativeRef);
    EXPECT_TRUE(referenceContractOf(RefType::kRef).has(kCapView));
}

TEST(ReferenceContractTest, CapabilitiesMatchOperationTable) {
    for (const RefType kind : kAllKinds) {
        const ReferenceContract contract = referenceContractOf(kind);
        EXPECT_EQ(contract.has(kCapDeref), refOpAllowed(kind, RefOperation::kDeref)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapCopyToValue), refOpAllowed(kind, RefOperation::kCopyToValue)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapCovariant), refOpAllowed(kind, RefOperation::kCovariantUpcast)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapAddressOfLvalue), refOpAllowed(kind, RefOperation::kAddressOfLvalue)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapMemberAccess), refOpAllowed(kind, RefOperation::kMemberAccess)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapObserveWeak), refOpAllowed(kind, RefOperation::kObserveWeak)) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapReset), refOperationRule(kind, RefOperation::kReset).lowering == RefOpLowering::kResetHandle) << refTypeName(kind);
        EXPECT_EQ(contract.has(kCapInitTracking), refOpAllowed(kind, RefOperation::kInitTracking)) << refTypeName(kind);
    }
    // Тот же инвариант для контракта типа-значения (строка value единой таблицы).
    const ReferenceContract value = valueReferenceContract();
    EXPECT_EQ(value.has(kCapDeref), refOperationRule(std::nullopt, RefOperation::kDeref).allowed);
    EXPECT_EQ(value.has(kCapCopyToValue), refOperationRule(std::nullopt, RefOperation::kCopyToValue).allowed);
    EXPECT_EQ(value.has(kCapCovariant), refOperationRule(std::nullopt, RefOperation::kCovariantUpcast).allowed);
    EXPECT_EQ(value.has(kCapAddressOfLvalue), refOperationRule(std::nullopt, RefOperation::kAddressOfLvalue).allowed);
    EXPECT_EQ(value.has(kCapMemberAccess), refOperationRule(std::nullopt, RefOperation::kMemberAccess).allowed);
    EXPECT_EQ(value.has(kCapObserveWeak), refOperationRule(std::nullopt, RefOperation::kObserveWeak).allowed);
    EXPECT_EQ(value.has(kCapReset), refOperationRule(std::nullopt, RefOperation::kReset).lowering == RefOpLowering::kResetHandle);
    EXPECT_EQ(value.has(kCapInitTracking), refOperationRule(std::nullopt, RefOperation::kInitTracking).allowed);
    EXPECT_FALSE(value.has(kCapView));
}

TEST(ReferenceContractTest, OwnershipCapabilities) {
    const ReferenceContract shared = referenceContractOf(RefType::kShared);
    EXPECT_TRUE(shared.has(kCapStrongOwner));
    EXPECT_TRUE(shared.has(kCapCheckedDeref));
    EXPECT_TRUE(shared.has(kCapCovariant));
    EXPECT_TRUE(shared.has(kCapObserveWeak));
    EXPECT_FALSE(shared.has(kCapMoveOnly));

    const ReferenceContract unique = referenceContractOf(RefType::kUnique);
    EXPECT_TRUE(unique.has(kCapStrongOwner));
    EXPECT_TRUE(unique.has(kCapMoveOnly));
    EXPECT_FALSE(unique.has(kCapCovariant));

    const ReferenceContract weak = referenceContractOf(RefType::kWeak);
    EXPECT_FALSE(weak.has(kCapStrongOwner));
    EXPECT_TRUE(weak.has(kCapObserver));
    EXPECT_TRUE(weak.has(kCapCheckedDeref));

    const ReferenceContract ptr = referenceContractOf(RefType::kPtr);
    EXPECT_TRUE(ptr.has(kCapView));
    EXPECT_TRUE(ptr.has(kCapCheckedDeref));
    EXPECT_FALSE(ptr.has(kCapStrongOwner));

    const ReferenceContract ref = referenceContractOf(RefType::kRef);
    EXPECT_TRUE(ref.has(kCapView));
    EXPECT_FALSE(ref.has(kCapDeref)); // нативная ref используется как значение
    EXPECT_FALSE(ref.has(kCapCheckedDeref));

    // Охраняемый доступ — ось контракта guarded-ссылки, а не вид RefType.
    const ReferenceContract value = valueReferenceContract();
    EXPECT_EQ(value.guard, RefGuardKind::kNone);
    EXPECT_EQ(value.access, RefAccessMode::kNone);
}

TEST(ReferenceContractTest, OwnershipStringRoundTrip) {
    EXPECT_EQ(refOwnershipFromString("intrusive"), RefOwnership::kIntrusive);
    EXPECT_EQ(refOwnershipFromString("shared"), RefOwnership::kShared);
    EXPECT_EQ(refOwnershipFromString("unique"), RefOwnership::kUnique);
    EXPECT_EQ(refOwnershipFromString("weak"), RefOwnership::kWeak);
    EXPECT_EQ(refOwnershipFromString("raw"), RefOwnership::kRawPtr);
    EXPECT_EQ(refOwnershipFromString("ref"), RefOwnership::kNativeRef);
    EXPECT_EQ(refOwnershipFromString("member"), RefOwnership::kMemberPtr);
    EXPECT_EQ(refOwnershipFromString("value"), RefOwnership::kValue);
    EXPECT_FALSE(refOwnershipFromString("bogus").has_value());
    EXPECT_FALSE(refOwnershipFromString("").has_value());
}

TEST(ReferenceContractTest, OwnershipContractsCoverAllOwnerships) {
    const auto contractFor = [](RefOwnership ownership) { return referenceContractForAxes(ownership, RefAccessMode::kNone, RefGuardKind::kNone); };
    const RefOwnership all[] = {RefOwnership::kValue,  RefOwnership::kUnique,    RefOwnership::kShared,    RefOwnership::kWeak,
                                RefOwnership::kRawPtr, RefOwnership::kNativeRef, RefOwnership::kMemberPtr, RefOwnership::kIntrusive};
    for (const RefOwnership ownership : all) {
        const ReferenceContract contract = contractFor(ownership);
        EXPECT_EQ(contract.ownership, ownership);
    }
    EXPECT_EQ(contractFor(RefOwnership::kShared).capabilities, referenceContractOf(RefType::kShared).capabilities);
    EXPECT_TRUE(contractFor(RefOwnership::kIntrusive).has(kCapIntrusive));
    EXPECT_TRUE(contractFor(RefOwnership::kIntrusive).has(kCapStrongOwner));
    EXPECT_FALSE(contractFor(RefOwnership::kWeak).has(kCapStrongOwner));
}

TEST(ReferenceContractTest, BorrowCapabilityOnReference) {
    // borrow — ортогональная capability: встроенная `ref`-ось сама по себе borrow не несёт
    // (зависимость задаётся только аннотацией `@[dependent@]`).
    EXPECT_FALSE(referenceContractOf(RefType::kRef).has(kCapBorrow));
    EXPECT_FALSE(valueReferenceContract().has(kCapBorrow));
}

class ReferenceContractFixture : public test::TypeSystemFixture {};

TEST_F(ReferenceContractFixture, ResolvesBuiltinRefType) {
    TypeSystem& reg = types();
    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId shared = reg.interner().applyRefType(int32, RefType::kShared);
    const auto contract = resolveReferenceContract(shared, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->ownership, RefOwnership::kShared);
    EXPECT_TRUE(contract->has(kCapStrongOwner));
    EXPECT_FALSE(resolveReferenceContract(int32, model(), reg.annotations()).has_value());
}

TEST_F(ReferenceContractFixture, ImportedContractInheritedThroughTemplateOf) {
    TypeSystem& reg = types();
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "IntrusiveLike", "trust::IntrusiveLike", {});
    ASSERT_NE(tpl, INVALID_TYPE_ID);
    // Контракт объявлен на объявлении-шаблоне (`.src`-атрибут `@[ref_contract(intrusive)@]`).
    reg.annotations().markRefContract(reg.read().store().desugaredTypeId(tpl),
                                      referenceContractForAxes(RefOwnership::kIntrusive, RefAccessMode::kNone, RefGuardKind::kNone));

    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId instance = reg.interner().getOrCreateNativeTemplateType(tpl, {int32});
    ASSERT_NE(instance, INVALID_TYPE_ID);
    const auto contract = resolveReferenceContract(instance, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->ownership, RefOwnership::kIntrusive);
    EXPECT_TRUE(contract->has(kCapStrongOwner));
    EXPECT_TRUE(contract->has(kCapIntrusive));
    EXPECT_TRUE(contract->has(kCapCheckedDeref));
    EXPECT_TRUE(contract->has(kCapCovariant));
    // Непомеченный нативный шаблон ссылкой не считается (контракта нет).
    const TypeId plainTpl = test::registerNativeTemplateFacts(reg, m_target, "PlainLike", "trust::PlainLike", {});
    ASSERT_NE(plainTpl, INVALID_TYPE_ID);
    const TypeId plainInst = reg.interner().getOrCreateNativeTemplateType(plainTpl, {int32});
    EXPECT_FALSE(resolveReferenceContract(plainInst, model(), reg.annotations()).has_value());
}

TEST_F(ReferenceContractFixture, ImportedContractOnNativeClass) {
    TypeSystem& reg = types();
    const TypeId cls = test::registerNativeClassFacts(reg, m_target, "RawLike", "trust::RawLike", {});
    ASSERT_NE(cls, INVALID_TYPE_ID);
    reg.annotations().markRefContract(reg.read().store().desugaredTypeId(cls),
                                      referenceContractForAxes(RefOwnership::kRawPtr, RefAccessMode::kNone, RefGuardKind::kNone));
    const auto contract = resolveReferenceContract(cls, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->ownership, RefOwnership::kRawPtr);
    EXPECT_TRUE(contract->has(kCapView));
}

TEST_F(ReferenceContractFixture, ImportedContractCarriesInitTrackingCapability) {
    TypeSystem& reg = types();
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "ImportedSharedLike", "trust::ImportedSharedLike", {});
    ASSERT_NE(tpl, INVALID_TYPE_ID);
    reg.annotations().markRefContract(reg.read().store().desugaredTypeId(tpl),
                                      referenceContractForAxes(RefOwnership::kShared, RefAccessMode::kNone, RefGuardKind::kNone));
    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId instance = reg.interner().getOrCreateNativeTemplateType(tpl, {int32});
    const auto contract = resolveReferenceContract(instance, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_TRUE(contract->has(kCapInitTracking));
    EXPECT_FALSE(contract->has(kCapBorrow));
}

TEST_F(ReferenceContractFixture, BorrowCapabilityForClassContract) {
    TypeSystem& reg = types();
    const TypeId cls = test::registerNativeClassFacts(reg, m_target, "DependentView", "trust::DependentView", {});
    ASSERT_NE(cls, INVALID_TYPE_ID);
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(cls));
    // Единый предикат borrow-представления: класс `@[dependent@]` — носитель capability.
    EXPECT_TRUE(isDependentViewType(cls, model(), reg.annotations()));
}

TEST_F(ReferenceContractFixture, AxesDeclaredInContractSurviveResolution) {
    TypeSystem& reg = types();
    const TypeId tpl = test::registerNativeTemplateFacts(reg, m_target, "GuardedLike", "trust::GuardedLike", {});
    ASSERT_NE(tpl, INVALID_TYPE_ID);
    reg.annotations().markRefContract(reg.read().store().desugaredTypeId(tpl),
                                      referenceContractForAxes(RefOwnership::kShared, RefAccessMode::kGuarded, RefGuardKind::kLocker));
    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId instance = reg.interner().getOrCreateNativeTemplateType(tpl, {int32});
    const auto contract = resolveReferenceContract(instance, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->access, RefAccessMode::kGuarded);
    EXPECT_EQ(contract->guard, RefGuardKind::kLocker);
    EXPECT_TRUE(contract->has(kCapStrongOwner));
}

TEST_F(ReferenceContractFixture, GuardedBuiltinRefExposesAccessAndGuardAxes) {
    TypeSystem& reg = types();
    const TypeId int32 = reg.read().getType(type::Int32);
    const TypeId policy = reg.read().getType(type::AccessMutex);
    const QualType guarded = reg.interner().applyRefType(QualType::fromTypeId(int32), RefType::kShared, INVALID_TYPE_ID, policy);
    const auto contract = resolveReferenceContract(guarded.getTypeId(), model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_EQ(contract->access, RefAccessMode::kGuarded);
    EXPECT_EQ(contract->guard, RefGuardKind::kLocker);
    const QualType plain = reg.interner().applyRefType(QualType::fromTypeId(int32), RefType::kShared);
    const auto plainContract = resolveReferenceContract(plain.getTypeId(), model(), reg.annotations());
    ASSERT_TRUE(plainContract.has_value());
    EXPECT_EQ(plainContract->access, RefAccessMode::kNone);
    EXPECT_EQ(plainContract->guard, RefGuardKind::kNone);
}

TEST_F(ReferenceContractFixture, DependentMarkerContributesBorrowCapability) {
    TypeSystem& reg = types();
    const TypeId cls = test::registerNativeClassFacts(reg, m_target, "BorrowCarrier", "trust::BorrowCarrier", {});
    ASSERT_NE(cls, INVALID_TYPE_ID);
    reg.annotations().markDependentType(reg.read().store().desugaredTypeId(cls));
    const auto contract = resolveReferenceContract(cls, model(), reg.annotations());
    ASSERT_TRUE(contract.has_value());
    EXPECT_TRUE(contract->has(kCapBorrow));
    EXPECT_FALSE(contract->isReference());
}

} // namespace
} // namespace trust
