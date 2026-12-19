// trust/nominal.hpp - представление номинальных типов TrustLang в C++.
// Delivery: package file `include/trust/nominal.hpp` inside share/trust/stdlib.trust.
//
// `Name ::= :Base;` — номинальный тип: `Nominal<Tag, Base>` даёт ОТДЕЛЬНЫЙ C++-тип (иначе
// перегрузки, различающиеся лишь номиналом, дали бы одну C++-сигнатуру). `Tag` — маркер номинала.
// Конверсии в обе стороны неявные: выбор перегрузки фиксируют явные `static_cast` (`CallResolution::argumentCasts`),
// а арифметика/инициализация/печать идут через базовое значение.
#pragma once

#if __cplusplus >= 202002L
#include <format>
#endif

namespace trust {

template <class Tag, class Base>
struct Nominal {
    Base value{};

    Nominal() = default;
    Nominal(Base v)
    : value(v) {}
    operator Base() const { return value; }
};

} // namespace trust

#if __cplusplus >= 202002L
// Формат `{}`: печатается базовое значение (у номинала нет собственного вида). Требует C++20.
template <class Tag, class Base, class CharT>
struct std::formatter<trust::Nominal<Tag, Base>, CharT> : std::formatter<Base, CharT> {
    template <class FC>
    auto format(const trust::Nominal<Tag, Base>& n, FC& ctx) const {
        return std::formatter<Base, CharT>::format(n.value, ctx);
    }
};
#endif // __cplusplus >= 202002L
