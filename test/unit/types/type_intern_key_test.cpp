// test/unit/types/type_intern_key_test.cpp
// Исчерпывающий TypeKey::tag (structuralKeyTag): поля идентичности, которые не являются
// type-детьми (NativeTemplateTag::templateOf, TemplateValueTag::literal), входят в ключ.
#include "type_registry_fixture.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

#include "gtest/gtest.h"

#include <vector>

namespace trust {
namespace {

class TypeInternKeyTest : public test::TypeSystemFixture {};

TEST_F(TypeInternKeyTest, NonTypeIdentityFieldsArePartOfKey) {
    TypeSystem& reg = types();
    const TypeId i32 = reg.read().getType(type::Int32);

    // Абстрактный шаблон (NativeTemplateTag.templateOf) — поле идентичности, а не type-ребёнок:
    // `Optional<Int32>` != `Vector<Int32>` при одинаковых аргументах.
    const TypeId optTpl = reg.read().getType(type_category::Optional);
    const TypeId vecTpl = reg.read().getType(type::Vector);
    const TypeId optI = reg.interner().getOrCreateNativeTemplateType(optTpl, {i32});
    const TypeId vecI = reg.interner().getOrCreateNativeTemplateType(vecTpl, {i32});
    EXPECT_NE(optI, vecI);
    EXPECT_EQ(optI, reg.interner().getOrCreateNativeTemplateType(optTpl, {i32}));

    // VALUE-аргумент шаблона (TemplateValueTag::literal) входит в ключ: `Array<Int32, 3>` != `Array<Int32, 4>`.
    const TypeId a3 = reg.interner().getOrCreateArrayType(i32, {3});
    const TypeId a4 = reg.interner().getOrCreateArrayType(i32, {4});
    EXPECT_NE(a3, a4);
    EXPECT_EQ(a3, reg.interner().getOrCreateArrayType(i32, {3}));
}

} // namespace
} // namespace trust
