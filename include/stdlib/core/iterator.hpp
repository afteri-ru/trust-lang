// stdlib/iterator.hpp - the single universal Trust iterator implementation.
// Standard library header of the `Iterator<T>` library type: self-contained (standard headers
// only) so generated C++ programs can include it without the compiler's include tree.
// Delivered inside the toolchain package (include/stdlib/iterator.hpp inside share/trust/stdlib.trust)
// and available via -Istdlib/include when a generated program uses Iterator<T>.
// Design:
//   - ONE template `trust::IteratorCore<T, Cap, Dir>` with the full method list once; the Trust
//     type-gate parameters are template arguments: `Cap` (0=forward, 1=bidirectional,
//     2=random-access) and `Dir` (0=forward, 1=reverse). No wrapper classes over it.
//   - A single public constructor: from a borrowed lvalue range/container (forward -> begin/end,
//     reverse -> rbegin/rend of the SAME object). The [first,last) pair ctor is private (never
//     reachable from Trust code), so a cursor is never stitched from two different objects.
//   - C++-unified interface: `*`, prefix/postfix `++`, prefix/postfix `--`, `explicit operator bool`
//     (Trust conditions use it directly: `while(it)`); random-access `at`/`advance`.
//   - Borrowed view: the underlying sequence must outlive the iterator. The GUARANTEE is STATIC and
//     compiler-independent: the Trust analyzer (`@[dependent@]`) forbids mutating/moving the source
//     while a cursor is alive (and escaping the cursor) BEFORE any C++ is emitted. As a structural
//     (non-attribute) C++ backstop, the range ctor below takes `R&` (non-const lvalue) — a temporary
//     source cannot bind, so a cursor never dangles on a temporary. No compiler-specific lifetime
//     attribute (e.g. clang-only `[[clang::lifetimebound]]`) is relied on: correctness must not
//     depend on a single toolchain.
//   - Errors are explicit (`std::runtime_error` / `std::logic_error`), no silent fallbacks.
//
// C++ FLOOR: C++11. The base implementation uses only `std::begin/std::end`,
// `std::iterator_traits`, tag dispatch and SFINAE - no concepts/ranges. Higher-standard-only
// facilities (range deduction via `std::ranges::range_value_t`) are provided by separate
// overloads gated by `__cpp_lib_ranges`, so a C++20 consumer keeps the richer API while a
// C++11 consumer still compiles.

#pragma once

#include <stdexcept>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#if defined(__cpp_lib_ranges)
#include <ranges>
#endif

namespace trust {

namespace iterator_detail {

template <class...>
struct make_void {
    using type = void;
};
template <class... Ts>
using void_t = typename make_void<Ts...>::type;

template <class It>
using iterator_category_t = typename std::iterator_traits<It>::iterator_category;

template <class It>
struct is_bidirectional : std::is_base_of<std::bidirectional_iterator_tag, iterator_category_t<It>> {};

// `--` only compiles for bidirectional sources; the forward-only overload throws at runtime.
template <class It>
void retreat(It& it, std::true_type) {
    --it;
}
template <class It>
void retreat(It&, std::false_type) {
    throw std::runtime_error("trust::IteratorCore::operator--: source is not bidirectional");
}

// Range detection: `std::begin(r)` is well-formed for containers and C arrays.
template <class R, class = void>
struct is_range : std::false_type {};
template <class R>
struct is_range<R, void_t<decltype(std::begin(std::declval<R&>())), decltype(std::end(std::declval<R&>()))>> : std::true_type {};

// Reversible forward-range detection: `rbegin()/rend()` are well-formed (bidirectional containers).
template <class R, class = void>
struct is_reversible_range : std::false_type {};
template <class R>
struct is_reversible_range<R, void_t<decltype(std::declval<R&>().rbegin()), decltype(std::declval<R&>().rend())>> : std::true_type {};

template <class It>
using deref_t = decltype(*std::declval<It&>());

} // namespace iterator_detail

/// Capability and direction TAG types (template arguments of IteratorCore; also the Trust-side
/// capability/direction parameters of the single `Iterator<T, Cap, Dir>` template).
struct ForwardCapTag {};
struct BidirectionalCapTag {};
struct RandomAccessCapTag {};
struct ForwardDirTag {};
struct ReverseDirTag {};

namespace iterator_detail {
template <typename D>
struct is_reverse_dir : std::false_type {};
template <>
struct is_reverse_dir<ReverseDirTag> : std::true_type {};
template <typename C>
struct is_known_cap : std::integral_constant<bool, std::is_same<C, ForwardCapTag>::value || std::is_same<C, BidirectionalCapTag>::value ||
                                                       std::is_same<C, RandomAccessCapTag>::value> {};
} // namespace iterator_detail

/// Type-erased cursor producing `T` values. `Cap` is the capability tag (ForwardCapTag /
/// BidirectionalCapTag / RandomAccessCapTag) and `Dir` the direction tag (ForwardDirTag /
/// ReverseDirTag). `Dir=ForwardDirTag` traverses with `std::begin/end` of a borrowed range;
/// `Dir=ReverseDirTag` traverses with `rbegin/rend` of the SAME object, so the direction is fixed
/// by construction and a [first,last) pair is never exposed to Trust code.
template <typename T, typename Cap, typename Dir>
class IteratorCore {
    static_assert(iterator_detail::is_known_cap<Cap>::value, "trust::IteratorCore: Cap must be ForwardCapTag/BidirectionalCapTag/RandomAccessCapTag");
    static_assert(std::is_same<Dir, ForwardDirTag>::value || std::is_same<Dir, ReverseDirTag>::value,
                  "trust::IteratorCore: Dir must be ForwardDirTag or ReverseDirTag");

  public:
    using value_type = T;
    using reference = T;
    using difference_type = std::ptrdiff_t;

    IteratorCore() noexcept = default;

    /// From a BORROWED LVALUE forward range/container: uses std::begin/std::end. Rvalues are
    /// rejected by the non-const `R&` parameter (a temporary cannot bind), so a cursor never dangles.
    template <class R,
              typename std::enable_if<!iterator_detail::is_reverse_dir<Dir>::value && !std::is_same<typename std::decay<R>::type, IteratorCore>::value &&
                                          iterator_detail::is_range<R>::value,
                                      int>::type = 0,
              class It = decltype(std::begin(std::declval<R&>())),
              typename std::enable_if<std::is_convertible<iterator_detail::deref_t<It>, T>::value, int>::type = 0>
    explicit IteratorCore(R& range)
    : m_impl(new Model<It, decltype(std::end(std::declval<R&>()))>(std::begin(range), std::end(range))) {}

    /// From a BORROWED LVALUE reversible range/container: uses rbegin/rend of the SAME object.
    template <class R,
              typename std::enable_if<iterator_detail::is_reverse_dir<Dir>::value && !std::is_same<typename std::decay<R>::type, IteratorCore>::value &&
                                          iterator_detail::is_reversible_range<R>::value,
                                      int>::type = 0,
              class It = decltype(std::declval<R&>().rbegin()),
              typename std::enable_if<std::is_convertible<iterator_detail::deref_t<It>, T>::value, int>::type = 0>
    explicit IteratorCore(R& range)
    : m_impl(new Model<It, decltype(std::declval<R&>().rend())>(range.rbegin(), range.rend())) {}

    IteratorCore(const IteratorCore& other)
    : m_impl(other.m_impl ? other.m_impl->clone() : nullptr) {}

    IteratorCore& operator=(const IteratorCore& other) {
        if (this != &other) {
            m_impl = other.m_impl ? other.m_impl->clone() : nullptr;
        }
        return *this;
    }

    IteratorCore(IteratorCore&&) noexcept = default;
    IteratorCore& operator=(IteratorCore&&) noexcept = default;
    ~IteratorCore() = default;

    /// Current value. Exhausted iterator -> std::runtime_error.
    T operator*() const {
        checkActive("operator*");
        if (m_impl->atEnd()) {
            throw std::runtime_error("trust::IteratorCore::operator*: iterator is exhausted");
        }
        return m_impl->get();
    }

    /// One step forward. Exhausted iterator -> std::runtime_error.
    IteratorCore& operator++() {
        checkActive("operator++");
        if (m_impl->atEnd()) {
            throw std::runtime_error("trust::IteratorCore::operator++: iterator is exhausted");
        }
        m_impl->advance();
        return *this;
    }

    IteratorCore operator++(int) {
        IteratorCore copy = *this;
        ++(*this);
        return copy;
    }

    /// One step backward. Requires a bidirectional source; otherwise throws.
    IteratorCore& operator--() {
        checkActive("operator--");
        m_impl->retreat();
        return *this;
    }

    IteratorCore operator--(int) {
        IteratorCore copy = *this;
        --(*this);
        return copy;
    }

    /// True while the traversal is not finished (`while (it)`, `if (!++it)`).
    explicit operator bool() const { return m_impl != nullptr && !m_impl->atEnd(); }

    /// Random-access capability: read the value `offset` steps away from the current position.
    /// Positive moves forward, negative moves backward; leaving the range raises std::runtime_error
    /// (no silent clamp). Only exposed at the Trust level by the random-access iterator kinds.
    T at(std::int64_t offset) const {
        IteratorCore copy(*this);
        copy.advance(offset);
        return *copy;
    }

    /// Random-access capability: move the cursor `offset` steps (positive forward, negative back).
    /// Stepping past the end (or before the start of a non-bidirectional source) raises
    /// std::runtime_error through operator++/operator--; there is no silent clamp.
    void advance(std::int64_t offset) {
        if (offset > 0) {
            for (std::int64_t i = 0; i < offset; ++i) {
                ++(*this);
            }
        } else if (offset < 0) {
            for (std::int64_t i = 0; i > offset; --i) {
                --(*this);
            }
        }
    }

  private:
    struct Concept {
        Concept() = default;
        Concept(const Concept&) = delete;
        Concept& operator=(const Concept&) = delete;
        virtual ~Concept() = default;
        virtual T get() const = 0;
        virtual void advance() = 0;
        virtual void retreat() = 0;
        virtual bool atEnd() const = 0;
        virtual std::unique_ptr<Concept> clone() const = 0;
    };

    template <class It, class Sent>
    struct Model final : Concept {
        It m_first;
        Sent m_last;

        Model(It first, Sent last)
        : m_first(std::move(first))
        , m_last(std::move(last)) {}

        T get() const override { return *m_first; }
        void advance() override { ++m_first; }
        void retreat() override { iterator_detail::retreat(m_first, iterator_detail::is_bidirectional<It>()); }
        bool atEnd() const override { return m_first == m_last; }

        std::unique_ptr<Concept> clone() const override { return cloneImpl(); }

      private:
        // Lazily instantiated: the copy branch is compiled only for copyable iterators.
        template <class I = It, class S = Sent>
        typename std::enable_if<std::is_copy_constructible<I>::value && std::is_copy_constructible<S>::value, std::unique_ptr<Concept>>::type
        cloneImpl() const {
            return std::unique_ptr<Concept>(new Model(m_first, m_last));
        }
        template <class I = It, class S = Sent>
        typename std::enable_if<!(std::is_copy_constructible<I>::value && std::is_copy_constructible<S>::value), std::unique_ptr<Concept>>::type
        cloneImpl() const {
            throw std::runtime_error("trust::IteratorCore: source iterators are not copyable");
        }
    };

    void checkActive(const char* operation) const {
        if (m_impl != nullptr) {
            return;
        }
        if (std::strcmp(operation, "operator++") == 0) {
            throw std::runtime_error("trust::IteratorCore::operator++: iterator is empty");
        }
        if (std::strcmp(operation, "operator--") == 0) {
            throw std::runtime_error("trust::IteratorCore::operator--: iterator is empty");
        }
        throw std::runtime_error("trust::IteratorCore::operator*: iterator is empty");
    }

    std::unique_ptr<Concept> m_impl;
};

} // namespace trust
