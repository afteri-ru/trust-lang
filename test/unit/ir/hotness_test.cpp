// test/unit/ir/hotness_test.cpp
// Модель горячести (read-model `FlowAnalyses`): подсказки `@[hot@]`/`@[cold@]`, цикл CFG → горячая
// функция, детерминизм повторного построения.
#include "ir/hotness.hpp"

#include "ast/nodes/decl_nodes.hpp"
#include "attrs/attr_pool.hpp"

#include <gtest/gtest.h>

namespace trust::flow {
namespace {

TEST(Hotness, HintsAndDefault) {
    HotnessModel model;
    FuncDecl func("f");
    EXPECT_FALSE(model.isHotFunction(&func));
    EXPECT_FALSE(model.isColdFunction(&func));
    model.markHot(&func);
    EXPECT_TRUE(model.isHotFunction(&func));
    model.markCold(&func);
    EXPECT_TRUE(model.isColdFunction(&func));
}

TEST(Hotness, LoopIsHotAndDeterministic) {
    FuncDecl func("f");
    MirModule mir;
    MirFunction function;
    function.func = &func;
    const std::size_t kEntry = 0;
    const std::size_t kBody = 1;
    const std::size_t kExit = 2;
    function.cfg.entry = kEntry;
    function.cfg.exit = kExit;
    function.cfg.blocks.resize(3);
    function.cfg.blocks[kEntry].id = kEntry;
    function.cfg.blocks[kEntry].successors.push_back({EdgeKind::Normal, kBody});
    function.cfg.blocks[kBody].id = kBody;
    function.cfg.blocks[kBody].successors.push_back({EdgeKind::Normal, kBody}); // обратное ребро
    function.cfg.blocks[kBody].successors.push_back({EdgeKind::Normal, kExit});
    function.cfg.blocks[kExit].id = kExit;
    mir.functions.push_back(function);

    AttrPool attrs;
    const HotnessModel first = computeHotness(mir, attrs, {});
    EXPECT_TRUE(first.isHotFunction(&func));

    const HotnessModel second = computeHotness(mir, attrs, {});
    EXPECT_EQ(second.isHotFunction(&func), first.isHotFunction(&func));
}

TEST(Hotness, NoLoopNoHintIsNotHot) {
    FuncDecl func("g");
    MirModule mir;
    MirFunction function;
    function.func = &func;
    function.cfg.entry = 0;
    function.cfg.exit = 1;
    function.cfg.blocks.resize(2);
    function.cfg.blocks[0].id = 0;
    function.cfg.blocks[0].successors.push_back({EdgeKind::Normal, 1});
    function.cfg.blocks[1].id = 1;
    mir.functions.push_back(function);

    AttrPool attrs;
    const HotnessModel model = computeHotness(mir, attrs, {});
    EXPECT_FALSE(model.isHotFunction(&func));
    EXPECT_FALSE(model.isColdFunction(&func));
}

} // namespace
} // namespace trust::flow
