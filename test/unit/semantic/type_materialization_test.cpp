// test/unit/semantic/type_materialization_test.cpp
// D4/[fact.single-derivation]: единый вход материализации `IdentName::resolvedTypeId` — ровно одна запись, повтор
// с иной identity или невалидный TypeId — ICE.

#include "semantic/core/type_materialization.hpp"

#include "ast/ident_name.hpp"
#include "utils/ice.hpp"

#include "gtest/gtest.h"

namespace trust {
namespace {

TEST(TypeMaterializationTest, WritesOnceAndIdempotent) {
    IdentName ident("T");
    EXPECT_EQ(ident.resolvedTypeId, INVALID_TYPE_ID);
    materializeResolvedTypeId(ident, TypeId::fromRaw(1));
    EXPECT_EQ(ident.resolvedTypeId, TypeId::fromRaw(1));
    materializeResolvedTypeId(ident, TypeId::fromRaw(1)); // тот же факт — идемпотентно
    EXPECT_EQ(ident.resolvedTypeId, TypeId::fromRaw(1));
    EXPECT_THROW(materializeResolvedTypeId(ident, TypeId::fromRaw(2)), trust::ice::InternalCompilerError);
    EXPECT_EQ(ident.resolvedTypeId, TypeId::fromRaw(1));
}

TEST(TypeMaterializationTest, InvalidTypeIdRejected) {
    IdentName ident("T");
    EXPECT_THROW(materializeResolvedTypeId(ident, INVALID_TYPE_ID), trust::ice::InternalCompilerError);
    EXPECT_EQ(ident.resolvedTypeId, INVALID_TYPE_ID);
}

} // namespace
} // namespace trust
