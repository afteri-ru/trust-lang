#pragma once

// Companion header of `std::basic_string_view` (see `string_view.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++17+ : `%std::basic_string_view<CharT, Traits>` (canonical std type, full C++ ABI);
//              `<string_view>` is pulled here.
//   * C++11..14: the type does not exist; the model binds `trust::StringView<CharT, Traits>`
//              with the same member list.
// The header is C++11-valid and safe under C++17+ as well.

#if __cplusplus >= 201703L
#include <string_view>
#else

#include <cstdint>
#include <stdexcept>
#include <string>

namespace trust {

/// C++11 fallback for `std::basic_string_view<CharT, Traits>`: non-owning view (pointer + length).
template <class CharT, class Traits = std::char_traits<CharT>>
class StringView {
  public:
    using value_type = CharT;
    using traits_type = Traits;
    using size_type = std::uint64_t;
    using difference_type = std::int64_t;

    static constexpr size_type npos = static_cast<size_type>(-1);

    StringView() noexcept
    : m_data(nullptr)
    , m_size(0) {}
    StringView(const CharT* data, size_type size) noexcept
    : m_data(data)
    , m_size(size) {}
    template <class Alloc>
    StringView(const std::basic_string<CharT, Traits, Alloc>& s) noexcept
    : m_data(s.data())
    , m_size(static_cast<size_type>(s.size())) {}

    size_type size() const noexcept { return m_size; }
    size_type length() const noexcept { return m_size; }
    bool empty() const noexcept { return m_size == 0; }
    size_type max_size() const noexcept { return npos; }
    const CharT* data() const noexcept { return m_data; }

    const CharT& operator[](size_type i) const noexcept { return m_data[i]; }
    const CharT& at(size_type i) const {
        if (i >= m_size) {
            throw std::out_of_range("trust::StringView::at");
        }
        return m_data[i];
    }
    const CharT& front() const noexcept { return m_data[0]; }
    const CharT& back() const noexcept { return m_data[m_size - 1]; }

    void remove_prefix(size_type n) noexcept {
        if (n > m_size) {
            n = m_size;
        }
        m_data += n;
        m_size -= n;
    }
    void remove_suffix(size_type n) noexcept {
        if (n > m_size) {
            n = m_size;
        }
        m_size -= n;
    }
    void swap(StringView& other) noexcept {
        StringView tmp = *this;
        *this = other;
        other = tmp;
    }

    int compare(StringView s) const noexcept {
        const size_type rlen = m_size < s.m_size ? m_size : s.m_size;
        const int r = rlen == 0 ? 0 : Traits::compare(m_data, s.m_data, rlen);
        if (r != 0) {
            return r;
        }
        if (m_size < s.m_size) {
            return -1;
        }
        if (m_size > s.m_size) {
            return 1;
        }
        return 0;
    }
    int compare(size_type pos, size_type count, StringView s) const {
        if (pos > m_size) {
            throw std::out_of_range("trust::StringView::compare");
        }
        return substr(pos, count).compare(s);
    }

    StringView substr() const noexcept { return *this; }
    StringView substr(size_type pos) const {
        if (pos > m_size) {
            throw std::out_of_range("trust::StringView::substr");
        }
        return StringView(m_data + pos, m_size - pos);
    }
    StringView substr(size_type pos, size_type count) const {
        if (pos > m_size) {
            throw std::out_of_range("trust::StringView::substr");
        }
        const size_type avail = m_size - pos;
        return StringView(m_data + pos, count < avail ? count : avail);
    }

    size_type find(StringView s, size_type pos = 0) const noexcept {
        if (pos > m_size) {
            return npos;
        }
        if (s.m_size == 0) {
            return pos;
        }
        if (s.m_size > m_size - pos) {
            return npos;
        }
        for (size_type i = pos; i + s.m_size <= m_size; ++i) {
            if (Traits::compare(m_data + i, s.m_data, s.m_size) == 0) {
                return i;
            }
        }
        return npos;
    }
    size_type find(CharT ch, size_type pos = 0) const noexcept {
        if (pos >= m_size) {
            return npos;
        }
        for (size_type i = pos; i < m_size; ++i) {
            if (Traits::eq(m_data[i], ch)) {
                return i;
            }
        }
        return npos;
    }
    size_type rfind(StringView s, size_type pos = npos) const noexcept {
        if (s.m_size > m_size) {
            return npos;
        }
        size_type i = (pos > m_size - s.m_size) ? (m_size - s.m_size) : pos;
        if (s.m_size == 0) {
            return i;
        }
        while (true) {
            if (Traits::compare(m_data + i, s.m_data, s.m_size) == 0) {
                return i;
            }
            if (i == 0) {
                return npos;
            }
            --i;
        }
    }
    size_type rfind(CharT ch, size_type pos = npos) const noexcept {
        if (m_size == 0) {
            return npos;
        }
        size_type i = pos >= m_size ? m_size - 1 : pos;
        while (true) {
            if (Traits::eq(m_data[i], ch)) {
                return i;
            }
            if (i == 0) {
                return npos;
            }
            --i;
        }
    }

    size_type find_first_of(StringView s, size_type pos = 0) const noexcept {
        for (size_type i = pos; i < m_size; ++i) {
            for (size_type j = 0; j < s.m_size; ++j) {
                if (Traits::eq(m_data[i], s.m_data[j])) {
                    return i;
                }
            }
        }
        return npos;
    }
    size_type find_first_of(CharT ch, size_type pos = 0) const noexcept { return find(ch, pos); }
    size_type find_last_of(StringView s, size_type pos = npos) const noexcept {
        if (m_size == 0 || s.m_size == 0) {
            return npos;
        }
        size_type i = pos >= m_size ? m_size - 1 : pos;
        while (true) {
            for (size_type j = 0; j < s.m_size; ++j) {
                if (Traits::eq(m_data[i], s.m_data[j])) {
                    return i;
                }
            }
            if (i == 0) {
                return npos;
            }
            --i;
        }
    }
    size_type find_last_of(CharT ch, size_type pos = npos) const noexcept { return rfind(ch, pos); }

    size_type find_first_not_of(StringView s, size_type pos = 0) const noexcept {
        for (size_type i = pos; i < m_size; ++i) {
            bool found = false;
            for (size_type j = 0; j < s.m_size; ++j) {
                if (Traits::eq(m_data[i], s.m_data[j])) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                return i;
            }
        }
        return npos;
    }
    size_type find_first_not_of(CharT ch, size_type pos = 0) const noexcept {
        for (size_type i = pos; i < m_size; ++i) {
            if (!Traits::eq(m_data[i], ch)) {
                return i;
            }
        }
        return npos;
    }
    size_type find_last_not_of(StringView s, size_type pos = npos) const noexcept {
        if (m_size == 0) {
            return npos;
        }
        size_type i = pos >= m_size ? m_size - 1 : pos;
        while (true) {
            bool found = false;
            for (size_type j = 0; j < s.m_size; ++j) {
                if (Traits::eq(m_data[i], s.m_data[j])) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                return i;
            }
            if (i == 0) {
                return npos;
            }
            --i;
        }
    }
    size_type find_last_not_of(CharT ch, size_type pos = npos) const noexcept {
        if (m_size == 0) {
            return npos;
        }
        size_type i = pos >= m_size ? m_size - 1 : pos;
        while (true) {
            if (!Traits::eq(m_data[i], ch)) {
                return i;
            }
            if (i == 0) {
                return npos;
            }
            --i;
        }
    }

    bool starts_with(StringView prefix) const noexcept { return m_size >= prefix.m_size && Traits::compare(m_data, prefix.m_data, prefix.m_size) == 0; }
    bool starts_with(CharT ch) const noexcept { return !empty() && Traits::eq(m_data[0], ch); }
    bool ends_with(StringView suffix) const noexcept {
        return m_size >= suffix.m_size && Traits::compare(m_data + (m_size - suffix.m_size), suffix.m_data, suffix.m_size) == 0;
    }
    bool ends_with(CharT ch) const noexcept { return !empty() && Traits::eq(m_data[m_size - 1], ch); }
    bool contains(StringView s) const noexcept { return find(s) != npos; }
    bool contains(CharT ch) const noexcept { return find(ch) != npos; }

  private:
    const CharT* m_data;
    size_type m_size;
};

template <class CharT, class Traits>
constexpr typename StringView<CharT, Traits>::size_type StringView<CharT, Traits>::npos;

} // namespace trust

#endif