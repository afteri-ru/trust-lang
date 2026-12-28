#include "intrusive.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <stdexcept>
#include <type_traits>
#include <typeinfo>
#include <utility>

using namespace trust;

namespace {
struct Node : IntrusiveBase {
    int value = 0;
    Node() = default;
    explicit Node(int v)
    : value(v) {}
};
struct Base : IntrusiveBase {
    virtual ~Base() = default;
    virtual int kind() const { return 1; }
};
struct Derived : Base {
    int kind() const override { return 2; }
};
struct OtherDerived : Base {
    int kind() const override { return 3; }
};

// Пользовательский тип с ADL-хуками (без IntrusiveBase).
struct Custom {
    int refs = 0;
    int value = 0;
};
void intrusive_ptr_add_ref(Custom* p) noexcept {
    ++p->refs;
}
void intrusive_ptr_release(Custom* p) noexcept {
    if (--p->refs == 0) {
        delete p;
    }
}
} // namespace

TEST(IntrusivePtrTest, MakeAndCopyMoveRelease) {
    auto p = make_intrusive<Node>(7);
    ASSERT_TRUE(static_cast<bool>(p));
    EXPECT_EQ(p->value, 7);
    EXPECT_EQ(p.use_count(), 1u);
    {
        auto copy = p;
        EXPECT_EQ(copy.get(), p.get());
        EXPECT_EQ(p.use_count(), 2u);
        auto moved = std::move(copy);
        EXPECT_EQ(moved.get(), p.get());
        EXPECT_EQ(copy.use_count(), 0u);
        EXPECT_FALSE(static_cast<bool>(copy));
    }
    EXPECT_EQ(p.use_count(), 1u);
    Node* raw = p.detach();
    EXPECT_FALSE(static_cast<bool>(p));
    EXPECT_EQ(raw->value, 7);
    auto back = intrusive_from_raw(raw);
    EXPECT_EQ(back.use_count(), 1u);
    back.reset();
    EXPECT_FALSE(static_cast<bool>(back));
}

TEST(IntrusivePtrTest, SelfResetGuardAndAssignment) {
    auto p = make_intrusive<Node>(3);
    Node* raw = p.get();
    p.reset(raw); // self-reset: no-op, ссылка не теряется
    EXPECT_EQ(p.get(), raw);
    EXPECT_EQ(p.use_count(), 1u);
    auto q = p;
    p = q; // self-assignment-like: остаётся одна ссылка
    EXPECT_EQ(p.use_count(), 2u);
    p = std::move(q);
    EXPECT_EQ(p.use_count(), 1u);
    p = std::move(p);
    EXPECT_EQ(p.use_count(), 1u);
}

TEST(IntrusivePtrTest, NullSafeDereference) {
    IntrusivePtr<Node> empty;
    EXPECT_THROW((void)*empty, std::runtime_error);
    EXPECT_THROW((void)empty->value, std::runtime_error);
    EXPECT_FALSE(empty.Bool());
    EXPECT_EQ(empty.use_count(), 0u);
}

TEST(IntrusivePtrTest, ConvertingCopyAndMove) {
    auto d = make_intrusive<Derived>();
    IntrusivePtr<Base> b(d);
    EXPECT_EQ(b->kind(), 2);
    EXPECT_EQ(d.use_count(), 2u);
    IntrusivePtr<Base> b2(std::move(d));
    EXPECT_EQ(b2.get(), b.get());
    EXPECT_FALSE(static_cast<bool>(d));
    EXPECT_EQ(b.use_count(), 2u);
}

TEST(IntrusivePtrTest, DowncastUpcastAndFailure) {
    IntrusivePtr<Base> b = make_intrusive<Derived>();
    auto d = b.downcast<Derived>();
    EXPECT_EQ(d->kind(), 2);
    auto up = d.upcast<Base>();
    EXPECT_EQ(up.get(), b.get());
    EXPECT_EQ(b.use_count(), 3u);

    IntrusivePtr<Base> other = make_intrusive<OtherDerived>();
    EXPECT_THROW((void)other.downcast<Derived>(), std::bad_cast);
}

TEST(IntrusivePtrTest, CustomAdlHooksAndHash) {
    auto p = IntrusivePtr<Custom>(new Custom{0, 11});
    EXPECT_EQ(p->value, 11);
    EXPECT_EQ(p->refs, 1);
    {
        auto copy = p;
        EXPECT_EQ(p->refs, 2);
    }
    EXPECT_EQ(p->refs, 1);
    std::hash<IntrusivePtr<Custom>> hasher;
    EXPECT_EQ(hasher(p), std::hash<Custom*>{}(p.get()));
    IntrusivePtr<Custom> empty;
    EXPECT_EQ(hasher(empty), std::hash<Custom*>{}(nullptr));
}

TEST(IntrusivePtrTest, SwapAndComparisons) {
    auto a = make_intrusive<Node>(1);
    auto b = make_intrusive<Node>(2);
    Node* pa = a.get();
    swap(a, b);
    EXPECT_EQ(a->value, 2);
    EXPECT_EQ(b.get(), pa);
    EXPECT_TRUE(a != b);
    EXPECT_TRUE(IntrusivePtr<Node>() == nullptr);
    EXPECT_TRUE(a != nullptr);
}

TEST(IntrusivePtrTest, ResetWithNewPointerAdjustsRefCounts) {
    auto p = make_intrusive<Node>(1);
    auto q = make_intrusive<Node>(2);
    Node* rawQ = q.get();
    p.reset(rawQ); // add_ref: p и q — два владельца одного объекта
    EXPECT_EQ(p.get(), rawQ);
    EXPECT_EQ(p->value, 2);
    EXPECT_EQ(p.use_count(), 2u);
    q.reset();
    EXPECT_EQ(p.use_count(), 1u);
    EXPECT_EQ(p->value, 2);
}
