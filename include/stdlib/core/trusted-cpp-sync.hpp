// stdlib/trusted-cpp-sync.hpp - MULTI-THREADED reference type (AccessShared<V, Policy>).
// SEPARATE header, included ONLY when cross-thread synchronization is required. The plain variant
// (trust/trusted-cpp.hpp) provides checked_deref/Locker and std-ownership helpers without any
// synchronization primitive; this header adds synchronized `AccessShared`/guarded `Weak` on top.
// Locker (defined in trust/trusted-cpp.hpp) is POLICY-AGNOSTIC: it does NOT know the sync method
// (which policy, shared vs exclusive, timeout). Here AccessShared owns the policy (Policy template
// parameter) and hands Locker an opaque release handle (detail::SyncRelease) whose unlock() is
// called by the Locker destructor.
// Built-in access-synchronization policies (registered in the TypeSystem as built-in types
// under Group::kSync, marked with the `sync` attribute; referenced by name as the 2nd argument
// of @[reftype("shared"/"weak", <policy>)@]):
//   AccessSingleThread - object usable ONLY in the thread where it was created;
//   AccessMutex        - plain exclusive mutex;
//   AccessRwMutex      - timed read/write mutex (shared read-only / exclusive write).
// All policies embed the DEADLOCK DETECTOR: a timed capture against the configurable global timeout
// (default SyncTimeoutDeadlock = 5s, trust::runtime::syncDeadlockTimeout / -fsync-deadlock=... /
// --trust:fsync-deadlock=...). Timeout semantics (single value, no boolean flag): >0 - wait up to
// that and report a deadlock on expiry; 0 - no wait (non-blocking); <0 - block forever (detector
// off, classic mutex). On a positive timeout the blocking lock() throws std::runtime_error (deadlock).
// Delivery: package file `include/stdlib/trusted-cpp-sync.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include/stdlib).
// RE-ENTRANCY: shared_timed_mutex is NOT recursive. Taking a lock_const() (shared) while already
// holding lock() (exclusive) on the SAME object within one thread is a user error -> self-deadlock
// / UB. It is NOT detected here (would require thread-local ownership tracking); do not re-lock the
// same synchronized object re-entrantly.

#pragma once

#include <chrono>
#include <cstdint>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "trusted-cpp.hpp"

namespace trust {

// Sync timeouts. SyncTimeoutType is std::chrono::milliseconds (signed). Semantics of a blocking
// timeout value:
//   >0 - wait up to that many ms; on expiry the blocking lock() reports a deadlock;
//   0  - no wait (non-blocking, try-once);
//   <0 - wait until the end (block forever, deadlock detector disabled).
// SyncTimeoutNoWait = 0 (default for try_lock*). The default blocking timeout is the named
// constant SyncTimeoutDeadlock (5s) - the SINGLE source of the default for both the runtime and
// the -fsync-deadlock option. It is overridable at compile time (-fsync-deadlock=<ms|s|nano>) and
// at program start by the system option --trust:fsync-deadlock=<ms|s|nano> (or
// --trust:no-fsync-deadlock to block forever).
using SyncTimeoutType = std::chrono::milliseconds;
inline constexpr SyncTimeoutType SyncTimeoutNoWait = std::chrono::milliseconds(0);
inline constexpr SyncTimeoutType SyncTimeoutBlockForever = std::chrono::milliseconds(-1);
/// ЕДИНЫЙ дефолт таймаута детектора взаимной блокировки (5s): и для рантайма, и для опции.
inline constexpr SyncTimeoutType SyncTimeoutDeadlock = std::chrono::seconds(5);

// Runtime configuration of the deadlock detector (applies to EVERY sync object).
// Default: SyncTimeoutDeadlock (5s). Single timeout value with 0/-1/+ semantics (see above) -
// NO separate boolean "enabled" flag.
namespace runtime {

/// Глобальный таймаут детектора взаимной блокировки (все объекты синхронизации). Дефолт 5s.
inline SyncTimeoutType& syncDeadlockTimeoutRef() {
    static SyncTimeoutType d = SyncTimeoutDeadlock;
    return d;
}
[[nodiscard]] inline SyncTimeoutType syncDeadlockTimeout() {
    return syncDeadlockTimeoutRef();
}

/// Установка таймаута детектора (положительный - таймаут; 0 - без ожидания; <0 - ждать до конца).
inline void setSyncDeadlockTimeout(SyncTimeoutType t) {
    syncDeadlockTimeoutRef() = t;
}

/// Разбор значения времени с суффиксом (единицы из <chrono>): "5" (секунды), "5s", "500ms",
/// "5000000ns"/"5nano". БЕЗ суффикса - СЕКУНДЫ. Возвращает false при некорректном вводе.
inline bool parseSyncDuration(std::string_view s, SyncTimeoutType& out) {
    if (s.empty()) {
        return false;
    }
    // Отделяем числовую часть от суффикса.
    std::size_t i = 0;
    while (i < s.size() && (s[i] >= '0' && s[i] <= '9')) {
        ++i;
    }
    if (i == 0) {
        return false;
    }
    uint64_t value = 0;
    for (std::size_t j = 0; j < i; ++j) {
        if (value > (std::numeric_limits<uint64_t>::max() - static_cast<uint64_t>(s[j] - '0')) / 10) {
            return false; // переполнение
        }
        value = value * 10 + static_cast<uint64_t>(s[j] - '0');
    }
    const std::string_view suffix = s.substr(i);
    if (suffix.empty() || suffix == "s") {
        out = std::chrono::duration_cast<SyncTimeoutType>(std::chrono::seconds(value));
    } else if (suffix == "ms") {
        out = std::chrono::milliseconds(value);
    } else if (suffix == "nano" || suffix == "ns" || suffix == "n") {
        out = std::chrono::duration_cast<SyncTimeoutType>(std::chrono::nanoseconds(value));
    } else {
        return false;
    }
    return true;
}

/// Разбор строки времени с fallback: при некорректном вводе возвращает fallback (обычно
/// глобальный дефолт SyncTimeoutDeadlock). ЕДИНЫЙ источник для транспилятора (пер-объектный
/// таймаут reftype) и рантайма.
[[nodiscard]] inline SyncTimeoutType syncTimeoutFromString(std::string_view s, SyncTimeoutType fallback) {
    SyncTimeoutType t;
    return parseSyncDuration(s, t) ? t : fallback;
}

/// Установка таймаута из строки (s|ms|nano, без суффикса = секунды). Возвращает false при
/// некорректном значении. Используется транспилятором для compile-time дефолта
/// (-fsync-deadlock=...): в начало main встраивается вызов этой функции.
inline bool setSyncDeadlockFromString(std::string_view s) {
    SyncTimeoutType t;
    if (!parseSyncDuration(s, t)) {
        return false;
    }
    syncDeadlockTimeoutRef() = t;
    return true;
}

/// Применяет системные опции среды (единый префикс `--trust:`, собранные parseArgs в
/// `ParsedArgs::env`). Обрабатываются ДО программно-специфичных аргументов main и НЕ передаются
/// в программу. Тот же стандартный сценарий, что и compile-time флаги:
///   --trust:fsync-deadlock=<ms|s|nano>  - перекрыть таймаут детектора (= -fsync-deadlock=...);
///   --trust:fno-sync-deadlock           - детектор выключен, блокировка до конца (= -fno-sync-deadlock).
inline void applySystemEnv(const std::vector<std::string>& env) {
    // C++17-совместимая замена `std::string_view::starts_with` (C++20).
    const auto startsWith = [](std::string_view s, std::string_view prefix) noexcept {
        return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
    };
    for (const std::string& arg : env) {
        const std::string_view v(arg);
        if (!startsWith(v, "--trust:")) {
            continue;
        }
        const std::string_view body = v.substr(std::string_view("--trust:").size());
        if (startsWith(body, "fsync-deadlock=")) {
            SyncTimeoutType t;
            if (parseSyncDuration(body.substr(std::string_view("fsync-deadlock=").size()), t)) {
                syncDeadlockTimeoutRef() = t;
            }
        } else if (body == "fno-sync-deadlock") {
            syncDeadlockTimeoutRef() = SyncTimeoutBlockForever; // ждать до конца (детектор выкл)
        }
    }
}

} // namespace runtime

namespace detail {

/// Тег in-place конструирования значения в AccessBox (`AccessShared::from_emplace`).
struct EmplaceTag {};

// Общий носитель замка - НЕ зависит от типа значения V (только от эффективного Lock). Вместе со
// значением размещается в ОДНОЙ аллокации (AccessBox ниже): замок неотделим от объекта и сохраняется
// при ковариантном upcast (control block общий). Именно независимость от V даёт ковариантность:
// shared<Derived> и shared<Base> делят ОДИН замок ([fact.owner]/[fact.ownership-model-completeness]).
// default_timeout - пер-объектный таймаут детектора (nullopt = глобальный).
template <typename Lock>
struct AccessCell {
    mutable Lock lock;
    std::optional<SyncTimeoutType> default_timeout;
    AccessCell() = default;
    explicit AccessCell(SyncTimeoutType t)
    : default_timeout(t) {}
};

// Значение + носитель замка в ОДНОЙ аллокации (одна на объект). Тип значения - конкретный: при
// ковариантном upcast box остаётся тем же, меняется только типизированный view.
template <typename V, typename Lock>
struct AccessBox : AccessCell<Lock> {
    V value;
    explicit AccessBox(V v)
    : AccessCell<Lock>()
    , value(std::move(v)) {}
    AccessBox(const V& v, SyncTimeoutType t)
    : AccessCell<Lock>(t)
    , value(v) {}
    AccessBox(V&& v, SyncTimeoutType t)
    : AccessCell<Lock>(t)
    , value(std::move(v)) {}
    template <typename... Args>
    AccessBox(EmplaceTag, Args&&... args)
    : AccessCell<Lock>()
    , value(std::forward<Args>(args)...) {}
};

// Типизированный view на объект: общий control (cell) + указатель на значение внутри box.
// Копируется дёшево; владение - через cell (view не продлевает отдельно).
template <typename V, typename Lock>
struct AccessHandle {
    std::shared_ptr<AccessCell<Lock>> cell;
    V* value = nullptr;

    AccessHandle() = default;
    AccessHandle(std::shared_ptr<AccessCell<Lock>> c, V* v) noexcept
    : cell(std::move(c))
    , value(v) {}
    template <typename U, typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value>::type>
    AccessHandle(const AccessHandle<U, Lock>& other) noexcept
    : cell(other.cell)
    , value(other.value) {}
    [[nodiscard]] explicit operator bool() const noexcept { return cell != nullptr; }
};

// Слабая (невладеющая) форма AccessHandle. Контракт для generic `Weak<T>`:
// lock()/expired()/reset() и присваивание/конструирование из SharedType.
template <typename V, typename Lock>
struct AccessWeakHandle {
    std::weak_ptr<AccessCell<Lock>> cell;
    V* value = nullptr;

    AccessWeakHandle() = default;
    AccessWeakHandle(const AccessHandle<V, Lock>& h)
    : cell(h.cell)
    , value(h.value) {}
    template <typename U, typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value>::type>
    AccessWeakHandle(const AccessHandle<U, Lock>& h) noexcept
    : cell(h.cell)
    , value(h.value) {}
    AccessWeakHandle(const AccessWeakHandle&) = default;
    template <typename U, typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value>::type>
    AccessWeakHandle(const AccessWeakHandle<U, Lock>& other) noexcept
    : cell(other.cell)
    , value(other.value) {}
    AccessWeakHandle& operator=(const AccessHandle<V, Lock>& h) {
        cell = h.cell;
        value = h.value;
        return *this;
    }
    template <typename U, typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value>::type>
    AccessWeakHandle& operator=(const AccessHandle<U, Lock>& h) {
        cell = h.cell;
        value = h.value;
        return *this;
    }
    AccessWeakHandle& operator=(const AccessWeakHandle&) = default;
    template <typename U, typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value>::type>
    AccessWeakHandle& operator=(const AccessWeakHandle<U, Lock>& other) {
        cell = other.cell;
        value = other.value;
        return *this;
    }
    [[nodiscard]] AccessHandle<V, Lock> lock() const {
        auto strong = cell.lock();
        // Истёкшая weak: пустой handle без «повисшего» value (сырой view не переживает control).
        return strong ? AccessHandle<V, Lock>{std::move(strong), value} : AccessHandle<V, Lock>{};
    }
    [[nodiscard]] bool expired() const noexcept { return cell.expired(); }
    void reset() noexcept {
        cell.reset();
        value = nullptr;
    }
};

// Opaque release handle handed to Locker. Locker does NOT know the policy: it only calls
// unlock() on destruction. This handle knows whether the lock was shared or exclusive and
// forwards the release to the owning lock (effective Lock).
template <typename Lock>
class SyncRelease : public detail::LockRelease {
  public:
    explicit SyncRelease(std::shared_ptr<AccessCell<Lock>> cell, bool shared_mode)
    : cell_(std::move(cell))
    , shared_mode_(shared_mode) {}

    void unlock() noexcept override {
        if (shared_mode_) {
            cell_->lock.unlock_shared();
        } else {
            cell_->lock.unlock();
        }
    }

  private:
    std::shared_ptr<AccessCell<Lock>> cell_;
    bool shared_mode_;
};
} // namespace detail

// Встроенные политики доступа. Все предоставляют ЕДИНЫЙ интерфейс,
// используемый AccessShared:
//   bool try_lock(const SyncTimeoutType&)     - эксклюзивный timed-захват;
//   bool try_lock_shared(const SyncTimeoutType&) - разделяемый timed-захват (для rw), иначе = try_lock;
//   void unlock() / unlock_shared()           - освобождение (для не-shared политик shared == эксклюзив).
// Детектор взаимной блокировки встроен через timed-захват + глобальный таймаут trust::runtime.

/// Конфайнмент: объект доступен ТОЛЬКО в потоке, где он был создан. Нет примитива блокировки -
/// при захвате проверяется, что вызывающий поток == поток создания (иначе ошибка). Таймаут не
/// применяется (проверка мгновенна).
class AccessSingleThread {
  public:
    AccessSingleThread()
    : owner_(std::this_thread::get_id()) {}

    bool try_lock(const SyncTimeoutType& /*timeout*/) {
        check_owner();
        return true;
    }
    bool try_lock_shared(const SyncTimeoutType& /*timeout*/) {
        check_owner();
        return true;
    }
    void unlock() noexcept {}
    void unlock_shared() noexcept {}

  private:
    void check_owner() const {
        if (std::this_thread::get_id() != owner_) {
            detail::trusted_cpp_error("single-thread sync object used from another thread");
        }
    }
    std::thread::id owner_;
};

/// Обычный (эксклюзивный) mutex. std::timed_mutex для поддержки детектора.
class AccessMutex {
  public:
    bool try_lock(const SyncTimeoutType& t) { return m_.try_lock_for(t); }
    bool try_lock_shared(const SyncTimeoutType& t) { return m_.try_lock_for(t); }
    void unlock() noexcept { m_.unlock(); }
    void unlock_shared() noexcept { m_.unlock(); }

  private:
    mutable std::timed_mutex m_;
};

/// Timed read/write mutex: разделяемый (read-only) и эксклюзивный (write) режимы.
class AccessRwMutex {
  public:
    bool try_lock(const SyncTimeoutType& t) { return m_.try_lock_for(t); }
    bool try_lock_shared(const SyncTimeoutType& t) { return m_.try_lock_shared_for(t); }
    void unlock() noexcept { m_.unlock(); }
    void unlock_shared() noexcept { m_.unlock_shared(); }

  private:
    mutable std::shared_timed_mutex m_;
};

/**
 * Strong (owning) reference WITH multi-threaded access control - the "sync" variant.
 * `Policy` is a semantic tag; the actual lock (the EFFECTIVE `Lock`) is the implementation class
 * `Impl` when given, otherwise `Policy`. Default `AccessMutex` (exclusive); `AccessRwMutex` adds a
 * shared read-only `lock_const()`; `AccessSingleThread` confines the object to one thread.
 *
 * The value and its lock share ONE allocation, so a covariant upcast `AccessShared<D>` -> `AccessShared<B>`
 * (same effective Lock) keeps a single control block and therefore ONE lock per object.
 *
 * Access is ONLY through lock()/lock_const()/try_lock* (which return a Locker). There is no direct
 * raw access: a synchronized reference must be locked to read or write safely.
 * lock()/lock_const() throw std::runtime_error on a null reference and on deadlock (lock timeout);
 * try_lock* return std::nullopt on an empty reference or lock failure.
 */
template <typename V, typename Policy = AccessMutex, typename Impl = void>
class AccessShared {
    /// Эффективный механизм замка: класс реализации (Impl), иначе политика-тег.
    using Lock = typename std::conditional<std::is_void<Impl>::value, Policy, Impl>::type;

  public:
    using ValueType = V;
    using CellType = detail::AccessCell<Lock>;
    using SharedType = detail::AccessHandle<V, Lock>;
    using WeakType = detail::AccessWeakHandle<V, Lock>;

    AccessShared() = default;

    /// Named value-init factory: a single explicit path for value construction, distinct from the
    /// copy and covariant-converting constructors.
    [[nodiscard]] static AccessShared from_value(V val) {
        AccessShared result;
        result.attachBox(std::make_shared<detail::AccessBox<V, Lock>>(std::move(val)));
        return result;
    }

    /// Covariant value-init: the object is built with its ACTUAL static type `U` (a subtype of V)
    /// and the view is upcast to V — the dynamic type is not sliced (mirrors `ref_from_value`). Handles
    /// both a subtype box (`is_base_of<V,U>`) and a value coercion (numeric widening).
    template <typename U>
    [[nodiscard]] static AccessShared from_value_as(U val) {
        AccessShared result;
        if constexpr (std::is_base_of<V, U>::value) {
            result.attachBoxTyped<U>(std::make_shared<detail::AccessBox<U, Lock>>(std::move(val)));
        } else {
            result.attachBox(std::make_shared<detail::AccessBox<V, Lock>>(V(std::move(val))));
        }
        return result;
    }

    /// In-place construction (`make_shared`-аналог): объект строится прямо в control block.
    template <typename... Args>
    [[nodiscard]] static AccessShared from_emplace(Args&&... args) {
        AccessShared result;
        result.attachBox(std::make_shared<detail::AccessBox<V, Lock>>(detail::EmplaceTag{}, std::forward<Args>(args)...));
        return result;
    }

    /// In-place covariant construction: фактический тип U строится в control block и
    /// upcast'ится к V (один замок/control block, dynamic type не срезается).
    template <typename U, typename... Args, typename = typename std::enable_if<std::is_convertible<U*, V*>::value>::type>
    [[nodiscard]] static AccessShared from_emplace_as(Args&&... args) {
        AccessShared result;
        result.attachBoxTyped<U>(std::make_shared<detail::AccessBox<U, Lock>>(detail::EmplaceTag{}, std::forward<Args>(args)...));
        return result;
    }

    /// In-place construction with a user allocator (`std::allocate_shared`-паритет): объект
    /// строится прямо в control block (одна аллокация) с пользовательским аллокатором.
    template <typename Alloc, typename... Args>
    [[nodiscard]] static AccessShared from_emplace_with_alloc(const Alloc& alloc, Args&&... args) {
        AccessShared result;
        result.attachBox(std::allocate_shared<detail::AccessBox<V, Lock>>(alloc, detail::EmplaceTag{}, std::forward<Args>(args)...));
        return result;
    }

    /// Конструктор с пер-объектным таймаутом детектора (перекрывает глобальный).
    AccessShared(const V& val, SyncTimeoutType default_timeout) { attachBox(std::make_shared<detail::AccessBox<V, Lock>>(val, default_timeout)); }

    AccessShared(V&& val, SyncTimeoutType default_timeout) { attachBox(std::make_shared<detail::AccessBox<V, Lock>>(std::move(val), default_timeout)); }

    AccessShared(const AccessShared&) = default;
    AccessShared& operator=(const AccessShared&) = default;

    AccessShared(AccessShared&&) noexcept = default;
    AccessShared& operator=(AccessShared&&) noexcept = default;

    /// Ковариантный upcast: `AccessShared<U,..>` -> `AccessShared<V,..>` при `U <: V` и СОВПАДЕНИИ
    /// эффективного Lock. Общий control block (замок один), view значения upcast'ится (dynamic type
    /// не срезается). Несовпадение Lock / не-подтип — ctor не найден (fail-closed C++).
    template <typename U, typename UPolicy, typename UImpl,
              typename = typename std::enable_if<!std::is_same<U, V>::value && std::is_convertible<U*, V*>::value &&
                                                 std::is_same<Lock, typename AccessShared<U, UPolicy, UImpl>::Lock>::value>::type>
    explicit AccessShared(const AccessShared<U, UPolicy, UImpl>& other) noexcept
    : cell_(other.cell_)
    , value_(static_cast<V*>(other.value_)) {}

    /// Эффективный таймаут значения (0/-1/+ семантика): <0 -> блокировать до конца (max).
    [[nodiscard]] static SyncTimeoutType effective_timeout(SyncTimeoutType t) { return (t < SyncTimeoutType::zero()) ? SyncTimeoutType::max() : t; }

    /// Эффективный глобальный таймаут (без учёта пер-объектного) для фабрик make_auto*.
    [[nodiscard]] static SyncTimeoutType block_timeout() { return effective_timeout(runtime::syncDeadlockTimeout()); }

    /// Эффективный таймаут для блокирующих lock()/lock_const(): пер-объектный default_timeout
    /// перекрывает глобальный. Отрицательное значение = ждать до конца (детектор выкл).
    [[nodiscard]] static SyncTimeoutType block_timeout_for(const std::shared_ptr<CellType>& cell) {
        if (cell && cell->default_timeout.has_value()) {
            return effective_timeout(*cell->default_timeout);
        }
        return effective_timeout(runtime::syncDeadlockTimeout());
    }

    // make_auto / make_auto_const - guarded-capture factory used by Weak<T> (contract).
    static Locker<V, false> make_auto(const SharedType& shared, const SyncTimeoutType& timeout = block_timeout()) { return capture<false>(shared, timeout); }

    static Locker<V, true> make_auto_const(const SharedType& shared, const SyncTimeoutType& timeout = block_timeout()) {
        return capture<true>(shared, timeout);
    }

    // try_make_auto / try_make_auto_const - non-blocking factories used by Weak<T>::try_lock*.
    // nullopt ONLY on empty reference or lock failure (never swallows a programming error - there
    // is none here besides a null reference, which is handled).
    static std::optional<Locker<V, false>> try_make_auto(const SharedType& shared, const SyncTimeoutType& timeout = SyncTimeoutNoWait) {
        return try_capture<false>(shared, timeout);
    }

    static std::optional<Locker<V, true>> try_make_auto_const(const SharedType& shared, const SyncTimeoutType& timeout = SyncTimeoutNoWait) {
        return try_capture<true>(shared, timeout);
    }

    /// Guarded exclusive capture (Locker<V,false>). Throws on null / deadlock. Без аргумента
    /// используется эффективный таймаут (пер-объектный default_timeout или глобальный).
    [[nodiscard]] Locker<V, false> lock() const { return make_auto(get_shared(), block_timeout_for(cell_)); }
    [[nodiscard]] Locker<V, false> lock(const SyncTimeoutType& timeout) const { return make_auto(get_shared(), timeout); }

    /// Guarded read-only capture (Locker<V,true> -> const V&). Throws on null / deadlock.
    [[nodiscard]] Locker<V, true> lock_const() const { return make_auto_const(get_shared(), block_timeout_for(cell_)); }
    [[nodiscard]] Locker<V, true> lock_const(const SyncTimeoutType& timeout) const { return make_auto_const(get_shared(), timeout); }

    /// Non-blocking exclusive capture; nullopt if the object is empty or the lock failed.
    [[nodiscard]] std::optional<Locker<V, false>> try_lock(const SyncTimeoutType& timeout = SyncTimeoutNoWait) const {
        return try_make_auto(get_shared(), timeout);
    }

    /// Non-blocking read-only capture; nullopt if the object is empty or the lock failed.
    [[nodiscard]] std::optional<Locker<V, true>> try_lock_const(const SyncTimeoutType& timeout = SyncTimeoutNoWait) const {
        return try_make_auto_const(get_shared(), timeout);
    }

    AccessShared& set(const V& value) {
        auto guard = lock();
        *guard = value;
        return *this;
    }
    AccessShared& set(const V& value, const SyncTimeoutType& timeout) {
        auto guard = lock(timeout);
        *guard = value;
        return *this;
    }

    AccessShared& set(V&& value) {
        auto guard = lock();
        *guard = std::move(value);
        return *this;
    }
    AccessShared& set(V&& value, const SyncTimeoutType& timeout) {
        auto guard = lock(timeout);
        *guard = std::move(value);
        return *this;
    }

    /// Releases the strong reference (the object may be destroyed if no weak refs remain).
    void reset() noexcept {
        cell_.reset();
        value_ = nullptr;
    }

    [[nodiscard]] Weak<AccessShared> weak() const { return Weak<AccessShared>(*this); }

    /// Static factory: wrap an EXISTING guarded control block (upgrade of a synchronized `weak`;
    /// no re-allocation, shared ownership preserved).
    [[nodiscard]] static AccessShared from_shared_ptr(SharedType handle) noexcept {
        AccessShared r;
        r.cell_ = std::move(handle.cell);
        r.value_ = handle.value;
        return r;
    }

    [[nodiscard]] explicit operator bool() const noexcept { return cell_ != nullptr; }

    [[nodiscard]] bool has_value() const noexcept { return cell_ != nullptr; }

    [[nodiscard]] SharedType get_shared() const { return SharedType{cell_, value_}; }

    template <typename, typename, typename>
    friend class AccessShared;

  private:
    // Привязка box к общему control block (cell — base-подобъект box): значение и замок остаются
    // в ОДНОЙ аллокации, refcount общий.
    void attachBox(const std::shared_ptr<detail::AccessBox<V, Lock>>& box) {
        cell_ = std::static_pointer_cast<CellType>(box);
        value_ = &box->value;
    }

    // Привязка ковариантного value-init: box ДРУГОГО типа U (U <: V), view upcast'ится к V.
    template <typename U>
    void attachBoxTyped(const std::shared_ptr<detail::AccessBox<U, Lock>>& box) {
        cell_ = std::static_pointer_cast<CellType>(box);
        value_ = static_cast<V*>(&box->value);
    }

    // Build a Locker aliasing the value inside `handle`; the lock is already held.
    template <bool Const>
    static Locker<V, Const> make_guard_impl(const SharedType& handle, bool shared_mode) {
        auto value_ptr = std::shared_ptr<V>(handle.cell, handle.value);
        auto release = std::make_shared<detail::SyncRelease<Lock>>(handle.cell, shared_mode);
        return Locker<V, Const>(std::move(value_ptr), std::move(release));
    }

    // Единый шаблон блокирующего захвата (Const=false — эксклюзивный, Const=true — read-only).
    template <bool Const>
    static Locker<V, Const> capture(const SharedType& shared, const SyncTimeoutType& timeout) {
        if (!shared.cell) {
            detail::trusted_cpp_error("lock: null sync shared reference");
        }
        bool locked = false;
        if constexpr (Const) {
            locked = shared.cell->lock.try_lock_shared(timeout);
        } else {
            locked = shared.cell->lock.try_lock(timeout);
        }
        if (!locked) {
            detail::trusted_cpp_error("deadlock detected: lock timeout");
        }
        return make_guard_impl<Const>(shared, Const);
    }

    // Единый шаблон неблокирующего захвата (nullopt — пустая ссылка или неудачный захват).
    template <bool Const>
    static std::optional<Locker<V, Const>> try_capture(const SharedType& shared, const SyncTimeoutType& timeout) {
        if (!shared.cell) {
            return std::nullopt;
        }
        bool locked = false;
        if constexpr (Const) {
            locked = shared.cell->lock.try_lock_shared(timeout);
        } else {
            locked = shared.cell->lock.try_lock(timeout);
        }
        if (!locked) {
            return std::nullopt;
        }
        return make_guard_impl<Const>(shared, Const);
    }

    std::shared_ptr<CellType> cell_;
    V* value_ = nullptr;
};

/// Фабрики guarded-владельца для единого словаря `OwnerFactory` (кодоген не ветвится по виду).
template <typename V, typename P, typename I>
struct OwnerFactory<AccessShared<V, P, I>> {
    template <typename U>
    [[nodiscard]] static AccessShared<V, P, I> fromValue(U&& value) {
        return AccessShared<V, P, I>::from_value_as(std::forward<U>(value));
    }
    template <typename... Args>
    [[nodiscard]] static AccessShared<V, P, I> fromEmplace(Args&&... args) {
        return AccessShared<V, P, I>::from_emplace(std::forward<Args>(args)...);
    }
    template <typename Actual, typename... Args>
    [[nodiscard]] static AccessShared<V, P, I> fromEmplaceAs(Args&&... args) {
        return AccessShared<V, P, I>::template from_emplace_as<Actual>(std::forward<Args>(args)...);
    }
};

/// Проверяемый захват guarded-сильной ссылки (унифицированная форма кодогена `trust::lock(x)`).
template <typename V, typename P, typename I>
[[nodiscard]] inline Locker<V, false> lock(const AccessShared<V, P, I>& ref) {
    return ref.lock();
}

template <typename V, typename P, typename I>
[[nodiscard]] inline Locker<V, true> lock_const(const AccessShared<V, P, I>& ref) {
    return ref.lock_const();
}

/// Единая handle-API-проверка наличия синхронизированной ссылки (перегрузка для кодогена).
template <typename V, typename P, typename I>
[[nodiscard]] inline bool has_value(const AccessShared<V, P, I>& ref) noexcept {
    return ref.has_value();
}

} // namespace trust
