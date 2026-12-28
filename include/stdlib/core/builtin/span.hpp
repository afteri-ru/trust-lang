#pragma once

// Companion header of `std::span` (see `span.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++20+ : `%std::span<Elem>` (canonical std type, full C++ ABI); `<span>` is pulled here.
//   * C++11..17: the type does not exist; the model binds `trust::Span<Elem>` with the same
//              member list.
// The header is C++11-valid and safe under C++20+ as well.

#if __cplusplus >= 202002L
#include <span>
#else

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace trust {

template <class Elem>
class Span;

namespace span_detail {
template <class T>
struct is_trust_span : std::false_type {};
template <class E>
struct is_trust_span<Span<E>> : std::true_type {};
} // namespace span_detail

/// C++11 fallback for `std::span<Elem>`: non-owning view (pointer + length).
template <class Elem>
class Span {
  public:
    using value_type = typename std::remove_const<Elem>::type;
    using size_type = std::uint64_t;
    using difference_type = std::int64_t;
    using pointer = Elem*;
    using reference = Elem&;

    Span() noexcept
    : m_data(nullptr)
    , m_size(0) {}
    Span(Elem* data, size_type size) noexcept
    : m_data(data)
    , m_size(size) {}
    template <class C, typename std::enable_if<!span_detail::is_trust_span<typename std::remove_cv<typename std::remove_reference<C>::type>::type>::value &&
                                                   std::is_convertible<decltype(std::declval<C&>().data()), Elem*>::value,
                                               int>::type = 0>
    Span(C& c) noexcept
    : m_data(c.data())
    , m_size(static_cast<size_type>(c.size())) {}
    template <class C, typename std::enable_if<!span_detail::is_trust_span<typename std::remove_cv<typename std::remove_reference<C>::type>::type>::value &&
                                                   std::is_convertible<decltype(std::declval<const C&>().data()), Elem*>::value,
                                               int>::type = 0>
    Span(const C& c) noexcept
    : m_data(c.data())
    , m_size(static_cast<size_type>(c.size())) {}
    template <class U, typename std::enable_if<std::is_convertible<U*, Elem*>::value, int>::type = 0>
    Span(const Span<U>& other) noexcept
    : m_data(other.data())
    , m_size(other.size()) {}

    size_type size() const noexcept { return m_size; }
    size_type size_bytes() const noexcept { return m_size * sizeof(Elem); }
    bool empty() const noexcept { return m_size == 0; }
    Elem* data() const noexcept { return m_data; }

    Elem& operator[](size_type i) const noexcept { return m_data[i]; }
    Elem& front() const noexcept { return m_data[0]; }
    Elem& back() const noexcept { return m_data[m_size - 1]; }

    Span first(size_type count) const noexcept {
        const size_type n = count < m_size ? count : m_size;
        return Span(m_data, n);
    }
    Span last(size_type count) const noexcept {
        const size_type n = count < m_size ? count : m_size;
        return Span(m_data + (m_size - n), n);
    }
    Span subspan(size_type offset) const noexcept {
        if (offset > m_size) {
            offset = m_size;
        }
        return Span(m_data + offset, m_size - offset);
    }
    Span subspan(size_type offset, size_type count) const noexcept {
        if (offset > m_size) {
            offset = m_size;
        }
        const size_type avail = m_size - offset;
        return Span(m_data + offset, count < avail ? count : avail);
    }

  private:
    Elem* m_data;
    size_type m_size;
};

} // namespace trust

#endif