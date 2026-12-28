#pragma once

// Companion header of the built-in `std::optional` (see `optional.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++17+ : `%std::optional` — canonical std type (full C++ ABI); the standard header
//              `<optional>` is pulled below so one include serves both representations.
//   * C++11/14: `std::optional` does not exist; the model binds the trust implementation
//              `trust::Optional<T>` with the same member list, and `trust::nullopt` as the
//              empty value; errors: `trust::BadOptionalAccess` (derives `std::exception`).
// The header is C++11-valid and safe under C++17+ as well.

#include <exception>
#include <type_traits>
#include <utility>

#if defined(__cpp_lib_optional) || (defined(__cplusplus) && __cplusplus >= 201703L)
#include <optional>
#endif

namespace trust {

struct nullopt_t {
    explicit constexpr nullopt_t(int) noexcept {}
};

constexpr nullopt_t nullopt{0};

class BadOptionalAccess : public std::exception {
  public:
    const char* what() const noexcept override { return "trust::Optional: empty value access"; }
};

/// C++11 implementation of the optional value (fallback for targets below C++17).
/// The member list mirrors the model (`has_value`/`value`/`value_or`/`reset`/`swap`),
/// and the codegen operations (`*`/`!!`/`= nullopt`) are valid member/operator forms.
template <class T>
class Optional {
  public:
    Optional() noexcept
    : m_has(false) {}
    Optional(nullopt_t) noexcept
    : m_has(false) {}
    Optional(const T& v)
    : m_has(false) {
        construct(v);
    }
    Optional(T&& v)
    : m_has(false) {
        construct(std::move(v));
    }
    Optional(const Optional& other)
    : m_has(false) {
        if (other.m_has) {
            construct(other.value_ref());
        }
    }
    Optional(Optional&& other)
    : m_has(false) {
        if (other.m_has) {
            construct(std::move(other.value_ref()));
        }
    }
    ~Optional() { reset(); }

    Optional& operator=(nullopt_t) {
        reset();
        return *this;
    }
    Optional& operator=(const Optional& other) {
        if (this != &other) {
            if (other.m_has) {
                if (m_has) {
                    value_ref() = other.value_ref();
                } else {
                    construct(other.value_ref());
                }
            } else {
                reset();
            }
        }
        return *this;
    }
    Optional& operator=(Optional&& other) {
        if (this != &other) {
            if (other.m_has) {
                if (m_has) {
                    value_ref() = std::move(other.value_ref());
                } else {
                    construct(std::move(other.value_ref()));
                }
            } else {
                reset();
            }
        }
        return *this;
    }
    Optional& operator=(const T& v) {
        if (m_has) {
            value_ref() = v;
        } else {
            construct(v);
        }
        return *this;
    }
    Optional& operator=(T&& v) {
        if (m_has) {
            value_ref() = std::move(v);
        } else {
            construct(std::move(v));
        }
        return *this;
    }

    bool has_value() const noexcept { return m_has; }
    explicit operator bool() const noexcept { return m_has; }

    T& value() & {
        if (!m_has) {
            throw BadOptionalAccess();
        }
        return value_ref();
    }
    const T& value() const& {
        if (!m_has) {
            throw BadOptionalAccess();
        }
        return value_ref();
    }
    T&& value() && {
        if (!m_has) {
            throw BadOptionalAccess();
        }
        return std::move(value_ref());
    }

    T value_or(const T& fallback) const { return m_has ? value_ref() : fallback; }

    T& operator*() & { return value(); }
    const T& operator*() const& { return value(); }
    T&& operator*() && { return std::move(value()); }

    T* operator->() { return &value(); }
    const T* operator->() const { return &value(); }

    void reset() noexcept {
        if (m_has) {
            value_ref().~T();
            m_has = false;
        }
    }

    void swap(Optional& other) {
        if (m_has && other.m_has) {
            using std::swap;
            swap(value_ref(), other.value_ref());
        } else if (m_has) {
            other.construct(std::move(value_ref()));
            reset();
        } else if (other.m_has) {
            construct(std::move(other.value_ref()));
            other.reset();
        }
    }

  private:
    template <class U>
    void construct(U&& v) {
        ::new (static_cast<void*>(m_storage)) T(std::forward<U>(v));
        m_has = true;
    }
    T& value_ref() noexcept { return *reinterpret_cast<T*>(m_storage); }
    const T& value_ref() const noexcept { return *reinterpret_cast<const T*>(m_storage); }

    alignas(T) unsigned char m_storage[sizeof(T)];
    bool m_has;
};

/// Const-view helper for the checked unwrap (`*^opt`): C++11 replacement for C++17
/// `std::as_const` emitted by the code generator for optional unwrap.
template <class T>
constexpr const T& as_const(T& v) noexcept {
    return v;
}

} // namespace trust