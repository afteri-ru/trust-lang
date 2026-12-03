// test/unit/semantic/var_hierarchy_inference_test.cpp
// Вывод типа ПЕРЕМЕННОЙ при несовместимых записях — политика представления значения: by-value
// хранилище не уже объединения наблюдаемых типов. Иерархия записей НЕ сводится к базе (срезка
// при копировании), поэтому тип не выводится — требуется явная аннотация. Несравнимые
// категории по-прежнему дают замкнутый набор-значение (variant).
#include "pipeline/pipeline.hpp"
#include "session/context.hpp"

#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "utils/utils.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <sstream>
#include <string>
#include <string_view>

namespace trust {
namespace {

class VarHierarchyInferenceTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_stream.str("");
        m_prev_err = setErrs(&m_stream);
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
    }

    void TearDown() override { setErrs(m_prev_err); }

    int run(std::string_view src) {
        m_ctx.diag().clear();
        const MapperFile file = m_ctx.source().addSource("test.src", std::string(src), true);
        PipelineOpts opts;
        Pipeline pipeline(m_ctx, opts);
        (void)pipeline.run(RunRequest::analysis(), file);
        return m_ctx.diag().errorCount();
    }

    [[nodiscard]] std::string msgs() const { return m_stream.str(); }

    std::ostream* m_prev_err = nullptr;
    std::ostringstream m_stream;
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
};

constexpr std::string_view kRecords = ":Base ::= :Class{ b:Int32 := 0; };\n"
                                      ":Derived ::= :Base{ d:Int32 := 0; };\n";

TEST_F(VarHierarchyInferenceTest, BaseThenDerivedRequiresExplicitAnnotation) {
    const std::string src = std::string(kRecords) + "pick():Int32 := {\n"
                                                    "    v := _;\n"
                                                    "    v = Base();\n"
                                                    "    v = Derived();\n"
                                                    "    @return 0;\n"
                                                    "};\n";
    EXPECT_GT(run(src), 0);
    EXPECT_NE(msgs().find("no single by-value representation"), std::string::npos) << msgs();
}

TEST_F(VarHierarchyInferenceTest, DerivedThenBaseRequiresExplicitAnnotation) {
    const std::string src = std::string(kRecords) + "pick():Int32 := {\n"
                                                    "    v := _;\n"
                                                    "    v = Derived();\n"
                                                    "    v = Base();\n"
                                                    "    @return 0;\n"
                                                    "};\n";
    EXPECT_GT(run(src), 0);
    EXPECT_NE(msgs().find("no single by-value representation"), std::string::npos) << msgs();
}

TEST_F(VarHierarchyInferenceTest, IncomparableValueTypesStillFormClosedSet) {
    const std::string src = "pick():Int32 := {\n"
                            "    v := _;\n"
                            "    v = 1;\n"
                            "    v = 2.5;\n"
                            "    @return 0;\n"
                            "};\n";
    EXPECT_EQ(run(src), 0) << msgs();
}

} // namespace
} // namespace trust