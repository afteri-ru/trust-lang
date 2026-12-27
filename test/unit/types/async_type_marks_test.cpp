// test/unit/types/async_type_marks_test.cpp
// Метки «асинхронного вида» объявлений типов: `@[coroutine@]` (frame-тип) и `@[awaitable@]`.
// Единственный владелец — TypeSystem; производные (ожидаемость, тип результата) читаются только
// через awaitedTypeOf, поэтому тесты фиксируют и lookup с инстанциации/алиаса, и reset().

#include "support/cpp_facts_test_util.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"

#include "gtest/gtest.h"

#include <memory>

namespace trust {
namespace {

class AsyncTypeMarksFixture : public ::testing::Test {
  protected:
    Context m_ctx;
    std::unique_ptr<TypeSystem> m_types;
    TargetContract m_target;

    void SetUp() override {
        m_types = std::make_unique<TypeSystem>(m_ctx.diag(), m_ctx.opts());
        m_ctx.setTypes(m_types.get());
        test::installTargetFacts(m_ctx, m_target);
    }

    [[nodiscard]] TypeId voidType() { return m_types->read().getType(type::Void); }
    [[nodiscard]] TypeId int32Type() { return m_types->read().getType(type::Int32); }
};

// Frame-тип: метка стоит на абстрактном шаблоне, а запрос приходит с инстанциации. Ожидаемость —
// отдельный факт (capability `awaitable`): `AsyncTask` = `@[coroutine(awaitable)@]`.
TEST_F(AsyncTypeMarksFixture, FrameTemplateInstance) {
    TypeSystem& reg = *m_types;
    const TypeId taskTemplate = test::registerNativeTemplateFacts(reg, m_target, "AsyncTask", "trust::Task", {}, "@stdlib/async/task.hpp");
    ASSERT_NE(taskTemplate, INVALID_TYPE_ID);
    reg.markCoroutineFrameType(taskTemplate);
    reg.markAwaitableType(taskTemplate);

    const TypeId task = reg.interner().getOrCreateNativeTemplateType(taskTemplate, {int32Type()});
    ASSERT_NE(task, INVALID_TYPE_ID);

    EXPECT_TRUE(reg.isCoroutineFrameType(task));
    EXPECT_TRUE(reg.isAwaitableType(task));
    EXPECT_FALSE(reg.isYieldableFrameType(task));
    EXPECT_EQ(reg.awaitedTypeOf(task), int32Type());

    // Сам абстрактный шаблон — тоже frame-тип (метка поставлена на нём).
    EXPECT_TRUE(reg.isCoroutineFrameType(taskTemplate));
}

// Frame БЕЗ возможностей: кадр есть, но его нельзя ни await-ить, ни yield-ить (ожидаемость не
// производна от frame-типа — иначе генераторы ошибочно допускались бы как операнд `co_await`).
TEST_F(AsyncTypeMarksFixture, FrameWithoutCapabilities) {
    TypeSystem& reg = *m_types;
    const TypeId frameTemplate = test::registerNativeTemplateFacts(reg, m_target, "BareFrame", "trust::BareFrame");
    ASSERT_NE(frameTemplate, INVALID_TYPE_ID);
    reg.markCoroutineFrameType(frameTemplate);

    const TypeId frame = reg.interner().getOrCreateNativeTemplateType(frameTemplate, {int32Type()});
    ASSERT_NE(frame, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.isCoroutineFrameType(frame));
    EXPECT_FALSE(reg.isAwaitableType(frame));
    EXPECT_FALSE(reg.isYieldableFrameType(frame));
    EXPECT_EQ(reg.frameResultTypeOf(frame), int32Type());
    EXPECT_EQ(reg.awaitedTypeOf(frame), INVALID_TYPE_ID);
}

// Frame с протоколом потока (`@[coroutine(yieldable)@]`): yield разрешён, await — нет.
TEST_F(AsyncTypeMarksFixture, YieldableFrameIsNotAwaitable) {
    TypeSystem& reg = *m_types;
    const TypeId generatorTemplate = test::registerNativeTemplateFacts(reg, m_target, "AsyncGenerator", "trust::AsyncGenerator");
    ASSERT_NE(generatorTemplate, INVALID_TYPE_ID);
    reg.markCoroutineFrameType(generatorTemplate, FrameProtocol::Sequence);

    const TypeId generator = reg.interner().getOrCreateNativeTemplateType(generatorTemplate, {int32Type()});
    ASSERT_NE(generator, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.isCoroutineFrameType(generator));
    EXPECT_TRUE(reg.isYieldableFrameType(generator));
    EXPECT_FALSE(reg.isAwaitableType(generator));
    EXPECT_EQ(reg.frameResultTypeOf(generator), int32Type());
    EXPECT_EQ(reg.awaitedTypeOf(generator), INVALID_TYPE_ID);
}

// Awaitable-ШАБЛОН (без метки frame-типа): ожидаем, но не frame-тип; результат — типовой аргумент 0.
TEST_F(AsyncTypeMarksFixture, AwaitableTemplateInstance) {
    TypeSystem& reg = *m_types;
    const TypeId awaiterTemplate = test::registerNativeTemplateFacts(reg, m_target, "LocalAwaiter", "trust::LocalAwaiter");
    ASSERT_NE(awaiterTemplate, INVALID_TYPE_ID);
    reg.markAwaitableType(awaiterTemplate);

    const TypeId awaiter = reg.interner().getOrCreateNativeTemplateType(awaiterTemplate, {int32Type()});
    ASSERT_NE(awaiter, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.isAwaitableType(awaiter));
    EXPECT_FALSE(reg.isCoroutineFrameType(awaiter));
    EXPECT_EQ(reg.awaitedTypeOf(awaiter), int32Type());
}

// Не-frame awaitable (awaiter-объект): результата нет — awaitedTypeOf даёт Void.
TEST_F(AsyncTypeMarksFixture, AwaitableClassWithoutResult) {
    TypeSystem& reg = *m_types;
    const TypeId locker = test::registerNativeClassFacts(reg, m_target, "MutexLocker", "trust::AsyncMutex::LockAwaiter");
    ASSERT_NE(locker, INVALID_TYPE_ID);
    reg.markAwaitableType(locker);

    EXPECT_TRUE(reg.isAwaitableType(locker));
    EXPECT_FALSE(reg.isCoroutineFrameType(locker));
    EXPECT_EQ(reg.frameResultTypeOf(locker), INVALID_TYPE_ID);
    EXPECT_EQ(reg.awaitedTypeOf(locker), voidType());
}

// Builtin `Awaitable` — язык-маркер awaiter-объекта: ожидаем, результата нет, frame-типом не является.
TEST_F(AsyncTypeMarksFixture, BuiltinAwaitableMarker) {
    TypeSystem& reg = *m_types;
    const TypeId awaitable = reg.read().getType(type_category::Awaitable);

    EXPECT_TRUE(reg.isAwaitableType(awaitable));
    EXPECT_FALSE(reg.isCoroutineFrameType(awaitable));
    EXPECT_EQ(reg.awaitedTypeOf(awaitable), voidType());
}

// Алиас frame-типа наследует все три метки (поиск идёт по цели после desugaring).
TEST_F(AsyncTypeMarksFixture, AliasOfFrameInstance) {
    TypeSystem& reg = *m_types;
    const TypeId taskTemplate = test::registerNativeTemplateFacts(reg, m_target, "AsyncTask", "trust::Task");
    ASSERT_NE(taskTemplate, INVALID_TYPE_ID);
    reg.markCoroutineFrameType(taskTemplate);
    reg.markAwaitableType(taskTemplate);
    const TypeId task = reg.interner().getOrCreateNativeTemplateType(taskTemplate, {int32Type()});

    const TypeId alias = reg.registrar().registerType("MyTask", task);
    ASSERT_NE(alias, INVALID_TYPE_ID);
    EXPECT_TRUE(reg.isCoroutineFrameType(alias));
    EXPECT_TRUE(reg.isAwaitableType(alias));
    EXPECT_EQ(reg.awaitedTypeOf(alias), int32Type());
}

// Тип без метки не является ни frame-, ни awaitable-типом: awaitedTypeOf — INVALID (не Void!),
// чтобы вызывающий обязан был выдать диагностику, а не молча получить «пустой» результат.
TEST_F(AsyncTypeMarksFixture, UnmarkedTypeIsNeither) {
    TypeSystem& reg = *m_types;
    EXPECT_FALSE(reg.isCoroutineFrameType(int32Type()));
    EXPECT_FALSE(reg.isAwaitableType(int32Type()));
    EXPECT_EQ(reg.awaitedTypeOf(int32Type()), INVALID_TYPE_ID);
}

// Метки — состояние прогона: reset() очищает ВСЕ три факта (как @[dependent@]-метки).
TEST_F(AsyncTypeMarksFixture, ResetClearsMarks) {
    TypeSystem& reg = *m_types;
    const TypeId awaitable = test::registerNativeClassFacts(reg, m_target, "Locker", "trust::Locker");
    ASSERT_NE(awaitable, INVALID_TYPE_ID);
    reg.markAwaitableType(awaitable);
    reg.markCoroutineFrameType(awaitable, FrameProtocol::Sequence);
    ASSERT_TRUE(reg.isAwaitableType(awaitable));
    ASSERT_TRUE(reg.isCoroutineFrameType(awaitable));
    ASSERT_TRUE(reg.isYieldableFrameType(awaitable));

    reg.reset();
    EXPECT_FALSE(reg.isCoroutineFrameType(awaitable));
    EXPECT_FALSE(reg.isAwaitableType(awaitable));
    EXPECT_FALSE(reg.isYieldableFrameType(awaitable));
}

} // namespace
} // namespace trust