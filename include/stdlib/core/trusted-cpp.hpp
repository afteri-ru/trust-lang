// stdlib/trusted-cpp.hpp - trust-специфичные хелперы вокруг стандартных умных указателей C++.
// Владение смарт-ссылками выражается типами std (`std::shared_ptr`/`std::weak_ptr`/`std::unique_ptr`);
// здесь остаётся только то, чего нет в std: проверяемое разыменование (`checked_deref`), RAII-охранник
// доступа (`Locker`), проверяемые захваты (`lock`/`lock_const`), явные конверсии владения
// (`to_shared`/`to_unique`), фабрики-обёртки кодогена и generic `Weak` для guarded-ссылок (`AccessShared`).
// Ошибки — `std::runtime_error` (наследник `std::runtime_error`), без зависимости от FAULT/EXPECT компилятора.

#pragma once

#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

namespace trust {

namespace detail {
[[noreturn]] inline void trusted_cpp_error(const std::string& msg) {
    throw std::runtime_error(msg);
}

/// Непрозрачный release-handle для `Locker` (реализация синхронизации — в sync-заголовке).
class LockRelease {
  public:
    virtual ~LockRelease() = default;
    virtual void unlock() noexcept = 0;
};
} // namespace detail

/// Проверяемое разыменование сырого указателя: null → `std::runtime_error` (не UB).
template <typename T>
inline T& checked_deref(T* ptr) {
    if (!ptr) {
        detail::trusted_cpp_error("dereference of a null reference (nullptr)");
    }
    return *ptr;
}

/// Перегрузка для `T**` (вложенный `ptr<ptr<T>>`): снимает один уровень; null внешний/внутренний → `std::runtime_error`.
template <typename T>
inline T* checked_deref(T** ptr) {
    if (!ptr || !*ptr) {
        detail::trusted_cpp_error("dereference of a null pointer-to-pointer (nullptr)");
    }
    return *ptr;
}

/// RAII-охранник доступа к значению (policy-agnostic): держит `shared_ptr`-снимок (+ release-handle
/// в sync-варианте). Не копируется, перемещается. `operator*`/`operator->`/`get()` несут const
/// доступа по параметру `Const` (`lock_const` даёт `const V&`).
template <typename V, bool Const = false>
class Locker {
  public:
    using ValueType = V;
    using GuardValue = typename std::conditional<Const, const V, V>::type;

    explicit Locker(std::shared_ptr<V> value)
    : value_(std::move(value)) {}
    Locker(std::shared_ptr<V> value, std::shared_ptr<detail::LockRelease> release)
    : value_(std::move(value))
    , release_(std::move(release)) {}
    ~Locker() {
        if (release_) {
            release_->unlock();
        }
    }

    Locker(const Locker&) = delete;
    Locker& operator=(const Locker&) = delete;
    Locker(Locker&&) noexcept = default;
    Locker& operator=(Locker&&) noexcept = default;

    [[nodiscard]] GuardValue& operator*() { return *data(); }
    [[nodiscard]] const V& operator*() const { return *data(); }
    [[nodiscard]] GuardValue* operator->() { return data(); }
    [[nodiscard]] const V* operator->() const { return data(); }
    [[nodiscard]] GuardValue& get() { return *data(); }
    [[nodiscard]] const V& get() const { return *data(); }
    [[nodiscard]] explicit operator bool() const noexcept { return data() != nullptr; }

    [[nodiscard]] GuardValue* data() noexcept { return value_.get(); }
    [[nodiscard]] const V* data() const noexcept { return value_.get(); }

  private:
    std::shared_ptr<V> value_;
    std::shared_ptr<detail::LockRelease> release_;
};

/// Проверяемый захват `std::shared_ptr` (null → `std::runtime_error`).
template <typename V>
[[nodiscard]] inline Locker<V, false> lock(const std::shared_ptr<V>& sp) {
    if (!sp) {
        detail::trusted_cpp_error("lock: null shared reference");
    }
    return Locker<V, false>(sp);
}

template <typename V>
[[nodiscard]] inline Locker<V, true> lock_const(const std::shared_ptr<V>& sp) {
    if (!sp) {
        detail::trusted_cpp_error("lock: null shared reference");
    }
    return Locker<V, true>(sp);
}

template <typename V>
[[nodiscard]] inline std::optional<Locker<V, false>> try_lock(const std::shared_ptr<V>& sp) noexcept {
    if (!sp) {
        return std::nullopt;
    }
    return Locker<V, false>(sp);
}

template <typename V>
[[nodiscard]] inline std::optional<Locker<V, true>> try_lock_const(const std::shared_ptr<V>& sp) noexcept {
    if (!sp) {
        return std::nullopt;
    }
    return Locker<V, true>(sp);
}

/// Фабрика владельца-ссылки по ПОЛНОМУ C++-типу владельца (`std::shared_ptr<T>`, `std::unique_ptr<T[,D]>`,
/// `trust::AccessShared<T,Policy[,Impl]>`): единый словарь операций для всех видов владения ([fact.owner]/[reference.operation-contract]) —
/// кодоген не ветвится по виду ссылки. Специализации регистрируют сами владельцы.
template <typename Owner>
struct OwnerFactory;

/// Создание владельца из ЗНАЧЕНИЯ: фактический тип сохраняется, если он производный от pointee
/// (ковариантность без среза); иначе значение приводится/конструируется как pointee.
template <typename Owner, typename U>
[[nodiscard]] inline Owner ref_from_value(U&& value) {
    return OwnerFactory<Owner>::fromValue(std::forward<U>(value));
}

/// In-place конструирование pointee в control block владельца (`make_shared`-паритет).
template <typename Owner, typename... Args>
[[nodiscard]] inline Owner ref_from_emplace(Args&&... args) {
    return OwnerFactory<Owner>::fromEmplace(std::forward<Args>(args)...);
}

/// In-place конструирование ПРОИЗВОДНОГО типа `Actual` (динамический тип не срезается).
template <typename Owner, typename Actual, typename... Args>
[[nodiscard]] inline Owner ref_from_emplace_as(Args&&... args) {
    return OwnerFactory<Owner>::template fromEmplaceAs<Actual>(std::forward<Args>(args)...);
}

template <typename V>
struct OwnerFactory<std::shared_ptr<V>> {
    template <typename U>
    [[nodiscard]] static std::shared_ptr<V> fromValue(U&& value) {
        using Actual = std::decay_t<U>;
        if constexpr (std::is_base_of_v<V, Actual>) {
            return std::make_shared<Actual>(std::forward<U>(value));
        } else {
            return std::make_shared<V>(V(std::forward<U>(value)));
        }
    }
    template <typename... Args>
    [[nodiscard]] static std::shared_ptr<V> fromEmplace(Args&&... args) {
        return std::make_shared<V>(std::forward<Args>(args)...);
    }
    template <typename Actual, typename... Args>
    [[nodiscard]] static std::shared_ptr<V> fromEmplaceAs(Args&&... args) {
        return std::make_shared<Actual>(std::forward<Args>(args)...);
    }
};

template <typename V, typename D>
struct OwnerFactory<std::unique_ptr<V, D>> {
    template <typename U>
    [[nodiscard]] static std::unique_ptr<V, D> fromValue(U&& value) {
        return std::unique_ptr<V, D>(new V(std::forward<U>(value)), D{});
    }
};

/// Проверяемые касты `shared`/`weak` — единый словарь операций C++-бэкенда (кодоген не собирает
/// `std::dynamic_pointer_cast`/`std::static_pointer_cast` строкой). Слабый источник сначала
/// апгрейдится (`lock()`); истёкшая weak даёт пустой результат.
template <typename T, typename V>
[[nodiscard]] inline std::shared_ptr<T> shared_downcast(const std::shared_ptr<V>& src) {
    return std::dynamic_pointer_cast<T>(src);
}

template <typename T, typename V>
[[nodiscard]] inline std::shared_ptr<T> shared_upcast(const std::shared_ptr<V>& src) {
    return std::static_pointer_cast<T>(src);
}

template <typename T, typename V>
[[nodiscard]] inline std::shared_ptr<T> weak_downcast(const std::weak_ptr<V>& src) {
    return std::dynamic_pointer_cast<T>(src.lock());
}

/// `adopt` внешнего ресурса с deleter'ом (std-паритет `shared_ptr(ptr, deleter)`).
template <typename V, typename P, typename D>
[[nodiscard]] inline std::shared_ptr<V> shared_adopt(P ptr, D deleter) {
    return ptr ? std::shared_ptr<V>(ptr, std::move(deleter)) : std::shared_ptr<V>();
}

/// `adopt` внешнего ресурса в эксклюзивное владение с deleter'ом D.
template <typename V, typename D, typename P>
[[nodiscard]] inline std::unique_ptr<V, D> unique_adopt(P ptr, D deleter) {
    return std::unique_ptr<V, D>(ptr, std::move(deleter));
}

/// PROMOTE `unique → shared` (control block создаётся, источник опустошается).
template <typename V, typename D>
[[nodiscard]] inline std::shared_ptr<V> to_shared(std::unique_ptr<V, D>&& unique) {
    return std::shared_ptr<V>(std::move(unique));
}

/// DEMOTE `shared → unique` (требует единственного владельца; переносит значение — идентичность объекта
/// меняется; источник опустошается).
template <typename V>
[[nodiscard]] inline std::unique_ptr<V> to_unique(std::shared_ptr<V>&& shared) {
    if (!shared) {
        detail::trusted_cpp_error("to_unique: null shared reference");
    }
    if (shared.use_count() != 1) {
        detail::trusted_cpp_error("to_unique: shared reference has other owners");
    }
    std::unique_ptr<V> result = std::make_unique<V>(std::move(*shared));
    shared.reset();
    return result;
}

/// Generic `Weak` — обёртка над слабым наблюдателем владельца, предоставляющего контракт
/// `ValueType`/`WeakType`/`SharedType`/`get_shared()`/`make_auto()`/`make_auto_const()`.
/// Используется guarded-ссылкой `AccessShared` (`weak<T, Policy>`); plain `weak<T>` — `std::weak_ptr<T>`.
template <typename T>
class Weak {
  public:
    using ValueType = typename T::ValueType;
    using WeakType = typename T::WeakType;
    using SharedType = typename T::SharedType;

    Weak()
    : weak_ptr_() {}
    explicit Weak(const T& ptr)
    : weak_ptr_(ptr.get_shared()) {}
    Weak(const Weak& other)
    : weak_ptr_(other.weak_ptr_) {}

    template <typename U, typename = std::enable_if_t<!std::is_same_v<U, T> && std::is_convertible_v<typename U::SharedType, SharedType>>>
    explicit Weak(const U& ptr)
    : weak_ptr_(ptr.get_shared()) {}

    template <typename U, typename = std::enable_if_t<std::is_convertible_v<typename U::SharedType, SharedType>>>
    Weak(const Weak<U>& other) noexcept
    : weak_ptr_(other.lock()) {}

    Weak& operator=(const Weak& other) {
        weak_ptr_ = other.weak_ptr_;
        return *this;
    }

    template <typename U, typename = std::enable_if_t<std::is_convertible_v<typename U::SharedType, SharedType>>>
    Weak& operator=(const Weak<U>& other) noexcept {
        weak_ptr_ = other.lock();
        return *this;
    }

    Weak(Weak&& other) noexcept
    : weak_ptr_(std::move(other.weak_ptr_)) {
        other.weak_ptr_.reset();
    }
    Weak& operator=(Weak&& other) noexcept {
        weak_ptr_ = std::move(other.weak_ptr_);
        other.weak_ptr_.reset();
        return *this;
    }

    Weak& operator=(const T& ptr) {
        weak_ptr_ = ptr.get_shared();
        return *this;
    }

    /// UPGRADE без исключения (std::weak_ptr::lock-семантика): истёкшая слабая ссылка → пустой владелец.
    /// Проверка жизни и исключение — в точке захвата (`trust::lock`/`lock_const`, `**w`).
    [[nodiscard]] SharedType lock() const { return weak_ptr_.lock(); }

    /// Сброс в пустое наблюдаемое состояние (handle-API `= _`).
    void reset() noexcept { weak_ptr_.reset(); }

    [[nodiscard]] std::optional<Locker<ValueType, false>> try_lock() const noexcept {
        SharedType shared = lock();
        if (!shared) {
            return std::nullopt;
        }
        return T::try_make_auto(shared);
    }

    [[nodiscard]] std::optional<Locker<ValueType, true>> try_lock_const() const noexcept {
        SharedType shared = lock();
        if (!shared) {
            return std::nullopt;
        }
        return T::try_make_auto_const(shared);
    }

    [[nodiscard]] explicit operator bool() const noexcept { return !weak_ptr_.expired(); }
    [[nodiscard]] bool has_value() const noexcept { return !weak_ptr_.expired(); }
    [[nodiscard]] bool expired() const noexcept { return weak_ptr_.expired(); }

  private:
    WeakType weak_ptr_;
};

/// UPGRADE слабой ссылки во владеющую: plain weak — `std::weak_ptr<T>::lock()`; guarded weak —
/// `Weak<T>::lock()` + `T::from_shared_ptr`. Истёкшая ссылка → пустой владелец (без исключения).
template <typename V>
[[nodiscard]] inline std::shared_ptr<V> weak_upgrade(const std::weak_ptr<V>& weak) {
    return weak.lock();
}

template <typename T>
[[nodiscard]] inline T weak_upgrade(const Weak<T>& weak) {
    return T::from_shared_ptr(weak.lock());
}

/// Проверяемый захват guarded-слабой ссылки (`Weak<AccessShared>`) — зеркало `lock(std::shared_ptr)`:
/// внешняя проверка пустоты (истёкшая → `std::runtime_error`), затем захват через `T::make_auto*`.
template <typename T>
[[nodiscard]] inline Locker<typename T::ValueType, false> lock(const Weak<T>& weak) {
    auto shared = weak.lock();
    if (!shared) {
        detail::trusted_cpp_error("lock: expired weak reference");
    }
    return T::make_auto(shared);
}

template <typename T>
[[nodiscard]] inline Locker<typename T::ValueType, true> lock_const(const Weak<T>& weak) {
    auto shared = weak.lock();
    if (!shared) {
        detail::trusted_cpp_error("lock: expired weak reference");
    }
    return T::make_auto_const(shared);
}

/// Единая handle-API-проверка наличия/жизни ссылки (кодоген не ветвится по виду):
/// `shared` — непустой владелец; `weak` — наблюдатель не истёк.
template <typename V>
[[nodiscard]] inline bool has_value(const std::shared_ptr<V>& ptr) noexcept {
    return static_cast<bool>(ptr);
}

template <typename V>
[[nodiscard]] inline bool has_value(const std::weak_ptr<V>& weak) noexcept {
    return !weak.expired();
}

template <typename T>
[[nodiscard]] inline bool has_value(const Weak<T>& weak) noexcept {
    return weak.has_value();
}

/// Маркеры handle-API ссылочных видов (объявлены в `mem.src`; C++-носителей у маркеров нет).
struct SharedHandle {};
struct WeakHandle {};

} // namespace trust
