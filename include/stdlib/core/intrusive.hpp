// stdlib/intrusive.hpp - header-only intrusive smart pointer (strong reference).
//
// std не имеет аналога intrusive_ptr; trust предоставляет минимальный контракт:
//   * `IntrusiveBase` — встроенный атомарный счётчик ссылок (наследуйте от него);
//   * ADL-хуки `intrusive_ptr_add_ref(T*)` / `intrusive_ptr_release(T*)` — переопределяемы
//     для собственных типов (без наследования IntrusiveBase);
//   * `IntrusivePtr<T>` — сильная ссылка: копирование добавляет ссылку, перемещение крадёт,
//     разыменование проверяет null (`trust::Error`, не UB), `downcast`/`upcast` — SFINAE для
//     полиморфных типов, `std::hash`/free `swap`, `make_intrusive<T>(...)`/`intrusive_from_raw`.
// Тип представляет только сильную ссылку (weak-intrusive контракт не предоставляется).

#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <type_traits>
#include <utility>

#include "trust/error.hpp"
#include "trusted-cpp.hpp"

namespace trust {

/// Базовый класс для intrusive-совместимых объектов: атомарный счётчик ссылок.
/// Конструкторы/присваивания НЕ копируют счётчик (новый объект начинает с нуля).
class IntrusiveBase {
  public:
    IntrusiveBase() noexcept = default;
    IntrusiveBase(const IntrusiveBase&) noexcept {}
    IntrusiveBase& operator=(const IntrusiveBase&) noexcept { return *this; }
    IntrusiveBase(IntrusiveBase&&) noexcept {}
    IntrusiveBase& operator=(IntrusiveBase&&) noexcept { return *this; }
    virtual ~IntrusiveBase() = default;

    [[nodiscard]] std::size_t useCount() const noexcept { return refs_.load(std::memory_order_relaxed); }

    void addRef() const noexcept { refs_.fetch_add(1, std::memory_order_relaxed); }
    bool releaseRef() const noexcept { return refs_.fetch_sub(1, std::memory_order_acq_rel) == 1; }

  private:
    mutable std::atomic<std::size_t> refs_{0};
};

/// ADL-хуки по умолчанию: для типов, наследующих `IntrusiveBase`.
template <typename T, typename std::enable_if<std::is_base_of<IntrusiveBase, T>::value, int>::type = 0>
inline void intrusive_ptr_add_ref(const T* p) noexcept {
    static_cast<const IntrusiveBase*>(p)->addRef();
}

template <typename T, typename std::enable_if<std::is_base_of<IntrusiveBase, T>::value, int>::type = 0>
inline void intrusive_ptr_release(const T* p) noexcept {
    if (static_cast<const IntrusiveBase*>(p)->releaseRef()) {
        delete p;
    }
}

template <typename T>
class IntrusivePtr {
  public:
    using ValueType = T;

    IntrusivePtr() noexcept
    : ptr_(nullptr) {}

    /// Явный захват сырого указателя; `add_ref = true` добавляет ссылку (стандартный контракт).
    explicit IntrusivePtr(T* p, bool add_ref = true) noexcept
    : ptr_(p) {
        if (ptr_ != nullptr && add_ref) {
            intrusive_ptr_add_ref(ptr_);
        }
    }

    IntrusivePtr(const IntrusivePtr& other) noexcept
    : ptr_(other.ptr_) {
        if (ptr_ != nullptr) {
            intrusive_ptr_add_ref(ptr_);
        }
    }

    template <typename U, typename std::enable_if<std::is_convertible<U*, T*>::value && !std::is_same<U, T>::value, int>::type = 0>
    IntrusivePtr(const IntrusivePtr<U>& other) noexcept
    : ptr_(other.get()) {
        if (ptr_ != nullptr) {
            intrusive_ptr_add_ref(ptr_);
        }
    }

    IntrusivePtr(IntrusivePtr&& other) noexcept
    : ptr_(other.detach()) {}

    template <typename U, typename std::enable_if<std::is_convertible<U*, T*>::value && !std::is_same<U, T>::value, int>::type = 0>
    IntrusivePtr(IntrusivePtr<U>&& other) noexcept
    : ptr_(other.detach()) {}

    ~IntrusivePtr() {
        if (ptr_ != nullptr) {
            intrusive_ptr_release(ptr_);
        }
    }

    IntrusivePtr& operator=(const IntrusivePtr& other) noexcept {
        if (other.ptr_ != ptr_) {
            IntrusivePtr(other).swap(*this);
        }
        return *this;
    }

    template <typename U, typename std::enable_if<std::is_convertible<U*, T*>::value && !std::is_same<U, T>::value, int>::type = 0>
    IntrusivePtr& operator=(const IntrusivePtr<U>& other) noexcept {
        IntrusivePtr(other).swap(*this);
        return *this;
    }

    IntrusivePtr& operator=(IntrusivePtr&& other) noexcept {
        if (this != &other) {
            if (ptr_ == other.ptr_) {
                other.reset(); // тот же объект: освобождаем ссылку источника, своя остаётся
            } else {
                IntrusivePtr(std::move(other)).swap(*this);
            }
        }
        return *this;
    }

    template <typename U, typename std::enable_if<std::is_convertible<U*, T*>::value && !std::is_same<U, T>::value, int>::type = 0>
    IntrusivePtr& operator=(IntrusivePtr<U>&& other) noexcept {
        if (ptr_ == other.get()) {
            other.reset();
        } else {
            IntrusivePtr(std::move(other)).swap(*this);
        }
        return *this;
    }

    /// Проверяемое разыменование: null → `trust::Error` (не UB); единый владелец правила —
    /// `trust::checked_deref` (`trusted-cpp.hpp`).
    [[nodiscard]] T& operator*() const { return trust::checked_deref(ptr_); }

    [[nodiscard]] T* operator->() const { return &trust::checked_deref(ptr_); }

    [[nodiscard]] T* get() const noexcept { return ptr_; }

    /// Логическая конверсия языка (`Bool(): Bool`); зеркало `explicit operator bool`.
    [[nodiscard]] bool Bool() const noexcept { return ptr_ != nullptr; }
    [[nodiscard]] explicit operator bool() const noexcept { return ptr_ != nullptr; }

    /// Сброс (при `p == ptr_` — no-op: self-reset guard).
    void reset(T* p = nullptr) noexcept {
        if (p == ptr_) {
            return;
        }
        IntrusivePtr(p).swap(*this);
    }

    /// Отдать сырой указатель БЕЗ release (владение переходит вызывающему).
    [[nodiscard]] T* detach() noexcept {
        T* p = ptr_;
        ptr_ = nullptr;
        return p;
    }

    void swap(IntrusivePtr& other) noexcept {
        T* tmp = ptr_;
        ptr_ = other.ptr_;
        other.ptr_ = tmp;
    }

    /// Число сильных ссылок; контракт `IntrusiveBase` (для ADL-only типов не поддерживается).
    [[nodiscard]] std::size_t use_count() const noexcept {
        static_assert(std::is_base_of<IntrusiveBase, T>::value, "IntrusivePtr::use_count requires IntrusiveBase");
        if (ptr_ == nullptr) {
            return 0;
        }
        return static_cast<const IntrusiveBase*>(ptr_)->useCount();
    }

    /// Понижающий каст полиморфного объекта (`Base → Derived`); провал → `trust::Error`.
    template <typename U>
    [[nodiscard]] typename std::enable_if<std::is_polymorphic<T>::value && std::is_base_of<T, U>::value, IntrusivePtr<U>>::type downcast() const {
        U* p = dynamic_cast<U*>(ptr_);
        if (p == nullptr) {
            throw trust::Error("IntrusivePtr: downcast failed");
        }
        return IntrusivePtr<U>(p);
    }

    /// Повышающий каст (`Derived → Base`) — статический, без RTTI.
    template <typename U>
    [[nodiscard]] typename std::enable_if<std::is_base_of<U, T>::value, IntrusivePtr<U>>::type upcast() const {
        return IntrusivePtr<U>(static_cast<U*>(ptr_));
    }

  private:
    T* ptr_;
};

/// Создание объекта в куче и владение им (счётчик = 1).
template <typename T, typename... Args>
[[nodiscard]] inline IntrusivePtr<T> make_intrusive(Args&&... args) {
    return IntrusivePtr<T>(new T(std::forward<Args>(args)...));
}

/// Захват сырого указателя, уже несущего одну ссылку (например, после `detach()`), без add_ref.
template <typename T>
[[nodiscard]] inline IntrusivePtr<T> intrusive_from_raw(T* p) noexcept {
    return IntrusivePtr<T>(p, /*add_ref=*/false);
}

template <typename T>
inline void swap(IntrusivePtr<T>& a, IntrusivePtr<T>& b) noexcept {
    a.swap(b);
}

template <typename T, typename U>
[[nodiscard]] inline bool operator==(const IntrusivePtr<T>& a, const IntrusivePtr<U>& b) noexcept {
    return a.get() == b.get();
}

template <typename T, typename U>
[[nodiscard]] inline bool operator!=(const IntrusivePtr<T>& a, const IntrusivePtr<U>& b) noexcept {
    return a.get() != b.get();
}

template <typename T>
[[nodiscard]] inline bool operator==(const IntrusivePtr<T>& a, std::nullptr_t) noexcept {
    return a.get() == nullptr;
}

template <typename T>
[[nodiscard]] inline bool operator!=(const IntrusivePtr<T>& a, std::nullptr_t) noexcept {
    return a.get() != nullptr;
}

} // namespace trust

namespace std {
template <typename T>
struct hash<trust::IntrusivePtr<T>> {
    [[nodiscard]] std::size_t operator()(const trust::IntrusivePtr<T>& p) const noexcept { return std::hash<T*>{}(p.get()); }
};
} // namespace std
