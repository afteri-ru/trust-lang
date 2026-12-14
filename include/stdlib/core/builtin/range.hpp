// stdlib/builtin/range.hpp - arithmetic range for the Trust runtime.
// Delivery: package file `include/stdlib/builtin/range.hpp` inside share/trust/stdlib.trust
// (available via -Istdlib/include).
// Design:
//   - `Range<T>` is a *template* over the concrete element type T. T MUST be an ORDERED
//     arithmetic type: integral (int8..int64, uint8..uint64), real floating (Float16/32/64),
//     trust::Rational or trust::BigInteger. Non-arithmetic types and complex numbers are
//     NOT valid range elements (a range needs a total order); codegen emits `trust::Range<Elem>`
//     where Elem is the arithmetic type of the range operands.
//   - Half-open semantics `[start, stop)` (model: Python `range`/C++ `std::ranges`): `1..10`
//     yields 1,2,...,9; the stop value is EXCLUDED. The DEFAULT step is ALWAYS +1: a range
//     with start>stop and no explicit step is EMPTY (the analyzer rejects a statically reversed
//     default-step range). A descending range requires an EXPLICIT negative step
//     (`10..0..-1` / `trust::Range(10, 0, -1)`); for negative steps the stop value is also excluded.
//   - Lazy by design: start()/stop()/step()/count()/at()/iterators compute on demand
//     and never materialize the whole sequence; toVector()/toArray()/toDict() materialize
//     on explicit request.
//   - Errors are reported with standard exceptions (std::out_of_range / std::invalid_argument)
//     so the header stays self-contained and usable without linking the trust-runtime library.
// Cross-language model: half-open like Python range/C++ std::ranges/Rust Range; descending
// requires an explicit step (like Kotlin downTo / Rust rev), never auto-inferred.

#pragma once

#include <stdexcept>
#include "trust/tuple.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#if __cplusplus >= 202002L
#include <format>
#endif
#include <iterator>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "rational.hpp"
#include "dict.hpp"

namespace trust {

// Range<T>: T — упорядоченный арифметический тип (целые/вещественные float/Rational/BigInteger).
namespace detail {

template <typename T>
constexpr bool rangeEqual(const T& a, const T& b) {
    return a == b;
}

// Сложение start + i*step.
template <typename T>
constexpr T rangeAdd(const T& a, const T& b) {
    return a + b;
}

// value * factor (для at(i): start + i*step).
template <typename T, typename F>
constexpr T rangeScale(const T& value, const F& factor) {
    return value * factor;
}

// «Единица» в типе T (дефолтный шаг +1).
template <typename T>
constexpr T rangeOne() {
    return T(1);
}

} // namespace detail

/// Диапазон `start..stop[..step]` над упорядоченным арифметическим типом T
/// (целые/вещественные float/Rational/BigInteger). Комплексные и нечисловые типы запрещены.
/// Полуоткрытая семантика `[start, stop)`: stop НЕ включается.
/// Ленивый: значения вычисляются на лету (start/stop/step/count/at/iterator);
/// материализация - toVector()/toArray()/toDict().
template <typename T>
class Range {
    static_assert(std::is_arithmetic_v<T> || std::is_same_v<T, trust::Rational> || std::is_same_v<T, trust::BigInteger>,
                  "trust::Range<T>: element type must be an ordered arithmetic type (integral/float/Rational/BigInteger)");

  public:
    using value_type = T;

    /// start..stop (`[start, stop)`); дефолтный шаг ВСЕГДА +1. Обратный диапазон требует явного
    /// отрицательного шага (`trust::Range(10, 0, -1)`); без него start>stop даёт ПУСТОЙ диапазон.
    Range(T start, T stop)
    : m_start(std::move(start))
    , m_stop(std::move(stop))
    , m_step(detail::rangeOne<T>()) {}

    /// start..stop..step.
    Range(T start, T stop, T step)
    : m_start(std::move(start))
    , m_stop(std::move(stop))
    , m_step(std::move(step)) {
        if (detail::rangeEqual(m_step, T(0))) {
            throw std::runtime_error("trust::Range: step must not be zero");
        }
    }

    [[nodiscard]] const T& start() const noexcept { return m_start; }
    /// Конец диапазона (исключающий: полуоткрытый `[start, stop)`).
    [[nodiscard]] const T& stop() const noexcept { return m_stop; }
    [[nodiscard]] const T& step() const noexcept { return m_step; }

    /// Число элементов (вычислимо, без материализации).
    [[nodiscard]] std::size_t count() const {
        if constexpr (std::is_integral_v<T>) {
            return integralCount_();
        } else if constexpr (std::is_same_v<T, trust::Rational>) {
            return rationalCount_();
        } else if constexpr (std::is_same_v<T, trust::BigInteger>) {
            return bigCount_();
        } else {
            // float/double - вещественная арифметика.
            return floatCount_();
        }
    }

    /// Алиас count() (как у контейнеров).
    [[nodiscard]] std::size_t size() const { return count(); }
    /// Диапазон пуст (нет ни одного элемента).
    [[nodiscard]] bool empty() const { return count() == 0; }

    /// true, если v входит в диапазон (start..stop и достижимо шагом).
    [[nodiscard]] bool contains(const T& v) const {
        if constexpr (std::is_integral_v<T>) {
            return integralContains_(v);
        } else if constexpr (std::is_same_v<T, trust::Rational>) {
            return rationalContains_(v);
        } else if constexpr (std::is_same_v<T, trust::BigInteger>) {
            return bigContains_(v);
        } else {
            return floatContains_(v);
        }
    }

    /// Элемент по индексу (0-базовый; вне [0, count) - std::out_of_range).
    [[nodiscard]] T at(std::size_t index) const {
        if (index >= count()) {
            throw std::runtime_error("trust::Range::at: index out of range");
        }
        return element_(index);
    }

    /// Элемент по индексу (без проверки границ; вне [0, count) - UB).
    [[nodiscard]] T operator[](std::size_t index) const { return element_(index); }

    /// Обратный диапазон: те же элементы в обратном порядке (лениво). Полуоткрытое
    /// представление: новый stop = start - step (исключающий), шаг с обратным знаком.
    [[nodiscard]] Range reversed() const {
        const std::size_t n = count();
        if (n == 0) {
            return *this;
        }
        const T last = element_(n - 1);
        const T newStop = detail::rangeAdd(m_start, negate_(m_step));
        return Range(last, newStop, negate_(m_step));
    }

    class iterator {
      public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = T;

        iterator() = default;
        iterator(const Range* owner, std::size_t index)
        : m_owner(owner)
        , m_index(index) {}

        T operator*() const { return m_owner->element_(m_index); }
        iterator& operator++() {
            ++m_index;
            return *this;
        }
        iterator operator++(int) {
            iterator tmp = *this;
            ++*this;
            return tmp;
        }
        friend bool operator==(const iterator& a, const iterator& b) { return a.m_owner == b.m_owner && a.m_index == b.m_index; }
        friend bool operator!=(const iterator& a, const iterator& b) { return !(a == b); }

      private:
        const Range* m_owner = nullptr;
        std::size_t m_index = 0;
    };

    [[nodiscard]] iterator begin() const { return iterator(this, 0); }
    [[nodiscard]] iterator end() const { return iterator(this, count()); }
    [[nodiscard]] iterator cbegin() const { return begin(); }
    [[nodiscard]] iterator cend() const { return end(); }

    /// Раскрытие в std::vector<T>.
    [[nodiscard]] std::vector<T> toVector() const {
        std::vector<T> out;
        out.reserve(count());
        for (std::size_t i = 0; i < count(); ++i) {
            out.push_back(element_(i));
        }
        return out;
    }
    /// Алиас toVector() (массив неизвестного размера → vector).
    [[nodiscard]] std::vector<T> toArray() const { return toVector(); }
    [[nodiscard]] std::vector<T> toList() const { return toVector(); }

    /// Преобразование в универсальный словарь trust::Dict: каждый элемент - (index, value)
    /// (имя = десятичный индекс, значение = Any с естественным типом элемента).
    [[nodiscard]] Dict toDict() const {
        Dict out;
        const std::size_t n = count();
        for (std::size_t i = 0; i < n; ++i) {
            out.push_back(std::to_string(i), rangeAny_(element_(i)));
        }
        return out;
    }

    friend bool operator==(const Range& a, const Range& b) {
        return detail::rangeEqual(a.m_start, b.m_start) && detail::rangeEqual(a.m_stop, b.m_stop) && detail::rangeEqual(a.m_step, b.m_step);
    }
    friend bool operator!=(const Range& a, const Range& b) { return !(a == b); }

  private:
    static T negate_(const T& v) { return -v; }
    [[nodiscard]] T element_(std::size_t i) const { return detail::rangeAdd(m_start, detail::rangeScale(m_step, T(i))); }
    /// Число i>=0 с start + i*step в полуоткрытом [start, stop) (forward) / (stop, start] (backward).
    [[nodiscard]] static std::size_t halfOpenCount_(long long span, long long step) {
        if (step == 0 || span == 0) {
            return 0;
        }
        const bool forward = step > 0;
        if (forward ? span < 0 : span > 0) {
            return 0; // направление шага не совпадает с направлением диапазона
        }
        const long long num = forward ? span : -span;
        const long long den = forward ? step : -step;
        return static_cast<std::size_t>((num + den - 1) / den);
    }
    [[nodiscard]] std::size_t integralCount_() const {
        if constexpr (std::is_signed_v<T>) {
            const long long span = static_cast<long long>(m_stop) - static_cast<long long>(m_start);
            const long long step = static_cast<long long>(m_step);
            return halfOpenCount_(span, step);
        } else {
            // Беззнаковые: шаг всегда положителен; start >= stop -> пусто.
            if (m_start >= m_stop) {
                return 0;
            }
            const unsigned long long span = static_cast<unsigned long long>(m_stop) - static_cast<unsigned long long>(m_start);
            const unsigned long long step = static_cast<unsigned long long>(m_step);
            if (step == 0) {
                return 0;
            }
            return static_cast<std::size_t>((span + step - 1) / step);
        }
    }
    [[nodiscard]] bool integralContains_(const T& v) const {
        const bool forward = (m_step > T(0));
        if (forward) {
            if (v < m_start || v >= m_stop) {
                return false;
            }
        } else {
            if (v > m_start || v <= m_stop) {
                return false;
            }
        }
        const long long d = static_cast<long long>(v) - static_cast<long long>(m_start);
        const long long s = static_cast<long long>(m_step);
        return s != 0 && (d % s == 0);
    }
    [[nodiscard]] std::size_t floatCount_() const {
        const double dstart = static_cast<double>(m_start);
        const double dstop = static_cast<double>(m_stop);
        const double dstep = static_cast<double>(m_step);
        if (dstep == 0.0) {
            return 0;
        }
        const double q = (dstop - dstart) / dstep;
        if (q <= 0.0) {
            return 0;
        }
        // Полуоткрытый [start, stop): i < span/step; ceil с допуском на точность деления.
        const double n = std::ceil(q - 1e-9);
        return n >= 0.0 ? static_cast<std::size_t>(n) : 0;
    }
    [[nodiscard]] bool floatContains_(const T& v) const {
        const double dstart = static_cast<double>(m_start);
        const double dstop = static_cast<double>(m_stop);
        const double dstep = static_cast<double>(m_step);
        const double dv = static_cast<double>(v);
        if (dstep > 0.0 && (dv < dstart || dv >= dstop)) {
            return false;
        }
        if (dstep < 0.0 && (dv > dstart || dv <= dstop)) {
            return false;
        }
        if (dstep == 0.0) {
            return false;
        }
        const double q = (dv - dstart) / dstep;
        const double r = q - std::floor(q);
        return r < 1e-9;
    }
    [[nodiscard]] std::size_t rationalCount_() const {
        const trust::Rational zero(0);
        const bool forward = (m_step > zero);
        if (forward ? !(m_start < m_stop) : !(m_start > m_stop)) {
            return 0;
        }
        const trust::Rational span = m_stop - m_start;
        const trust::Rational n = span / m_step;           // > 0 для полуоткрытого диапазона
        const long long k = n.GetAsInteger();              // truncate к нулю == floor для n > 0
        const long long count = n.isInteger() ? k : k + 1; // ceil(span/step)
        return count > 0 ? static_cast<std::size_t>(count) : 0;
    }
    [[nodiscard]] bool rationalContains_(const T& v) const {
        const trust::Rational zero(0);
        const bool forward = (m_step > zero);
        if (forward && (v < m_start || v >= m_stop)) {
            return false;
        }
        if (!forward && (v > m_start || v <= m_stop)) {
            return false;
        }
        const trust::Rational d = (v - m_start) / m_step;
        return d.isInteger();
    }

    [[nodiscard]] std::size_t bigCount_() const {
        const trust::BigInteger zero(0);
        const bool forward = (m_step > zero);
        if (forward ? !(m_start < m_stop) : !(m_start > m_stop)) {
            return 0;
        }
        const trust::BigInteger span = forward ? (m_stop - m_start) : (m_start - m_stop);
        const trust::BigInteger magnitude = forward ? m_step : (zero - m_step);
        const auto qr = span.divmod(magnitude);
        const trust::BigInteger count = trust::get<1>(qr) == zero ? trust::get<0>(qr) : trust::get<0>(qr) + trust::BigInteger(1);
        return static_cast<std::size_t>(count.GetAsInteger());
    }
    [[nodiscard]] bool bigContains_(const T& v) const {
        const trust::BigInteger zero(0);
        const bool forward = (m_step > zero);
        if (forward) {
            if (v < m_start || v >= m_stop) {
                return false;
            }
        } else if (v > m_start || v <= m_stop) {
            return false;
        }
        return trust::get<1>((v - m_start).divmod(m_step)) == zero;
    }
    /// Элемент T → trust::Any с естественным TypeKind (для toDict).
    static Any rangeAny_(const T& v) {
        if constexpr (std::is_same_v<T, trust::Rational>) {
            return Any(trust::QualType::fromTypeId(
                           trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kArbitraryPrecision, 1u, trust::TypeClass::kNonTrivial))),
                       v);
        } else if constexpr (std::is_same_v<T, bool>) {
            return Any(trust::QualType::fromTypeId(trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kLogical, 1u, trust::TypeClass::kTrivial))),
                       v);
        } else if constexpr (std::is_floating_point_v<T>) {
            return Any(trust::QualType::fromTypeId(
                           trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kNumbers, sizeof(T) * 8u, trust::TypeClass::kTrivial))),
                       v);
        } else if constexpr (std::is_unsigned_v<T>) {
            return Any(trust::QualType::fromTypeId(
                           trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kUnsigned, sizeof(T) * 8u, trust::TypeClass::kTrivial))),
                       v);
        } else if constexpr (std::is_integral_v<T>) {
            return Any(trust::QualType::fromTypeId(
                           trust::TypeId::fromKind(trust::makeBuiltinTypeKind(trust::Group::kIntegers, sizeof(T) * 8u, trust::TypeClass::kTrivial))),
                       v);
        } else {
            // BigInteger и прочие нестандартные числовые - Any с невалидным QualType (значение в std::any).
            return Any(trust::QualType{}, v);
        }
    }

    T m_start;
    T m_stop;
    T m_step;
};

} // namespace trust

// std::format support: Range formats as `start..stop[..step]`. `std::format` — C++20.
#if __cplusplus >= 202002L
template <typename T>
struct std::formatter<trust::Range<T>> : std::formatter<std::string> {
    auto format(const trust::Range<T>& r, std::format_context& ctx) const {
        std::string s;
        if constexpr (std::is_same_v<T, trust::Rational>) {
            s = r.start().GetAsString() + ".." + r.stop().GetAsString();
        } else {
            s = std::to_string(r.start()) + ".." + std::to_string(r.stop());
        }
        return std::formatter<std::string>::format(s, ctx);
    }
};
#endif // __cplusplus >= 202002L
