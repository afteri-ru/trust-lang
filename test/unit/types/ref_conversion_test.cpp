// test/unit/types/ref_conversion_test.cpp
// R64: единый вход конверсии в позиции (`refConversionRule`) — полная матрица `RefType x RefType`
// согласована с таблицей `RefType x операция` и владельцем оси/ковариантности.

#include "types/type/ref_conversion.hpp"
#include "types/type/ref_operation.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <array>
#include <memory>

namespace trust {
namespace {

constexpr std::array<RefType, 11> kAllKinds = {
#define TRUST_REF_CONVERSION_TEST_KIND(kind, name, value, cpp) RefType::kind,
    TRUST_REF_TYPE_TYPES(TRUST_REF_CONVERSION_TEST_KIND)
#undef TRUST_REF_CONVERSION_TEST_KIND
};

// Спецификация конверсии в позиции (строки — `from`, столбцы — `to`, порядок `kAllKinds`):
// value↔ref следует конвертации значения/ref-вида, ref↔ref — совместимости оси/владельца
// (view-виды и умные виды не смешиваются; weak не становится shared; unique не копируется).
// Таблица записана ЛИТЕРАЛЬНО, независимо от реализации `refConversionRule`.
constexpr bool kExpectedAllowed[11][11] = {
    //             val    sh     wk     un     ptr    mptr   ref    rref   ptrptr lock   dep
    /* value   */ {true, true, false, true, true, true, true, true, true, true, true},
    /* shared  */ {false, true, false, false, false, false, false, false, false, false, false},
    /* weak    */ {false, false, true, false, false, false, false, false, false, false, false},
    /* unique  */ {false, false, false, false, false, false, false, false, false, false, false},
    /* ptr     */ {false, false, false, false, true, false, true, true, true, false, true},
    /* mptr    */ {false, false, false, false, false, true, false, false, false, false, false},
    /* ref     */ {true, false, false, false, true, false, true, true, true, false, true},
    /* rref    */ {false, false, false, false, true, false, true, true, true, false, true},
    /* ptrptr  */ {false, false, false, false, true, false, true, true, true, false, true},
    /* locker  */ {false, false, false, false, false, false, false, false, false, true, false},
    /* depend  */ {true, false, false, false, true, false, true, true, true, false, true},
};

class RefConversionTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    TypeId typeFor(RefType kind) {
        TypeSystem& reg = *m_types;
        const TypeId base = reg.read().getType("Int32");
        if (kind == RefType::kValue) {
            return base;
        }
        if (kind == RefType::kMptr) {
            return reg.interner().getOrCreateMemberPointerType(base, base);
        }
        return reg.interner().applyRefType(base, kind);
    }

    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

TEST_F(RefConversionTest, MatrixMatchesSpecification) {
    const TypeReadModel& reg = m_ctx.readTypes();
    for (const RefType fromKind : kAllKinds) {
        for (const RefType toKind : kAllKinds) {
            const TypeId from = typeFor(fromKind);
            const TypeId to = typeFor(toKind);
            ASSERT_NE(from, INVALID_TYPE_ID) << refTypeName(fromKind);
            ASSERT_NE(to, INVALID_TYPE_ID) << refTypeName(toKind);
            const RefOperationRule actual = refConversionRule(reg, from, to);
            const bool expectedAllowed = kExpectedAllowed[static_cast<int>(fromKind)][static_cast<int>(toKind)];
            EXPECT_EQ(actual.allowed, expectedAllowed) << refTypeName(fromKind) << " -> " << refTypeName(toKind);
            if (!expectedAllowed) {
                EXPECT_NE(actual.diagnostic, RefOpDiagnostic::kNone) << refTypeName(fromKind) << " -> " << refTypeName(toKind);
            }
        }
    }
}

TEST_F(RefConversionTest, DiagnosticKeysForDeniedConversions) {
    const TypeReadModel& reg = m_ctx.readTypes();
    const TypeId value = typeFor(RefType::kValue);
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
}

} // namespace
} // namespace trust
