// test/unit/types/exception_hierarchy_test.cpp
// Объявленная C++-иерархия исключений: `isSubtypeOf` видит базы нативных классов
// (`std::out_of_range <: std::logic_error <: std::exception`) и базис builtin-`Error` через overlay.
#include "session/context.hpp"
#include "types/inheritance.hpp"
#include "types/type_read.hpp"
#include "types/type_subtype.hpp"
#include "types/type_system.hpp"
#include "types/visibility.hpp"
#include "gtest/gtest.h"

#include <memory>
#include <string_view>
#include <vector>

namespace trust {
namespace {

class ExceptionHierarchyFixture : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;

    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    [[nodiscard]] TypeId builtin(std::string_view name) { return m_types->read().getType(name); }
    [[nodiscard]] TypeId native(std::string_view name) { return m_types->registrar().registerNativeClass(name, {}); }

    void setBases(TypeId type, std::vector<TypeId> bases) {
        std::vector<BaseClass> declared;
        declared.reserve(bases.size());
        for (TypeId base : bases) {
            declared.push_back(BaseClass{base, Visibility::Public, false});
        }
        m_types->registrar().setBaseClasses(type, std::move(declared));
    }

    [[nodiscard]] bool subset(TypeId sub, TypeId root) { return isSubtypeOf(m_types->read(), sub, root); }
};

TEST_F(ExceptionHierarchyFixture, CppBaseTraversalOnNativeExceptions) {
    const TypeId exc = builtin("std::exception");
    ASSERT_NE(exc, INVALID_TYPE_ID);
    const TypeId logic = native("logic_error");
    const TypeId runtime = native("runtime_error");
    const TypeId oor = native("out_of_range");
    const TypeId range = native("range_error");
    setBases(logic, {exc});
    setBases(runtime, {exc});
    setBases(oor, {logic});
    setBases(range, {runtime});

    EXPECT_TRUE(subset(oor, logic));
    EXPECT_TRUE(subset(oor, exc)); // транзитивно через logic_error
    EXPECT_FALSE(subset(oor, runtime));
    EXPECT_TRUE(subset(range, runtime));
    EXPECT_FALSE(subset(range, logic));
    EXPECT_TRUE(subset(logic, exc));
}

} // namespace
} // namespace trust