// test/unit/types/ref_conversion_test.cpp
// [reference.operation-contract]: единый вход конверсии в позиции (`refConversionRule`) — полная матрица `RefType x RefType`
// согласована с таблицей `RefType x операция` и владельцем оси/ковариантности.

#include "types/type/ref_conversion.hpp"
#include "types/type/ref_operation.hpp"
#include "types/access_policy.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>

namespace trust {
namespace {

// Все формы конверсии в позиции: индекс 0 — ЗНАЧЕНИЕ (вида ссылки нет), далее — виды `kAllKinds`.
constexpr std::optional<RefType> kAllForms[] = {std::nullopt,
#define TRUST_REF_CONVERSION_TEST_FORM(kind, name, value) RefType::kind,
                                                TRUST_REF_TYPE_TYPES(TRUST_REF_CONVERSION_TEST_FORM)
#undef TRUST_REF_CONVERSION_TEST_FORM
};

// Спецификация конверсии в позиции (строки — `from`, столбцы — `to`, порядок `kAllForms`):
// value↔ref следует конвертации значения/ref-вида, ref↔ref — совместимости оси/владельца
// (view-виды и умные виды не смешиваются; weak не становится shared; unique не копируется).
// Таблица записана ЛИТЕРАЛЬНО, независимо от реализации `refConversionRule`.
constexpr bool kExpectedAllowed[8][8] = {
    //             val    sh     wk     un     ptr    mptr   ref    rref
    /* value */ {true, true, false, true, true, true, true, true},
    /* shared */ {false, true, false, false, false, false, false, false},
    /* weak */ {false, false, true, false, false, false, false, false},
    /* unique */ {false, false, false, false, false, false, false, false},
    /* ptr */ {false, false, false, false, true, false, true, true},
    /* mptr */ {false, false, false, false, false, true, false, false},
    /* ref */ {true, false, false, false, true, false, true, true},
    /* rref */ {false, false, false, false, true, false, true, true},
};

class RefConversionTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    TypeId typeFor(std::optional<RefType> kind) {
        TypeSystem& reg = *m_types;
        const TypeId base = reg.read().getType("Int32");
        if (!kind.has_value()) {
            return base;
        }
        if (*kind == RefType::kMptr) {
            return reg.interner().getOrCreateMemberPointerType(base, base);
        }
        return reg.interner().applyRefType(base, *kind);
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST_F(RefConversionTest, MatrixMatchesSpecification) {
    const TypeReadModel& reg = m_ctx.readTypes();
    for (std::size_t i = 0; i < std::size(kAllForms); ++i) {
        for (std::size_t j = 0; j < std::size(kAllForms); ++j) {
            const TypeId from = typeFor(kAllForms[i]);
            const TypeId to = typeFor(kAllForms[j]);
            ASSERT_NE(from, INVALID_TYPE_ID) << refKindLabel(kAllForms[i]);
            ASSERT_NE(to, INVALID_TYPE_ID) << refKindLabel(kAllForms[j]);
            const RefOperationRule actual = refConversionRule(reg, from, to);
            const bool expectedAllowed = kExpectedAllowed[i][j];
            EXPECT_EQ(actual.allowed, expectedAllowed) << refKindLabel(kAllForms[i]) << " -> " << refKindLabel(kAllForms[j]);
            if (!expectedAllowed) {
                EXPECT_NE(actual.diagnostic, RefOpDiagnostic::kNone) << refKindLabel(kAllForms[i]) << " -> " << refKindLabel(kAllForms[j]);
            }
        }
    }
}

TEST_F(RefConversionTest, DiagnosticKeysForDeniedConversions) {
    const TypeReadModel& reg = m_ctx.readTypes();
    const TypeId value = typeFor(std::nullopt);
    const TypeId shared = typeFor(RefType::kShared);
    const TypeId weak = typeFor(RefType::kWeak);
    const TypeId unique = typeFor(RefType::kUnique);
    const TypeId ptr = typeFor(RefType::kPtr);

    EXPECT_EQ(refConversionRule(reg, value, weak).diagnostic, RefOpDiagnostic::kWeakFromValue);
    EXPECT_EQ(refConversionRule(reg, shared, weak).diagnostic, RefOpDiagnostic::kWeakFromShared);
    EXPECT_EQ(refConversionRule(reg, shared, value).diagnostic, RefOpDiagnostic::kCopyRefToValue);
    EXPECT_EQ(refConversionRule(reg, weak, shared).diagnostic, RefOpDiagnostic::kWeakToShared);
    EXPECT_EQ(refConversionRule(reg, unique, unique).diagnostic, RefOpDiagnostic::kCopyUnique);
    EXPECT_EQ(refConversionRule(reg, ptr, shared).diagnostic, RefOpDiagnostic::kMixNativeSmart);
    EXPECT_EQ(refConversionRule(reg, shared, unique).diagnostic, RefOpDiagnostic::kOwnershipMismatch);
    EXPECT_TRUE(refConversionRule(reg, shared, shared).allowed);
    EXPECT_TRUE(refConversionRule(reg, value, shared).allowed);
}

TEST_F(RefConversionTest, NestedPointeeValueWraps) {
    const TypeReadModel& reg = m_ctx.readTypes();
    const TypeId innerShared = typeFor(RefType::kShared);
    const TypeId innerWeak = typeFor(RefType::kWeak);
    const TypeId sharedOfShared = m_types->interner().applyRefType(innerShared, RefType::kShared);
    const TypeId sharedOfWeak = m_types->interner().applyRefType(innerWeak, RefType::kShared);
    const TypeId weakOfWeak = m_types->interner().applyRefType(innerWeak, RefType::kWeak);
    const TypeId unique = typeFor(RefType::kUnique);
    const TypeId sharedOfUnique = m_types->interner().applyRefType(unique, RefType::kShared);
    const TypeId uniqueOfUnique = m_types->interner().applyRefType(unique, RefType::kUnique);
    const TypeId uniqueOfShared = m_types->interner().applyRefType(innerShared, RefType::kUnique);
    ASSERT_NE(sharedOfShared, INVALID_TYPE_ID);
    ASSERT_NE(sharedOfWeak, INVALID_TYPE_ID);
    ASSERT_NE(weakOfWeak, INVALID_TYPE_ID);
    ASSERT_NE(sharedOfUnique, INVALID_TYPE_ID);
    ASSERT_NE(uniqueOfUnique, INVALID_TYPE_ID);
    ASSERT_NE(uniqueOfShared, INVALID_TYPE_ID);

    // `shared<shared<T>> := s`, `shared<weak<T>> := w`: источник — ЗНАЧЕНИЕ-элемент, value-wrap.
    EXPECT_TRUE(isRefValueWrapConversion(reg, innerShared, sharedOfShared));
    EXPECT_TRUE(isRefValueWrapConversion(reg, innerWeak, sharedOfWeak));
    EXPECT_TRUE(refConversionRule(reg, innerShared, sharedOfShared).allowed);
    EXPECT_TRUE(refConversionRule(reg, innerWeak, sharedOfWeak).allowed);
    // `unique<shared<T>> := s` — value-wrap копируемого значения в unique-обёртку.
    EXPECT_TRUE(refConversionRule(reg, innerShared, uniqueOfShared).allowed);
    // `weak<weak<T>> := w` — weak из значения запрещён (weak создаётся только `&? shared`).
    const RefOperationRule weakOfWeakRule = refConversionRule(reg, innerWeak, weakOfWeak);
    EXPECT_FALSE(weakOfWeakRule.allowed);
    EXPECT_EQ(weakOfWeakRule.diagnostic, RefOpDiagnostic::kWeakFromValue);
    // `unique` move-only: неявный value-wrap в другую обёртку запрещён (иначе C++-копия deleted).
    EXPECT_FALSE(isRefValueWrapConversion(reg, unique, sharedOfUnique));
    EXPECT_FALSE(isRefValueWrapConversion(reg, unique, uniqueOfUnique));
    EXPECT_EQ(refConversionRule(reg, unique, sharedOfUnique).diagnostic, RefOpDiagnostic::kOwnershipMismatch);
    EXPECT_EQ(refConversionRule(reg, unique, uniqueOfUnique).diagnostic, RefOpDiagnostic::kCopyUnique);

    // `T&` как значение: `ref<shared<T>>` → `shared<T>` (копия хендла) разрешена;
    // `ref<unique<T>>` → `unique<T>` — запрещена (unique move-only).
    const TypeId refOfShared = m_types->interner().applyRefType(innerShared, RefType::kRef);
    const TypeId refOfUnique = m_types->interner().applyRefType(unique, RefType::kRef);
    EXPECT_TRUE(refConversionRule(reg, refOfShared, innerShared).allowed);
    const RefOperationRule copyUniqueFromRef = refConversionRule(reg, refOfUnique, unique);
    EXPECT_FALSE(copyUniqueFromRef.allowed);
    EXPECT_EQ(copyUniqueFromRef.diagnostic, RefOpDiagnostic::kCopyUnique);
}

TEST_F(RefConversionTest, LockMismatchDenied) {
    TypeSystem& reg = *m_types;
    const TypeId int32 = reg.read().getType("Int32");
    const TypeId mutex = reg.read().getType("AccessMutex");
    const TypeId rw = reg.read().getType("AccessRwMutex");
    ASSERT_NE(mutex, INVALID_TYPE_ID);
    ASSERT_NE(rw, INVALID_TYPE_ID);
    const QualType base = QualType::fromTypeId(int32);
    const TypeId plain = reg.interner().applyRefType(base, RefType::kShared).getTypeId();
    const TypeId withMutex = reg.interner().applyRefType(base, RefType::kShared, INVALID_TYPE_ID, mutex).getTypeId();
    const TypeId withRw = reg.interner().applyRefType(base, RefType::kShared, INVALID_TYPE_ID, rw).getTypeId();
    const TypeReadModel& model = m_ctx.readTypes();

    EXPECT_EQ(effectiveLockOf(reg.read().store(), plain), INVALID_TYPE_ID);
    EXPECT_EQ(effectiveLockOf(reg.read().store(), withMutex), mutex);
    EXPECT_TRUE(refConversionRule(model, withMutex, withMutex).allowed);

    const RefOperationRule toPlain = refConversionRule(model, withMutex, plain);
    EXPECT_FALSE(toPlain.allowed);
    EXPECT_EQ(toPlain.diagnostic, RefOpDiagnostic::kLockMismatch);
    const RefOperationRule mutexToRw = refConversionRule(model, withMutex, withRw);
    EXPECT_FALSE(mutexToRw.allowed);
    EXPECT_EQ(mutexToRw.diagnostic, RefOpDiagnostic::kLockMismatch);
}

} // namespace
} // namespace trust
