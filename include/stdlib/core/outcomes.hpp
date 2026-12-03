// stdlib/outcomes.hpp - исходы потока выполнения для TrustLang.
// Delivery: package file `include/stdlib/outcomes.hpp` inside share/trust/stdlib.trust (available via -Istdlib/include/stdlib).
// Классификация «ошибка или нет» идёт по классу исхода (см.
// docs/architecture/errors.md):
//   OutcomeAny   - базовый класс исходов (ловится универсальным блоком {* ... *});
//   OutcomePlus  - «положительный» исход (++ value ++ / сквозной возврат через
//              вызовы функций) = штатная логика (блок {+ ... +});
//   OutcomeMinus - «отрицательный» исход (-- err -- / ошибка) (блок {- ... -}).
// OutcomePlus (control flow) НЕ является std::exception - это обычный путь возврата, а не
// ошибка. OutcomeMinus (категория «ошибка»), наоборот, НАСЛЕДУЕТ std::runtime_error: такие
// исходы ловятся и trust-блоком {- ... -}, и C++-кодом через catch(std::runtime_error&).
// Встроенная в язык ошибка переполнения стека (stack_overflow) - подкласс OutcomeMinus,
// поэтому перехватывается блоком {- ... -} (см. trust/stack_check.hpp).
// Прочие C++-исключения (не OutcomeMinus) свободно проходят сквозь блоки перехвата исходов.

#pragma once

#include <any>
#include <format>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace trust {

/// Типовая проверка значения для оператора сопоставления `~` (и `~~`/`~~~`).
/// - Для полиморфных значений (классы исходов OutcomeAny/OutcomePlus/OutcomeMinus и их наследники) -
///   `dynamic_cast`: совпадает тип T И его подтипы (как catch по базовому классу).
/// - Для не-полиморфных (скаляры и т.п.) - точное сравнение `typeid` (иначе `dynamic_cast` не
///   скомпилировался бы). Полиморфность определяется по СТАТИЧЕСКОМУ типу V выражения.
template <class T, class V>
inline bool typeMatches(const V& v) noexcept {
    if constexpr (std::is_polymorphic_v<V>) {
        return dynamic_cast<const T*>(&v) != nullptr;
    } else {
        return typeid(v) == typeid(T);
    }
}

/// Базовый класс исходов потока выполнения (НЕ std::exception - см. errors.md).
/// Нужен универсальному блоку {* ... *} и динамической диспетчеризации (match по классу).
class OutcomeAny {
  public:
    virtual ~OutcomeAny() = default;
    OutcomeAny() = default;
    OutcomeAny(const OutcomeAny&) = default;
    OutcomeAny& operator=(const OutcomeAny&) = default;
};

/// Положительный исход: сквозной возврат значения (штатная логика).
/// Переносимое значение (для будущей обработки через match) - в value().
/// НЕ std::exception: это control flow (обычный путь возврата), а не ошибка.
class OutcomePlus : public OutcomeAny {
  public:
    OutcomePlus() = default;
    template <typename V>
    explicit OutcomePlus(V&& v)
    : m_value(std::forward<V>(v)) {}

    std::any& value() noexcept { return m_value; }
    const std::any& value() const noexcept { return m_value; }

  private:
    std::any m_value;
};

/// Отрицательный исход: ошибка. Наследует std::runtime_error, поэтому ловится и
/// trust-блоком {- ... -}, и C++-кодом (catch(std::runtime_error&)/catch(std::exception&)).
/// Переносимое значение (для будущей обработки через match) - в value().
class OutcomeMinus : public OutcomeAny, public std::runtime_error {
  public:
    OutcomeMinus()
    : std::runtime_error("OutcomeMinus") {}

    /// Явное сообщение (напр. для встроенных ошибок языка: stack_overflow).
    explicit OutcomeMinus(std::string msg)
    : std::runtime_error(std::move(msg)) {}

    /// Переносимое НЕстроковое значение (для будущей обработки через match). Строковые аргументы
    /// уходят в конструктор сообщения above (иначе `OutcomeMinus("msg")` терял бы текст и брал "OutcomeMinus").
    template <typename V>
        requires(!std::is_convertible_v<V, std::string>)
    explicit OutcomeMinus(V&& v)
    : std::runtime_error("OutcomeMinus")
    , m_value(std::forward<V>(v)) {}

    std::any& value() noexcept { return m_value; }
    const std::any& value() const noexcept { return m_value; }

  private:
    std::any m_value;
};

} // namespace trust

// Форматирование исходов через `@print("{}", e)` / std::format: без специализации
// std::formatter<std::format> падает на static_assert. OutcomeMinus печатает сообщение (what()),
// базовые исходы — имя класса (у них нет текста).
namespace std {

template <>
struct formatter<trust::OutcomeMinus, char> : formatter<std::string, char> {
    template <class FormatContext>
    auto format(const trust::OutcomeMinus& value, FormatContext& ctx) const {
        return formatter<std::string, char>::format(std::string(value.what()), ctx);
    }
};

template <>
struct formatter<trust::OutcomeAny, char> : formatter<std::string, char> {
    template <class FormatContext>
    auto format(const trust::OutcomeAny&, FormatContext& ctx) const {
        return formatter<std::string, char>::format(std::string("OutcomeAny"), ctx);
    }
};

template <>
struct formatter<trust::OutcomePlus, char> : formatter<std::string, char> {
    template <class FormatContext>
    auto format(const trust::OutcomePlus&, FormatContext& ctx) const {
        return formatter<std::string, char>::format(std::string("OutcomePlus"), ctx);
    }
};

} // namespace std
