// trust/variant.hpp - значение-вариант (sum type) для рантайма Trust.
// Delivery: package file `include/trust/variant.hpp` inside share/trust/stdlib.trust (via -Istdlib/include).
// Дизайн:
//   - Variant - гетерогенный sum type (Rust/Swift enum с payload): значение держит РОВНО одну
//     альтернативу из набора. Носитель состояния - std::variant<Alts...>; доступ к активной
//     альтернативе - ПО ИНДЕКСУ (std::variant::index), без RTTI: проверка альтернативы `~`
//     в языке и match сводятся к сравнению индекса.
//   - CRTP (Self = производная структура, объявленная кодогенератором) - симметрично trust::Enum:
//     generic-логика (хранение и построение значения) живёт здесь, а объявление членов-альтернатив
//     и таблица имён - в производной структуре.
//   - Bare-альтернатива (член без payload) представлена unit-типом `trust::None` (языковой `:None`):
//     отдельный C++-тип различает несколько bare-альтернатив по индексу (holds_alternative по типу
//     здесь не используется); STL-деталь std::monostate в генерируемый тип не утекает.
//   - Альтернатива значения создаётся ТОЛЬКО явной фабрикой `make<I>(args...)` (языковое `Shape.Member(args)`
//     либо bare `Shape.Member`), а не неявным биндингом ([fact.owner]: единственный путь создания значения).

#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <variant>

namespace trust {

// Alts - альтернативы значения (тип payload-члена, trust::None для bare-члена). Self -
// производная структура (CRTP), предоставляющая таблицу имён активных альтернатив.
template <typename Self, typename... Alts>
struct Variant {
    using Storage = std::variant<Alts...>;

    Storage value{};

    Variant() = default;

    // Построить значение, держащее альтернативу #I, из аргументов конструктора (payload-кортеж,
    // скаляр или bare-tag). Альтернатива конструируется на месте из `args`.
    template <std::size_t I, typename... Args>
    static Self make(Args&&... args) {
        Self s;
        s.value.template emplace<I>(std::forward<Args>(args)...);
        return s;
    }

    // Индекс активной альтернативы (языковое `~`/match работают по нему, без RTTI).
    [[nodiscard]] std::size_t index() const noexcept { return value.index(); }

    // Печать значения (ось ДАННЫХ) — ADL-точка `printData` (единый механизм печати языковых типов,
    // trust/print_arg.hpp): имя активной альтернативы. Строка НЕ зависит от C++-имени типа → работает и
    // для вложенного типа шаблон-владельца. Hidden friend находится ТОЛЬКО по ADL (через базовый класс),
    // поэтому структура производного типа НЕ меняется; инстанцируется лениво — лишь при реальной печати.
    friend std::string printData(const Variant& v) { return std::string(Self::kMemberNames[v.value.index()]); }
};

} // namespace trust
