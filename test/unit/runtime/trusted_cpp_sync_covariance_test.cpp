#include "runtime/trusted_cpp_test_fixture.hpp"

// Ковариантность синхронизированной ссылки: AccessShared<Derived> -> AccessShared<Base> при
// СОВПАДЕНИИ эффективного Lock делит ОДИН замок (общий control block). Динамический тип объекта не
// срезается, ромб даёт единственный замок.

using namespace trust;

namespace {
struct SyncBase {
    virtual ~SyncBase() = default;
    virtual int kind() const { return 1; }
};
struct SyncDerived : SyncBase {
    int kind() const override { return 9; }
};
// Ромб: обе ветви наследуют общую базу ВИРТУАЛЬНО -> единственный подобъект SyncBase.
struct SyncLeft : virtual SyncBase {};
struct SyncRight : virtual SyncBase {};
struct SyncDiamond : SyncLeft, SyncRight {
    int kind() const override { return 5; }
};
} // namespace

TEST_F(TrustedCppTest, SyncCovariantUpcastSharesControlBlock) {
    AccessShared<SyncDerived> d = AccessShared<SyncDerived>::from_value(SyncDerived{});
    AccessShared<SyncBase> b(d);                                     // ковариантный upcast
    EXPECT_EQ(d.get_shared().cell.get(), b.get_shared().cell.get()); // ОДИН замок/control
    EXPECT_EQ(b.lock()->kind(), 9);                                  // динамический тип сохранён
}

TEST_F(TrustedCppTest, SyncCovariantUpcastKeepsBothViewsAlive) {
    AccessShared<SyncBase> b;
    {
        AccessShared<SyncDerived> d = AccessShared<SyncDerived>::from_value(SyncDerived{});
        b = AccessShared<SyncBase>(d);
    }
    // сильная ссылка b держит объект живым (общий control block)
    EXPECT_TRUE(b.has_value());
    EXPECT_EQ(b.lock()->kind(), 9);
}

TEST_F(TrustedCppTest, SyncCovariantValueInitNoSlice) {
    AccessShared<SyncBase> b = AccessShared<SyncBase>::from_value_as(SyncDerived{});
    EXPECT_EQ(b.lock()->kind(), 9); // фактический тип (box SyncDerived), не срез
}

TEST_F(TrustedCppTest, SyncDiamondHasSingleLock) {
    AccessShared<SyncDiamond> dia = AccessShared<SyncDiamond>::from_value(SyncDiamond{});
    AccessShared<SyncBase> base(dia);
    EXPECT_EQ(dia.get_shared().cell.get(), base.get_shared().cell.get());
    EXPECT_EQ(base.lock()->kind(), 5);
}

TEST_F(TrustedCppTest, SyncWeakUpgradeAfterCovariance) {
    AccessShared<SyncDerived> d = AccessShared<SyncDerived>::from_value(SyncDerived{});
    Weak<AccessShared<SyncDerived>> w = d.weak();
    AccessShared<SyncDerived> up = AccessShared<SyncDerived>::from_shared_ptr(w.lock()); // upgrade (тот же объект)
    EXPECT_EQ(d.get_shared().cell.get(), up.get_shared().cell.get());
    EXPECT_EQ(up.lock()->kind(), 9);
}

TEST_F(TrustedCppTest, SyncCovariantUpcastWithCustomImpl) {
    // Эффективный Lock = Impl (3-й аргумент): совпадение механизма также разрешает upcast.
    using D = AccessShared<SyncDerived, AccessMutex, AccessMutex>;
    using B = AccessShared<SyncBase, AccessMutex, AccessMutex>;
    D d = D::from_value(SyncDerived{});
    B b(d);
    EXPECT_EQ(d.get_shared().cell.get(), b.get_shared().cell.get());
    EXPECT_EQ(b.lock()->kind(), 9);
}

TEST_F(TrustedCppTest, SyncWeakCovariantUpcastAndUpgrade) {
    using SD = AccessShared<SyncDerived>;
    using SB = AccessShared<SyncBase>;
    SD d = SD::from_value(SyncDerived{});

    // Weak из ковариантного shared (template-ctor) и из Weak<Derived> (converting ctor).
    Weak<SB> wb(d);
    Weak<SD> wd = d.weak();
    Weak<SB> wb2 = wd;
    EXPECT_TRUE(wb.has_value());
    EXPECT_TRUE(wb2.has_value());
    EXPECT_EQ(wb.lock().cell.get(), d.get_shared().cell.get());
    EXPECT_EQ(wb2.lock().cell.get(), d.get_shared().cell.get());

    {
        SB up = weak_upgrade(wb);
        EXPECT_EQ(up.get_shared().cell.get(), d.get_shared().cell.get());
        EXPECT_EQ(up.lock()->kind(), 9);
    }

    d.reset();
    EXPECT_FALSE(wb.has_value());
    EXPECT_FALSE(wb2.has_value());
    EXPECT_FALSE(weak_upgrade(wb).has_value());
    EXPECT_THROW((void)lock(wb), std::runtime_error);
    EXPECT_THROW((void)lock_const(wb), std::runtime_error);
}
