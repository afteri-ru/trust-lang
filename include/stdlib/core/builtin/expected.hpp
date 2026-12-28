#pragma once

// Companion header of the built-in `std::expected` family (see `expected.src`).
// The model selects the C++ representation by target standard (`@_OPTION_SWITCH_`):
//   * C++23+ : `%std::expected`/`%std::unexpected`/`%std::bad_expected_access` (canonical
//              std types, full C++ ABI); `<expected>` is pulled below.
//   * C++11..20: these types do not exist; the model binds the trust implementations
//              `trust::Expected<T,E>`, `trust::Unexpected<E>`, `trust::BadExpectedAccess<E>`
//              with the same member list (has_value/value/error/value_or/swap, operator*).
// The header is C++11-valid and safe under C++23+ as well.

#include <exception>
#include <stdexcept>
#include <type_traits>
#include <utility>

#if (defined(__cplusplus) && __cplusplus >= 202302L) && defined(__has_include)
#if __has_include(<expected>)
#include <expected>
#define TRUST_HAS_STD_EXPECTED 1
#endif
#endif

namespace trust {

template <class E>
class BadExpectedAccess : public std::exception {
  public:
    explicit BadExpectedAccess(E ee)
    : m_error(std::move(ee)) {}
    const char* what() const noexcept override { return "trust::Expected: no value"; }
    E& error() noexcept { return m_error; }
    const E& error() const noexcept { return m_error; }

  private:
    E m_error;
};

template <class E>
class Unexpected {
  public:
    explicit Unexpected(const E& ee)
    : m_error(ee) {}
    explicit Unexpected(E&& ee)
    : m_error(std::move(ee)) {}
    const E& error() const noexcept { return m_error; }
    E& error() noexcept { return m_error; }

  private:
    E m_error;
};

/// C++11 implementation of the expected value (fallback for targets below C++23).
/// Mirrors the model (`has_value`/`value`/`error`/`value_or`/`swap`, `operator*`).
template <class T, class E>
class Expected {
  public:
    Expected()
    : m_has(true) {
        construct(T());
    }
    Expected(const T& v)
    : m_has(true) {
        construct(v);
    }
    Expected(T&& v)
    : m_has(true) {
        construct(std::move(v));
    }
    explicit Expected(const Unexpected<E>& u)
    : m_has(false) {
        construct_error(u.error());
    }
    explicit Expected(Unexpected<E>&& u)
    : m_has(false) {
        construct_error(std::move(u.error()));
    }
    Expected(const Expected& other)
    : m_has(other.m_has) {
        if (m_has) {
            construct(other.value_ref());
        } else {
            construct_error(other.error_ref());
        }
    }
    Expected(Expected&& other)
    : m_has(other.m_has) {
        if (m_has) {
            construct(std::move(other.value_ref()));
        } else {
            construct_error(std::move(other.error_ref()));
        }
    }
    ~Expected() { destroy(); }

    Expected& operator=(const Expected& other) {
        if (this != &other) {
            assign_from(other);
        }
        return *this;
    }
    Expected& operator=(Expected&& other) {
        if (this != &other) {
            if (other.m_has) {
                if (m_has) {
                    value_ref() = std::move(other.value_ref());
                } else {
                    destroy();
                    construct(std::move(other.value_ref()));
                }
            } else {
                if (!m_has) {
                    error_ref() = std::move(other.error_ref());
                } else {
                    destroy();
                    construct_error(std::move(other.error_ref()));
                }
            }
        }
        return *this;
    }

    bool has_value() const noexcept { return m_has; }
    explicit operator bool() const noexcept { return m_has; }

    T& value() & {
        if (!m_has) {
            throw BadExpectedAccess<E>(error_ref());
        }
        return value_ref();
    }
    const T& value() const& {
        if (!m_has) {
            throw BadExpectedAccess<E>(error_ref());
        }
        return value_ref();
    }
    T&& value() && {
        if (!m_has) {
            throw BadExpectedAccess<E>(error_ref());
        }
        return std::move(value_ref());
    }

    E& error() & {
        if (m_has) {
            throw std::logic_error("trust::Expected: error() called on a value");
        }
        return error_ref();
    }
    const E& error() const& {
        if (m_has) {
            throw std::logic_error("trust::Expected: error() called on a value");
        }
        return error_ref();
    }

    T value_or(const T& fallback) const { return m_has ? value_ref() : fallback; }

    T& operator*() & { return value(); }
    const T& operator*() const& { return value(); }
    T&& operator*() && { return std::move(value()); }

    T* operator->() { return &value(); }
    const T* operator->() const { return &value(); }

    void swap(Expected& other) {
        if (m_has && other.m_has) {
            using std::swap;
            swap(value_ref(), other.value_ref());
        } else if (!m_has && !other.m_has) {
            using std::swap;
            swap(error_ref(), other.error_ref());
        } else if (m_has) {
            E moved_error(std::move(other.error_ref()));
            other.destroy();
            other.construct(std::move(value_ref()));
            destroy();
            construct_error(std::move(moved_error));
        } else {
            T moved_value(std::move(other.value_ref()));
            other.destroy();
            other.construct_error(std::move(error_ref()));
            destroy();
            construct(std::move(moved_value));
        }
    }

  private:
    void assign_from(const Expected& other) {
        if (other.m_has) {
            if (m_has) {
                value_ref() = other.value_ref();
            } else {
                destroy();
                construct(other.value_ref());
            }
        } else {
            if (!m_has) {
                error_ref() = other.error_ref();
            } else {
                destroy();
                construct_error(other.error_ref());
            }
        }
    }
    template <class U>
    void construct(U&& v) {
        ::new (static_cast<void*>(m_value)) T(std::forward<U>(v));
        m_has = true;
    }
    template <class U>
    void construct_error(U&& v) {
        ::new (static_cast<void*>(m_error)) E(std::forward<U>(v));
        m_has = false;
    }
    void destroy() noexcept {
        if (m_has) {
            value_ref().~T();
        } else {
            error_ref().~E();
        }
    }
    T& value_ref() noexcept { return *reinterpret_cast<T*>(m_value); }
    const T& value_ref() const noexcept { return *reinterpret_cast<const T*>(m_value); }
    E& error_ref() noexcept { return *reinterpret_cast<E*>(m_error); }
    const E& error_ref() const noexcept { return *reinterpret_cast<const E*>(m_error); }

    alignas(T) unsigned char m_value[sizeof(T)];
    alignas(E) unsigned char m_error[sizeof(E)];
    bool m_has;
};

/// C++11 fallback for `std::expected<void, E>` (mirrors the C++23 specialization):
/// value state carries no payload; `value()` throws `BadExpectedAccess<E>` on an error.
template <class E>
class Expected<void, E> {
  public:
    Expected()
    : m_has(true) {}
    explicit Expected(const Unexpected<E>& u)
    : m_has(false) {
        construct_error(u.error());
    }
    explicit Expected(Unexpected<E>&& u)
    : m_has(false) {
        construct_error(std::move(u.error()));
    }
    Expected(const Expected& other)
    : m_has(other.m_has) {
        if (!m_has) {
            construct_error(other.error_ref());
        }
    }
    Expected(Expected&& other)
    : m_has(other.m_has) {
        if (!m_has) {
            construct_error(std::move(other.error_ref()));
        }
    }
    ~Expected() { destroy(); }

    Expected& operator=(const Expected& other) {
        if (this != &other) {
            if (other.m_has) {
                destroy();
                m_has = true;
            } else {
                assign_error(other.error_ref());
            }
        }
        return *this;
    }
    Expected& operator=(Expected&& other) {
        if (this != &other) {
            if (other.m_has) {
                destroy();
                m_has = true;
            } else {
                assign_error(std::move(other.error_ref()));
            }
        }
        return *this;
    }

    bool has_value() const noexcept { return m_has; }
    explicit operator bool() const noexcept { return m_has; }

    void value() const {
        if (!m_has) {
            throw BadExpectedAccess<E>(error_ref());
        }
    }
    void operator*() const { value(); }

    E& error() & {
        if (m_has) {
            throw std::logic_error("trust::Expected: error() called on a value");
        }
        return error_ref();
    }
    const E& error() const& {
        if (m_has) {
            throw std::logic_error("trust::Expected: error() called on a value");
        }
        return error_ref();
    }

    void swap(Expected& other) {
        if (m_has && other.m_has) {
            return;
        }
        if (!m_has && !other.m_has) {
            using std::swap;
            swap(error_ref(), other.error_ref());
            return;
        }
        if (m_has) {
            E moved_error(std::move(other.error_ref()));
            other.destroy();
            other.m_has = true;
            destroy();
            construct_error(std::move(moved_error));
        } else {
            E moved_error(std::move(error_ref()));
            destroy();
            m_has = true;
            other.destroy();
            other.construct_error(std::move(moved_error));
        }
    }

  private:
    void assign_error(const E& e) {
        if (!m_has) {
            error_ref() = e;
        } else {
            m_has = false;
            construct_error(e);
        }
    }
    void assign_error(E&& e) {
        if (!m_has) {
            error_ref() = std::move(e);
        } else {
            m_has = false;
            construct_error(std::move(e));
        }
    }
    template <class U>
    void construct_error(U&& v) {
        ::new (static_cast<void*>(m_error)) E(std::forward<U>(v));
        m_has = false;
    }
    void destroy() noexcept {
        if (!m_has) {
            error_ref().~E();
        }
    }
    E& error_ref() noexcept { return *reinterpret_cast<E*>(m_error); }
    const E& error_ref() const noexcept { return *reinterpret_cast<const E*>(m_error); }

    alignas(E) unsigned char m_error[sizeof(E)];
    bool m_has;
};

} // namespace trust
