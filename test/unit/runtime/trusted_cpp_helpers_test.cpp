#include "trusted-cpp.hpp"
#include "trusted-cpp-sync.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>

// Helper-API умных ссылок: владение выражается std::shared_ptr/std::weak_ptr/std::unique_ptr,
// trust-слой даёт проверяемые операции (checked_deref, lock/lock_const, weak_upgrade, to_shared/to_unique,
// единые фабрики владельца ref_from_*/OwnerFactory, shared_downcast/shared_upcast/weak_downcast,
// adopt shared_adopt/unique_adopt).

using namespace trust;

namespace {
struct Base {
    virtual ~Base() = default;
    virtual int kind() const { return 1; }
    int value = 10;
};
struct Derived : Base {
    int kind() const override { return 7; }
};
struct CountDeleter {
    int* counter = nullptr;
    void operator()(int* ptr) const {
        if (counter) {
            ++*counter;
        }
        delete ptr;
    }
};
} // namespace

TEST(TrustedCppHelpers, CheckedDerefValidatesNull) {
    int value = 5;
    EXPECT_EQ(&checked_deref(&value), &value);
    EXPECT_THROW((void)checked_deref(static_cast<int*>(nullptr)), std::runtime_error);
    int* nullInner = nullptr;
    int** pptrNull = &nullInner;
    EXPECT_THROW((void)checked_deref(pptrNull), std::runtime_error);
}

TEST(TrustedCppHelpers, LockerGuardAndNullChecks) {
    auto sp = std::make_shared<int>(41);
    {
        auto g = lock(sp);
        static_assert(!std::is_const_v<std::remove_reference_t<decltype(*g)>>);
        static_assert(std::is_assignable_v<decltype(*g), int>);
        EXPECT_TRUE(static_cast<bool>(g));
        EXPECT_EQ(g.get(), 41);
        *g = 42;
    }
    const auto csp = std::make_shared<int>(7);
    {
        auto g = lock_const(csp);
        using GuardRef = std::remove_reference_t<decltype(*g)>;
        static_assert(std::is_const_v<GuardRef> && "lock_const must yield const V&");
        static_assert(!std::is_assignable_v<decltype(*g), int> && "lock_const must forbid writes");
        EXPECT_TRUE(static_cast<bool>(g));
        EXPECT_EQ(*g, 7);
    }
    std::shared_ptr<int> empty;
    EXPECT_THROW((void)lock(empty), std::runtime_error);
    EXPECT_THROW((void)lock_const(empty), std::runtime_error);
    EXPECT_FALSE(try_lock(empty).has_value());
    EXPECT_TRUE(try_lock(sp).has_value());
    EXPECT_TRUE(try_lock_const(csp).has_value());
}

TEST(TrustedCppHelpers, WeakUpgradePlain) {
    auto sp = std::make_shared<int>(9);
    std::weak_ptr<int> weak = sp;
    auto up = weak_upgrade(weak);
    ASSERT_TRUE(up != nullptr);
    EXPECT_EQ(up.get(), sp.get());
    up.reset();
    sp.reset();
    EXPECT_TRUE(weak_upgrade(weak) == nullptr);
}

TEST(TrustedCppHelpers, UnifiedOwnerFactoriesAndCovariance) {
    auto v = ref_from_value<std::shared_ptr<int>>(12);
    ASSERT_TRUE(v != nullptr);
    EXPECT_EQ(*v, 12);

    auto e = ref_from_emplace<std::shared_ptr<std::pair<int, int>>>(3, 4);
    EXPECT_EQ(e->first, 3);
    EXPECT_EQ(e->second, 4);

    auto b = ref_from_value<std::shared_ptr<Base>>(Derived{});
    ASSERT_TRUE(b != nullptr);
    EXPECT_EQ(b->kind(), 7); // фактический тип сохранён

    auto b2 = ref_from_emplace_as<std::shared_ptr<Base>, Derived>();
    EXPECT_EQ(b2->kind(), 7);

    auto u = ref_from_value<std::unique_ptr<int>>(8);
    ASSERT_TRUE(u != nullptr);
    EXPECT_EQ(*u, 8);

    using SyncBaseV = AccessShared<Base, AccessMutex>;
    SyncBaseV syncValue = ref_from_value<SyncBaseV>(Derived{});
    EXPECT_EQ(syncValue.lock()->kind(), 7); // guarded-фабрика сохраняет динамический тип
    SyncBaseV syncEmplace = ref_from_emplace_as<SyncBaseV, Derived>();
    EXPECT_EQ(syncEmplace.lock()->kind(), 7);
}

TEST(TrustedCppHelpers, SharedCastHelpers) {
    std::shared_ptr<Base> base = std::make_shared<Derived>();
    auto down = shared_downcast<Derived>(base);
    ASSERT_TRUE(down != nullptr);
    EXPECT_EQ(down->kind(), 7);
    auto up = shared_upcast<Base>(down);
    EXPECT_EQ(up.get(), base.get());

    std::weak_ptr<Base> weak = base;
    auto weakDown = weak_downcast<Derived>(weak);
    ASSERT_TRUE(weakDown != nullptr);
    EXPECT_EQ(weakDown->kind(), 7);
    weakDown.reset();
    up.reset();
    down.reset();
    base.reset();
    EXPECT_EQ(weak_downcast<Derived>(weak), nullptr);
}

TEST(TrustedCppHelpers, SharedAdoptUsesDeleter) {
    int deleted = 0;
    auto owner = shared_adopt<int>(new int(5), CountDeleter{&deleted});
    ASSERT_TRUE(owner != nullptr);
    EXPECT_EQ(*owner, 5);
    owner.reset();
    EXPECT_EQ(deleted, 1);
    EXPECT_TRUE(shared_adopt<int>(static_cast<int*>(nullptr), CountDeleter{&deleted}) == nullptr);
}

TEST(TrustedCppHelpers, UniqueMakeAndAdopt) {
    auto u = std::make_unique<int>(8);
    ASSERT_TRUE(u != nullptr);
    EXPECT_EQ(*u, 8);

    int deleted = 0;
    auto adopted = unique_adopt<int>(new int(6), CountDeleter{&deleted});
    ASSERT_TRUE(adopted != nullptr);
    EXPECT_EQ(*adopted, 6);
    adopted.reset();
    EXPECT_EQ(deleted, 1);
}

TEST(TrustedCppHelpers, OwnershipConversions) {
    auto shared = to_shared(std::make_unique<int>(13));
    ASSERT_TRUE(shared != nullptr);
    EXPECT_EQ(*shared, 13);

    auto unique = to_unique(std::move(shared));
    ASSERT_TRUE(unique != nullptr);
    EXPECT_EQ(*unique, 13);
    EXPECT_TRUE(shared == nullptr);

    EXPECT_THROW((void)to_unique(std::shared_ptr<int>()), std::runtime_error);
    auto alias = shared;
    auto other = to_shared(std::make_unique<int>(1));
    alias = other;
    EXPECT_THROW((void)to_unique(std::move(other)), std::runtime_error); // два владельца
}

TEST(TrustedCppHelpers, SyncTimeoutParsingAndFallback) {
    SyncTimeoutType parsed = SyncTimeoutNoWait;
    EXPECT_TRUE(runtime::parseSyncDuration("5", parsed));
    EXPECT_EQ(parsed, std::chrono::seconds(5));
    EXPECT_TRUE(runtime::parseSyncDuration("250ms", parsed));
    EXPECT_EQ(parsed, std::chrono::milliseconds(250));
    EXPECT_TRUE(runtime::parseSyncDuration("3s", parsed));
    EXPECT_EQ(parsed, std::chrono::seconds(3));
    EXPECT_FALSE(runtime::parseSyncDuration("", parsed));
    EXPECT_FALSE(runtime::parseSyncDuration("abc", parsed));
    EXPECT_EQ(runtime::syncTimeoutFromString("250ms", SyncTimeoutDeadlock), std::chrono::milliseconds(250));
    EXPECT_EQ(runtime::syncTimeoutFromString("bad", SyncTimeoutDeadlock), SyncTimeoutDeadlock);
}

TEST(TrustedCppHelpers, GuardedWeakTryLockAndAllocEmplace) {
    using V = AccessShared<int, AccessMutex>;
    V strong = V::from_emplace_with_alloc(std::allocator<int>{}, 33);
    Weak<V> weak = strong.weak();
    {
        auto guard = weak.try_lock();
        ASSERT_TRUE(guard.has_value());
        EXPECT_EQ(**guard, 33);
    }
    {
        auto const_guard = weak.try_lock_const();
        ASSERT_TRUE(const_guard.has_value());
        EXPECT_EQ(**const_guard, 33);
    }
    strong.reset();
    EXPECT_FALSE(weak.try_lock().has_value());
    EXPECT_FALSE(weak.try_lock_const().has_value());
}

TEST(TrustedCppHelpers, GuardedLockOnEmptyThrows) {
    using V = AccessShared<int, AccessMutex>;
    V empty;
    EXPECT_THROW((void)empty.lock(), std::runtime_error);
    EXPECT_THROW((void)empty.lock_const(), std::runtime_error);
}

TEST(TrustedCppHelpers, GuardedWeakUpgradeAndLock) {
    using V = AccessShared<int, AccessMutex>;
    V strong = V::from_value(21);
    Weak<V> weak = strong.weak();
    EXPECT_TRUE(weak.has_value());
    {
        auto up = weak_upgrade(weak);
        EXPECT_EQ(up.get_shared().cell.get(), strong.get_shared().cell.get());
    }
    {
        auto g = lock(strong);
        EXPECT_EQ(*g, 21);
    }
    {
        auto gc = lock_const(strong);
        static_assert(std::is_const_v<std::remove_reference_t<decltype(*gc)>> && "guarded lock_const must yield const V&");
        static_assert(!std::is_assignable_v<decltype(*gc), int> && "guarded lock_const must forbid writes");
        EXPECT_EQ(*gc, 21);
    }
    {
        auto gw = lock(weak);
        EXPECT_EQ(*gw, 21);
    }
    strong.reset();
    EXPECT_FALSE(weak.has_value());
    // Weak::lock() выровнен со std::weak_ptr::lock(): истёкшая → пустой владелец (без исключения).
    EXPECT_FALSE(static_cast<bool>(weak.lock()));
    EXPECT_FALSE(weak_upgrade(weak).has_value());
    // Исключение формируется в точке захвата (внешняя проверка, как для shared).
    EXPECT_THROW((void)lock(weak), std::runtime_error);
    EXPECT_THROW((void)lock_const(weak), std::runtime_error);
}

TEST(TrustedCppHelpers, GuardedWeakCopyMoveAndAssignment) {
    using V = AccessShared<int, AccessMutex>;
    V strong = V::from_value(31);
    Weak<V> w1 = strong.weak();
    Weak<V> w2 = w1;
    EXPECT_TRUE(w2.has_value());
    Weak<V> w3 = std::move(w2);
    EXPECT_TRUE(w3.has_value());
    Weak<V> w4;
    w4 = w3;
    EXPECT_TRUE(w4.has_value());
    Weak<V> w5;
    w5 = std::move(w4);
    EXPECT_TRUE(w5.has_value());
    w5 = strong;
    EXPECT_TRUE(w5.has_value());
    EXPECT_EQ(w5.lock().cell.get(), strong.get_shared().cell.get());
    strong.reset();
    EXPECT_FALSE(w5.has_value());
    EXPECT_TRUE(w5.expired());
}

TEST(TrustedCppHelpers, AccessSharedSetCopyMoveAndFromSharedPtr) {
    using V = AccessShared<int, AccessMutex>;
    V v = V::from_value(1);
    v.set(2);
    EXPECT_EQ(*v.lock(), 2);
    v.set(3, std::chrono::milliseconds(1));
    EXPECT_EQ(*v.lock_const(), 3);

    V copy = v;
    EXPECT_TRUE(copy.has_value());
    V moved = std::move(copy);
    EXPECT_TRUE(moved.has_value());
    V restored = V::from_shared_ptr(moved.get_shared());
    EXPECT_TRUE(restored.has_value());
    EXPECT_EQ(*restored.lock(), 3);
    restored.reset();
    EXPECT_FALSE(restored.has_value());
    EXPECT_FALSE(V::from_shared_ptr(V::SharedType{}).has_value());

    V assigned;
    assigned = v;
    EXPECT_EQ(*assigned.lock(), 3);
    V moveAssigned;
    moveAssigned = std::move(assigned);
    EXPECT_TRUE(moveAssigned.has_value());
}

TEST(TrustedCppHelpers, AccessSharedFromValueAsCoercionAndEffectiveTimeout) {
    using V = AccessShared<int, AccessMutex>;
    V v = V::from_value_as(7L);
    EXPECT_EQ(*v.lock(), 7);
    EXPECT_EQ(V::effective_timeout(SyncTimeoutBlockForever), SyncTimeoutType::max());
    EXPECT_EQ(V::effective_timeout(std::chrono::milliseconds(5)), std::chrono::milliseconds(5));
}

TEST(TrustedCppHelpers, AccessSharedDeadlockPathFailsClosed) {
    struct FailingLock {
        bool try_lock(const SyncTimeoutType&) { return false; }
        bool try_lock_shared(const SyncTimeoutType&) { return false; }
        void unlock() noexcept {}
        void unlock_shared() noexcept {}
    };
    using V = AccessShared<int, FailingLock>;
    V v = V::from_value(11);
    EXPECT_THROW((void)v.lock(), std::runtime_error);
    EXPECT_THROW((void)v.lock_const(), std::runtime_error);
    EXPECT_FALSE(v.try_lock().has_value());
    EXPECT_FALSE(v.try_lock_const().has_value());
}

TEST(TrustedCppHelpers, GuardedWeakExpiredConversionHasNoDanglingValue) {
    using V = AccessShared<int, AccessMutex>;
    V strong = V::from_value(17);
    Weak<V> weak = strong.weak();
    {
        auto live = weak.lock();
        ASSERT_TRUE(static_cast<bool>(live.cell));
        EXPECT_NE(live.value, nullptr);
    }
    strong.reset();
    auto expired = weak.lock();
    EXPECT_EQ(expired.cell, nullptr);
    // Истёкшая weak не сохраняет сырой view на разрушенный объект.
    EXPECT_EQ(expired.value, nullptr);
    EXPECT_FALSE(static_cast<bool>(V::from_shared_ptr(expired)));
}

TEST(TrustedCppHelpers, RwMutexAllowsConcurrentReadersAndBlocksWriter) {
    using V = AccessShared<int, AccessRwMutex>;
    V v = V::from_value(23);
    auto first = v.try_lock_const();
    ASSERT_TRUE(first.has_value());
    auto second = v.try_lock_const();
    EXPECT_TRUE(second.has_value());
    EXPECT_EQ(**second, 23);
    EXPECT_FALSE(v.try_lock().has_value()); // эксклюзивный захват заблокирован читателями
}

TEST(TrustedCppHelpers, AccessSingleThreadRejectsOtherThread) {
    using V = AccessShared<int, AccessSingleThread>;
    V v = V::from_value(5);
    bool threw = false;
    std::thread worker([&] {
        try {
            auto guard = v.lock();
            (void)guard;
        } catch (const std::runtime_error&) {
            threw = true;
        }
    });
    worker.join();
    EXPECT_TRUE(threw);
    // Владельческий поток доступ получает.
    EXPECT_EQ(*v.lock(), 5);
}
