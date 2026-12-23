// trust/any.hpp - носитель универсального значения (type-state + значение) для рантайма Trust.
// ВЛАДЕЛЕЦ универсального значения ([fact.owner]): ОДНО определение носителя, доставляемое пакетом как
// include/trust/any.hpp и включаемое и stdlib-заголовками (builtin/dict.hpp), и сгенерированным кодом.
// Тип значения — `QualType` (identity + квалификаторы в одном 64-битном слове): единое определение
// контракта представления приходит из trust/type_state.hpp.
//
// Значение хранится в std::variant из ОБОБЩЁННЫХ C++-типов (быстрая ветка для заранее известных
// категорий: числа/bool/строки/Rational/BigInteger/Complex) + std::any (открытые/реестровые типы, в т.ч.
// вложенный Dict - из-за круговой зависимости носитель↔Dict по значению). Rational/BigInteger хранятся
// ПО ЗНАЧЕНИЮ (pimpl, полный тип без gmp.h); копирование - внутренний deep-copy.
// Точный тип и размерность всегда в kind (Group|Data); storage хранит только обобщение:
// int8..int64 → int64_t, uint8..uint64 → uint64_t, float16/32/64 → double, Complex32/64 → complex<double>.
// Такой доступ не требует typeid-каскада: ветка выбирается по группе (std::get), размерность кастуется
// static_cast по data() из kind. Декодирование kind - автономно, без TypeSystem: кодировка самодостаточна.

#pragma once

#include <complex>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <utility>

// C++11-совместимые алиасы (trust::enable_if_t и др.): носитель обязан собираться под c++11 ([target.executability]).
#include "trust/compat.hpp"

// Старшие средства представления (std::variant/std::any) и Rational/BigInteger (C++17) — только под
// целевым стандартом ≥ c++17. Под c++11 носитель использует СВОЙ type-erased владелец (detail::AnyCell)
// и поддерживает только стандартные для c++11 категории (числа/bool/строки/Complex/вложенный Dict);
// Rational/BigInteger под c++11 недоступны (объявляются типом отдельно через @[cpp_std@]).
#if __cplusplus >= 201703L
#include <any>
#include <optional>
#include <variant>

// Rational (pimpl, полный тип без gmp.h) + BigInteger (Rational построен на нём) - встраиваются по
// значению в быструю ветку variant; big_integer.hpp подключается из rational.hpp.
#include "builtin/rational.hpp"
#endif

// Unicode-кодеки — единственный путь перекодировки строковых семейств (display/parse значений Any).
#include "trust/unicode.hpp"
// TypeId/QualType - единственное определение (общее с компилятором, types/type_id.hpp); заголовок
// контракта представления остаётся в рантайме и доставляется как include/trust/type_state.hpp.
#include "trust/type_state.hpp"
// std::runtime_error (перехватываемое исключение) — из стандартного заголовка <stdexcept> (как в enum.hpp/stack_check.hpp).
#include <stdexcept>

namespace trust {

// Предварительное объявление хелпера типизированного доступа (определяется ниже): нужен для
// Any::getAs<T>().
struct Any;
namespace detail {
#if __cplusplus < 201703L
/// C++11-аналог `std::bad_any_cast` (появляется в <any>, C++17); контракт совпадает — наследник
/// `std::bad_cast` (как и стандартный). Под c++17 — алиас на стандартный.
struct bad_any_cast : std::bad_cast {};
#else
using bad_any_cast = std::bad_any_cast;
#endif
template <typename T>
[[nodiscard]] T typedGet(const Any& tv);
} // namespace detail

#if __cplusplus < 201703L
namespace detail {
/// C++11-владелец значения `Any` (замена std::variant/std::any): type-erased ячейка с виртуальными
/// clone()/type(). Значение хранится по значению своего C++-типа; копия `Any` — глубокая (clone).
/// Второго представления нет: под c++17 роль владельца играет std::variant+std::any.
struct AnyCell {
    AnyCell() = default;
    AnyCell(const AnyCell&) = delete;
    AnyCell& operator=(const AnyCell&) = delete;
    virtual ~AnyCell() {}
    virtual AnyCell* clone() const = 0;
    virtual const std::type_info& type() const noexcept = 0;
};

template <class T>
struct AnyCellOf : AnyCell {
    T value;
    explicit AnyCellOf(const T& v)
    : value(v) {}
    explicit AnyCellOf(T&& v)
    : value(std::move(v)) {}
    AnyCell* clone() const override { return new AnyCellOf(value); }
    const std::type_info& type() const noexcept override { return typeid(T); }
};

/// Компиляционно-вычислимая категория значения для категорийного размещения под c++11 (0 — прочий).
/// Категории соответствуют «быстрой ветке» c++17 (bool/знаковое/беззнаковое/плавающее/семейства
/// строк/комплексное); тип, не попавший ни в одну, — прочий (в т.ч. вложенный Dict).
template <class T>
struct ValCatOf {
    static const int value = std::is_same<T, bool>::value                                                                    ? 1
                             : (std::is_integral<T>::value && std::is_signed<T>::value)                                      ? 2
                             : (std::is_integral<T>::value && std::is_unsigned<T>::value)                                    ? 3
                             : std::is_floating_point<T>::value                                                              ? 4
                             : (std::is_same<T, std::string>::value || std::is_base_of<std::string, T>::value)               ? 5
                             : (std::is_same<T, std::wstring>::value || std::is_base_of<std::wstring, T>::value)             ? 6
                             : (std::is_same<T, std::u16string>::value || std::is_base_of<std::u16string, T>::value)         ? 7
                             : (std::is_same<T, std::u32string>::value || std::is_base_of<std::u32string, T>::value)         ? 8
                             : (std::is_same<T, std::complex<double>>::value || std::is_same<T, std::complex<float>>::value) ? 9
                                                                                                                             : 0;
};
} // namespace detail
#endif // __cplusplus < 201703L

/// Типизированное значение: само значение + `QualType` (identity: TypeKind (Group|Data) +
/// registry_index; квалификаторы const/inferred).
struct Any {
    /// Тип значения (identity + квалификаторы). Identity — `type.getTypeId()`; квалификаторы
    /// (const/inferred) — `type.isConst()/isInferred()`, на равенство типов не влияют.
    QualType type = {};
#if __cplusplus >= 201703L
    std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double, std::string, std::wstring,
#if defined(__cpp_char8_t)
                 std::u8string,
#endif
                 std::u16string, std::u32string, std::complex<double>, Rational, BigInteger, std::any>
        storage; ///< Значение: быстрая ветка (обобщённый тип / строковое семейство / Rational / BigInteger / Complex) либо std::any (прочие/открытые).
#else
    /// C++11: type-erased ячейка (замена variant/any). Поддерживаются категории c++11 (числа/bool/
    /// строки/Complex) и произвольный тип (в т.ч. вложенный Dict); Rational/BigInteger под c++11 нет.
    std::unique_ptr<detail::AnyCell> storage;
#endif

    Any() = default;
#if __cplusplus < 201703L
    Any(const Any& other)
    : type(other.type)
    , storage(other.storage ? other.storage->clone() : nullptr) {}
    Any(Any&& other) noexcept = default;
    Any& operator=(const Any& other) {
        type = other.type;
        storage.reset(other.storage ? other.storage->clone() : nullptr);
        return *this;
    }
    Any& operator=(Any&& other) noexcept = default;
#endif

    /// Единый доступ к «быстрой ветке» хранилища (c++17 — std::get_if по variant, c++11 — ячейка по
    /// typeid). nullptr — значение иной категории. Используется конвертерами и `dict.hpp`.
    template <class T>
    [[nodiscard]] const T* getIf() const {
#if __cplusplus >= 201703L
        return std::get_if<T>(&storage);
#else
        if (storage && storage->type() == typeid(T)) {
            return &static_cast<const detail::AnyCellOf<T>*>(storage.get())->value;
        }
        return nullptr;
#endif
    }

    /// Значение не установлено (default-constructed). c++17 — monostate; c++11 — пустая ячейка.
    [[nodiscard]] bool isUnset() const noexcept {
#if __cplusplus >= 201703L
        return std::holds_alternative<std::monostate>(storage);
#else
        return !storage;
#endif
    }

    /// Конструирует значение с типом `state`. В быструю ветку variant кладёт значение, если его
    /// C++-тип соответствует группе типа (число → обобщение, строка → строка, bool → bool);
    /// иначе - в std::any (в т.ч. вложенный Dict и реестровые/открытые типы).
    template <typename T>
    Any(QualType state, T&& v)
    : type(state) {
        store(std::forward<T>(v));
    }

    /// Конструирует значение БЕЗ статически зафиксированного типа (стёртый тег `:Any`): значение
    /// размещается в std::any-ветке, а его категория определяется при доступе по C++-типу
    /// (anyToInt64/anyToDouble/anyToString, anyTypeMatches). Это НЕ fallback для невалидных данных:
    /// так представляется значение `:Any`, чей trust-тип на данном сайте не зафиксирован. Для
    /// ТОЧНОГО тега (элемент словаря, рантайм-продюсер) используйте Any(QualType, v).
    template <typename T, trust::enable_if_t<!std::is_same<typename std::decay<T>::type, Any>::value, int> = 0>
    Any(T&& v)
    : type(QualType::fromTypeId(TypeId::fromKind(kAnyTypeKind))) {
        store(std::forward<T>(v));
    }

    /// Группа (логическая категория).
    [[nodiscard]] Group group() const noexcept { return static_cast<Group>((kindOf(type) & kTypeKindGroupMask) >> kTypeKindGroupShift); }
    /// Data - размерность в битах / код.
    [[nodiscard]] uint8_t data() const noexcept { return static_cast<uint8_t>((kindOf(type) & kTypeKindDataMask) >> kTypeKindDataShift); }

    [[nodiscard]] bool isBool() const noexcept { return group() == Group::kLogical; }
    [[nodiscard]] bool isInteger() const noexcept { return group() == Group::kIntegers; }
    [[nodiscard]] bool isUnsigned() const noexcept { return group() == Group::kUnsigned; }
    [[nodiscard]] bool isFloat() const noexcept { return group() == Group::kNumbers; }
    [[nodiscard]] bool isNumeric() const noexcept { return isInteger() || isUnsigned() || isFloat(); }
    /// Код семейства в `Data` группы kStrings (элемент байтовой / широкой / UTF-8/16/32 / выбираемой строки).
    static constexpr uint8_t kStrCharFamily = kStringFamilyChar;
    static constexpr uint8_t kStrChar8Family = kStringFamilyChar8;
    static constexpr uint8_t kStrChar16Family = kStringFamilyChar16;
    static constexpr uint8_t kStrChar32Family = kStringFamilyChar32;
    static constexpr uint8_t kStrWCharFamily = kStringFamilyWChar;
    /// `TChar`/`StrTChar`: C++-проекция выбирается программой (wchar_t/char16_t/char32_t) — одна
    /// trust-идентичность, поэтому быстрая ветка принимает ЛЮБУЮ из трёх базовых строк.
    static constexpr uint8_t kStrTCharFamily = kStringFamilyTChar;
    [[nodiscard]] bool isString() const noexcept { return group() == Group::kStrings; }
    /// Строка конкретного семейства: группа kStrings + код семейства в Data (идентичность семейства).
    [[nodiscard]] bool isStringFamily(uint8_t family) const noexcept { return isString() && data() == family; }
    [[nodiscard]] bool isStrChar() const noexcept { return isStringFamily(kStrCharFamily); }
    [[nodiscard]] bool isStrWChar() const noexcept { return isStringFamily(kStrWCharFamily); }
    [[nodiscard]] bool isDict() const noexcept { return group() == Group::kDicts; }
    [[nodiscard]] bool isComplex() const noexcept { return group() == Group::kComplex; }
    // Произвольная точность - две взаимно ИСКЛЮЧАЮЩИЕ ветки по data(): Rational (Data=1), BigInteger (Data=2).
    [[nodiscard]] bool isRational() const noexcept { return group() == Group::kArbitraryPrecision && data() == 1; }
    [[nodiscard]] bool isBigInteger() const noexcept { return group() == Group::kArbitraryPrecision && data() == 2; }

    /// Есть ли у значения содержимое (`~ :Any` на стёртом значении). Пусто ⇔ storage в
    /// monostate (значение по умолчанию) либо в пустой std::any-ветке; любой установленный
    /// (быстрый или std::any) вариант непуст.
    [[nodiscard]] bool hasValue() const noexcept {
        if (isUnset()) {
            return false;
        }
#if __cplusplus >= 201703L
        if (const std::any* a = std::get_if<std::any>(&storage)) {
            return a->has_value();
        }
#endif
        return true;
    }

    /// Типизированный доступ к значению по C++-типу T (быстрая ветка variant или std::any).
    /// Несовпадение категории T с группой значения → std::bad_any_cast.
    template <typename T>
    [[nodiscard]] T getAs() const {
        return detail::typedGet<T>(*this);
    }

    /// Значение как std::any его естественного C++-типа (быстрая ветка variant или вложенный
    /// std::any). Нужен деструктуризации (`item, dict := ... dict`): item типизируется std::any,
    /// а арифметика над ним идёт через runtime-конвертеры (anyToInt64 и т.п.). `std::any` — C++17.
#if __cplusplus >= 201703L
    [[nodiscard]] std::any toAny() const {
        return std::visit(
            [](const auto& v) -> std::any {
                using DT = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<DT, std::monostate>) {
                    return std::any{};
                } else if constexpr (std::is_same_v<DT, std::any>) {
                    return v;
                } else {
                    return std::any(v);
                }
            },
            storage);
    }
#endif

  private:
    /// Размещение значения в соответствующей ветке variant по group() и C++-типу.
    template <typename T>
    void store(T&& v) {
#if __cplusplus >= 201703L
        using DT = std::decay_t<T>;
        const Group g = group();
        if constexpr (std::is_same_v<DT, bool>) {
            if (g == Group::kLogical) {
                storage = static_cast<bool>(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_integral_v<DT> && std::is_signed_v<DT>) {
            if (g == Group::kIntegers) {
                storage = static_cast<std::int64_t>(std::forward<T>(v));
                return;
            }
            if (g == Group::kUnsigned) {
                storage = static_cast<std::uint64_t>(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_integral_v<DT> && std::is_unsigned_v<DT>) {
            if (g == Group::kUnsigned) {
                storage = static_cast<std::uint64_t>(std::forward<T>(v));
                return;
            }
            if (g == Group::kIntegers) {
                storage = static_cast<std::int64_t>(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_floating_point_v<DT>) {
            if (g == Group::kNumbers) {
                storage = static_cast<double>(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_same_v<DT, std::string> || std::is_base_of_v<std::string, DT>) {
            if (g == Group::kStrings && data() == kStrCharFamily) {
                storage = std::string(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_same_v<DT, std::wstring> || std::is_base_of_v<std::wstring, DT>) {
            if (g == Group::kStrings && (data() == kStrWCharFamily || data() == kStrTCharFamily)) {
                storage = std::wstring(std::forward<T>(v));
                return;
            }
        }
#if defined(__cpp_char8_t)
        else if constexpr (std::is_same_v<DT, std::u8string> || std::is_base_of_v<std::u8string, DT>) {
            if (g == Group::kStrings && data() == kStrChar8Family) {
                storage = std::u8string(std::forward<T>(v));
                return;
            }
        }
#endif
        else if constexpr (std::is_same_v<DT, std::u16string> || std::is_base_of_v<std::u16string, DT>) {
            if (g == Group::kStrings && (data() == kStrChar16Family || data() == kStrTCharFamily)) {
                storage = std::u16string(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_same_v<DT, std::u32string> || std::is_base_of_v<std::u32string, DT>) {
            if (g == Group::kStrings && (data() == kStrChar32Family || data() == kStrTCharFamily)) {
                storage = std::u32string(std::forward<T>(v));
                return;
            }
        } else if constexpr (std::is_same_v<DT, Rational>) {
            if (g == Group::kArbitraryPrecision && data() == 1) {
                storage = std::forward<T>(v); // по значению; копирование - внутренний deep-copy Rational
                return;
            }
        } else if constexpr (std::is_same_v<DT, BigInteger>) {
            if (g == Group::kArbitraryPrecision && data() == 2) {
                storage = std::forward<T>(v); // по значению; копирование - внутренний deep-copy BigInteger
                return;
            }
        } else if constexpr (std::is_same_v<DT, std::complex<double>> || std::is_same_v<DT, std::complex<float>>) {
            if (g == Group::kComplex) {
                storage = std::complex<double>(std::forward<T>(v)); // Complex32/64 → обобщение complex<double>
                return;
            }
        }
        storage = std::any(std::forward<T>(v));
#else
        // Категория значения известна на этапе компиляции: размещение по (группа, семейство).
        storeByCat(std::forward<T>(v), std::integral_constant<int, detail::ValCatOf<typename std::decay<T>::type>::value>());
#endif
    }

#if __cplusplus < 201703L
    template <class T>
    void setStorage(T&& v) {
        storage.reset(new detail::AnyCellOf<typename std::decay<T>::type>(std::forward<T>(v)));
    }

    /// 0 — прочий тип (в т.ч. вложенный Dict): ячейка естественного C++-типа.
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 0>) {
        setStorage(std::forward<T>(v));
    }
    /// 1 — bool.
    void storeByCat(bool v, std::integral_constant<int, 1>) { setStorage(v); }
    /// 2 — знаковое целое (в числовой группе данные обобщаются до int64/uint64).
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 2>) {
        if (group() == Group::kIntegers) {
            setStorage(static_cast<std::int64_t>(v));
            return;
        }
        if (group() == Group::kUnsigned) {
            setStorage(static_cast<std::uint64_t>(v));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    /// 3 — беззнаковое целое.
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 3>) {
        if (group() == Group::kUnsigned) {
            setStorage(static_cast<std::uint64_t>(v));
            return;
        }
        if (group() == Group::kIntegers) {
            setStorage(static_cast<std::int64_t>(v));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    /// 4 — число с плавающей точкой.
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 4>) {
        if (group() == Group::kNumbers) {
            setStorage(static_cast<double>(v));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    /// 5..8 — строковые семейства (байтовое/широкое/UTF-16/UTF-32).
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 5>) {
        if (group() == Group::kStrings && data() == kStrCharFamily) {
            setStorage(std::string(std::forward<T>(v)));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 6>) {
        if (group() == Group::kStrings && (data() == kStrWCharFamily || data() == kStrTCharFamily)) {
            setStorage(std::wstring(std::forward<T>(v)));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 7>) {
        if (group() == Group::kStrings && (data() == kStrChar16Family || data() == kStrTCharFamily)) {
            setStorage(std::u16string(std::forward<T>(v)));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 8>) {
        if (group() == Group::kStrings && (data() == kStrChar32Family || data() == kStrTCharFamily)) {
            setStorage(std::u32string(std::forward<T>(v)));
            return;
        }
        setStorage(std::forward<T>(v));
    }
    /// 9 — комплексное (обобщение до complex<double>).
    template <class T>
    void storeByCat(T&& v, std::integral_constant<int, 9>) {
        if (group() == Group::kComplex) {
            setStorage(std::complex<double>(std::forward<T>(v)));
            return;
        }
        setStorage(std::forward<T>(v));
    }
#endif
};

namespace detail {

/// Текст строкового значения `Any` в UTF-8: StrChar — байты как есть; прочие семейства — через
/// единый кодек. Несогласованное хранилище (тег семейства не совпал с вариантом) — ошибка контракта.
[[nodiscard]] inline std::string anyUtf8Text(const Any& tv) {
    if (const auto* p = tv.getIf<std::string>()) {
        return *p;
    }
    if (const auto* p = tv.getIf<std::wstring>()) {
        return trust::unicode::toNarrow(p->data(), p->size());
    }
#if defined(__cpp_char8_t)
    if (const auto* p = tv.getIf<std::u8string>()) {
        return trust::unicode::toNarrow(p->data(), p->size());
    }
#endif
    if (const auto* p = tv.getIf<std::u16string>()) {
        return trust::unicode::toNarrow(p->data(), p->size());
    }
    if (const auto* p = tv.getIf<std::u32string>()) {
        return trust::unicode::toNarrow(p->data(), p->size());
    }
    throw std::runtime_error("trust::Any: string storage does not match the string family tag");
}

#if __cplusplus >= 201703L
/// Текст строкового значения std::any (все строковые семейства и `const char*`) в UTF-8;
/// `nullopt` — значение не строковое.
[[nodiscard]] inline std::optional<std::string> anyTextOf(const std::any& v) {
    if (v.type() == typeid(std::string)) {
        return std::any_cast<const std::string&>(v);
    }
    if (v.type() == typeid(std::wstring)) {
        return trust::unicode::toNarrow(std::any_cast<const std::wstring&>(v));
    }
#if defined(__cpp_char8_t)
    if (v.type() == typeid(std::u8string)) {
        return trust::unicode::toNarrow(std::any_cast<const std::u8string&>(v));
    }
#endif
    if (v.type() == typeid(std::u16string)) {
        return trust::unicode::toNarrow(std::any_cast<const std::u16string&>(v));
    }
    if (v.type() == typeid(std::u32string)) {
        return trust::unicode::toNarrow(std::any_cast<const std::u32string&>(v));
    }
    if (v.type() == typeid(const char*)) {
        return std::string(std::any_cast<const char*>(v));
    }
    return std::nullopt;
}
#endif // __cplusplus >= 201703L

/// Разбор целого из текста значения `Any` (хвост после числа — ошибка, без усечения).
[[nodiscard]] inline std::int64_t parseInt64Text(const std::string& text) {
    std::size_t pos = 0;
    const long long r = std::stoll(text, &pos);
    if (pos != text.size()) {
        throw std::runtime_error("trust::Any: string is not an integer: '" + text + "'");
    }
    return static_cast<std::int64_t>(r);
}

#if __cplusplus >= 201703L
/// Универсальное приведение std::any к int64_t (числа, bool, строка).
[[nodiscard]] inline int64_t anyToInt64(const std::any& v) {
    // Все ширины целых, которые может хранить носитель (Int8..Int64, unsigned).
    if (v.type() == typeid(int)) {
        return std::any_cast<int>(v);
    }
    if (v.type() == typeid(int8_t)) {
        return std::any_cast<int8_t>(v);
    }
    if (v.type() == typeid(int16_t)) {
        return std::any_cast<int16_t>(v);
    }
    if (v.type() == typeid(int32_t)) {
        return std::any_cast<int32_t>(v);
    }
    if (v.type() == typeid(int64_t)) {
        return std::any_cast<int64_t>(v);
    }
    if (v.type() == typeid(unsigned char)) {
        return std::any_cast<unsigned char>(v);
    }
    if (v.type() == typeid(uint16_t)) {
        return std::any_cast<uint16_t>(v);
    }
    if (v.type() == typeid(uint32_t)) {
        return std::any_cast<uint32_t>(v);
    }
    if (v.type() == typeid(uint64_t)) {
        return static_cast<int64_t>(std::any_cast<uint64_t>(v));
    }
    if (v.type() == typeid(bool)) {
        return std::any_cast<bool>(v) ? 1 : 0;
    }
    if (v.type() == typeid(double)) {
        return static_cast<int64_t>(std::any_cast<double>(v));
    }
    if (const std::optional<std::string> text = anyTextOf(v)) {
        return parseInt64Text(*text);
    }
    return std::any_cast<int64_t>(v); // несовместимый тип → std::bad_any_cast
}

/// Универсальное приведение std::any к double (числа, bool, строка).
[[nodiscard]] inline double anyToDouble(const std::any& v) {
    if (v.type() == typeid(double)) {
        return std::any_cast<double>(v);
    }
    if (v.type() == typeid(float)) {
        return static_cast<double>(std::any_cast<float>(v));
    }
    if (v.type() == typeid(int)) {
        return static_cast<double>(std::any_cast<int>(v));
    }
    if (v.type() == typeid(int8_t)) {
        return static_cast<double>(std::any_cast<int8_t>(v));
    }
    if (v.type() == typeid(int16_t)) {
        return static_cast<double>(std::any_cast<int16_t>(v));
    }
    if (v.type() == typeid(int32_t)) {
        return static_cast<double>(std::any_cast<int32_t>(v));
    }
    if (v.type() == typeid(int64_t)) {
        return static_cast<double>(std::any_cast<int64_t>(v));
    }
    if (v.type() == typeid(unsigned char)) {
        return static_cast<double>(std::any_cast<unsigned char>(v));
    }
    if (v.type() == typeid(uint16_t)) {
        return static_cast<double>(std::any_cast<uint16_t>(v));
    }
    if (v.type() == typeid(uint32_t)) {
        return static_cast<double>(std::any_cast<uint32_t>(v));
    }
    if (v.type() == typeid(uint64_t)) {
        return static_cast<double>(std::any_cast<uint64_t>(v));
    }
    if (v.type() == typeid(bool)) {
        return std::any_cast<bool>(v) ? 1.0 : 0.0;
    }
    if (const std::optional<std::string> text = anyTextOf(v)) {
        return std::stod(*text);
    }
    return std::any_cast<double>(v); // несовместимый тип → std::bad_any_cast
}

/// Универсальное приведение std::any к std::string (строка, числа, bool).
[[nodiscard]] inline std::string anyToString(const std::any& v) {
    if (const std::optional<std::string> text = anyTextOf(v)) {
        return *text;
    }
    return std::to_string(anyToDouble(v));
}
#endif // __cplusplus >= 201703L

/// Приведение Any к int64_t по группе (числа/bool/строки).
[[nodiscard]] inline int64_t typedToInt64(const Any& tv) {
    if (tv.isBool()) {
        if (const bool* p = tv.getIf<bool>()) {
            return *p ? 1 : 0;
        }
    } else if (tv.isInteger()) {
        if (const int64_t* p = tv.getIf<int64_t>()) {
            return *p;
        }
    } else if (tv.isUnsigned()) {
        if (const uint64_t* p = tv.getIf<uint64_t>()) {
            return static_cast<int64_t>(*p);
        }
    } else if (tv.isFloat()) {
        if (const double* p = tv.getIf<double>()) {
            return static_cast<int64_t>(*p);
        }
    } else if (tv.isString()) {
        return parseInt64Text(anyUtf8Text(tv));
    }
#if __cplusplus >= 201703L
    else if (tv.isRational()) {
        if (const Rational* p = tv.getIf<Rational>()) {
            return p->GetAsInteger();
        }
    } else if (tv.isBigInteger()) {
        if (const BigInteger* p = tv.getIf<BigInteger>()) {
            return p->GetAsInteger();
        }
    }
    // std::any-ветка (несоответствие типа при конструировании) - anyToInt64.
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return anyToInt64(*a);
    }
#endif
    throw std::runtime_error("trust::Any: value has no integer representation");
}

/// Приведение Any к double по группе (числа/bool/строки).
[[nodiscard]] inline double typedToDouble(const Any& tv) {
    if (tv.isBool()) {
        if (const bool* p = tv.getIf<bool>()) {
            return *p ? 1.0 : 0.0;
        }
    } else if (tv.isInteger()) {
        if (const int64_t* p = tv.getIf<int64_t>()) {
            return static_cast<double>(*p);
        }
    } else if (tv.isUnsigned()) {
        if (const uint64_t* p = tv.getIf<uint64_t>()) {
            return static_cast<double>(*p);
        }
    } else if (tv.isFloat()) {
        if (const double* p = tv.getIf<double>()) {
            return *p;
        }
    } else if (tv.isString()) {
        return std::stod(anyUtf8Text(tv));
    }
#if __cplusplus >= 201703L
    else if (tv.isRational()) {
        if (const Rational* p = tv.getIf<Rational>()) {
            return p->GetAsNumber();
        }
    } else if (tv.isBigInteger()) {
        if (const BigInteger* p = tv.getIf<BigInteger>()) {
            return p->GetAsNumber();
        }
    }
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return anyToDouble(*a);
    }
#endif
    throw std::runtime_error("trust::Any: value has no numeric representation");
}

/// Приведение Any к std::string по группе (строки; числа → anyToString).
[[nodiscard]] inline std::string typedToStr(const Any& tv) {
    if (tv.isString()) {
        return anyUtf8Text(tv);
    }
    if (const std::complex<double>* p = tv.getIf<std::complex<double>>()) {
        return std::to_string(p->real()) + (p->imag() < 0 ? "-" : "+") + std::to_string(p->imag() < 0 ? -p->imag() : p->imag()) + "i";
    }
#if __cplusplus >= 201703L
    if (const Rational* p = tv.getIf<Rational>()) {
        return p->GetAsString();
    }
    if (const BigInteger* p = tv.getIf<BigInteger>()) {
        return p->GetAsString();
    }
    if (const std::any* a = std::get_if<std::any>(&tv.storage)) {
        return anyToString(*a);
    }
#endif
    throw std::runtime_error("trust::Any: value has no string representation");
}

/// Перегрузки универсальных конвертеров для носителя (значение `:Any`): по тегу (быстрая ветка)
/// либо по содержимому (std::any-ветка). Кодогенерация зовёт `trust::detail::anyToX` для значения
/// `:Any` независимо от того, машина это конкретного типа или носитель.
[[nodiscard]] inline int64_t anyToInt64(const Any& tv) {
    return typedToInt64(tv);
}
[[nodiscard]] inline double anyToDouble(const Any& tv) {
    return typedToDouble(tv);
}
[[nodiscard]] inline std::string anyToString(const Any& tv) {
    return typedToStr(tv);
}

#if __cplusplus < 201703L
// Форвард-объявления категорийного доступа (нужны, чтобы `typedGet` видел их имя на этапе
// определения шаблона; ADL для `typedGetCat<T>` не срабатывает — аргументы не зависят от T в части
// пространства имён).
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 0>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 1>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 2>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 3>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 4>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 5>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 6>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 7>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 8>);
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 9>);
#endif

/// Типизированный доступ к значению Any по C++-типу T. Для быстрой ветки variant
/// выбирается альтернатива по категории T (без typeid); для прочих типов - std::any_cast из
/// std::any-ветки. Несовпадение категории T с хранимой веткой → std::bad_any_cast.
template <typename T>
[[nodiscard]] inline T typedGet(const Any& tv) {
#if __cplusplus >= 201703L
    using DT = std::decay_t<T>;
    if constexpr (std::is_same_v<DT, bool>) {
        if (const bool* p = tv.getIf<bool>()) {
            return *p;
        }
        throw bad_any_cast();
    } else if constexpr (std::is_integral_v<DT> && std::is_signed_v<DT>) {
        if (const int64_t* p = tv.getIf<int64_t>()) {
            return static_cast<T>(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_integral_v<DT> && std::is_unsigned_v<DT>) {
        if (const uint64_t* p = tv.getIf<uint64_t>()) {
            return static_cast<T>(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_floating_point_v<DT>) {
        if (const double* p = tv.getIf<double>()) {
            return static_cast<T>(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, std::string> || std::is_base_of_v<std::string, DT>) {
        if (const std::string* p = tv.getIf<std::string>()) {
            return T(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, std::wstring> || std::is_base_of_v<std::wstring, DT>) {
        if (const std::wstring* p = tv.getIf<std::wstring>()) {
            return T(*p);
        }
        throw bad_any_cast();
#if defined(__cpp_char8_t)
    } else if constexpr (std::is_same_v<DT, std::u8string> || std::is_base_of_v<std::u8string, DT>) {
        if (const std::u8string* p = tv.getIf<std::u8string>()) {
            return T(*p);
        }
        throw bad_any_cast();
#endif
    } else if constexpr (std::is_same_v<DT, std::u16string> || std::is_base_of_v<std::u16string, DT>) {
        if (const std::u16string* p = tv.getIf<std::u16string>()) {
            return T(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, std::u32string> || std::is_base_of_v<std::u32string, DT>) {
        if (const std::u32string* p = tv.getIf<std::u32string>()) {
            return T(*p);
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, Rational>) {
        if (const Rational* p = tv.getIf<Rational>()) {
            return *p;
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, BigInteger>) {
        if (const BigInteger* p = tv.getIf<BigInteger>()) {
            return *p;
        }
        throw bad_any_cast();
    } else if constexpr (std::is_same_v<DT, std::complex<double>> || std::is_same_v<DT, std::complex<float>>) {
        if (const std::complex<double>* p = tv.getIf<std::complex<double>>()) {
            return static_cast<T>(*p);
        }
        throw bad_any_cast();
    } else {
        return std::any_cast<T>(std::get<std::any>(tv.storage));
    }
#else
    return typedGetCat<T>(tv, std::integral_constant<int, ValCatOf<typename std::decay<T>::type>::value>());
#endif
}

#if __cplusplus < 201703L
/// Категорийный типизированный доступ под c++11 (аналог `if constexpr` старшей ветви).
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 0>) {
    if (const T* p = tv.getIf<T>()) {
        return *p;
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 1>) {
    if (const bool* p = tv.getIf<bool>()) {
        return static_cast<T>(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 2>) {
    if (const int64_t* p = tv.getIf<int64_t>()) {
        return static_cast<T>(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 3>) {
    if (const uint64_t* p = tv.getIf<uint64_t>()) {
        return static_cast<T>(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 4>) {
    if (const double* p = tv.getIf<double>()) {
        return static_cast<T>(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 5>) {
    if (const std::string* p = tv.getIf<std::string>()) {
        return T(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 6>) {
    if (const std::wstring* p = tv.getIf<std::wstring>()) {
        return T(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 7>) {
    if (const std::u16string* p = tv.getIf<std::u16string>()) {
        return T(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 8>) {
    if (const std::u32string* p = tv.getIf<std::u32string>()) {
        return T(*p);
    }
    throw bad_any_cast();
}
template <typename T>
[[nodiscard]] inline T typedGetCat(const Any& tv, std::integral_constant<int, 9>) {
    if (const std::complex<double>* p = tv.getIf<std::complex<double>>()) {
        return static_cast<T>(*p);
    }
    throw bad_any_cast();
}
#endif

} // namespace detail

} // namespace trust
