#pragma once
// legacy_union_bits.hpp — легаси-данные, для которых отдельные trust-типы НЕ вводятся:
//  - union (переосмысление одной памяти разными типами);
//  - struct с битовыми полями (implementационно-зависимая упаковка, поле не адресуемо).
// Доступ — через нативный ИМПОРТ (`::-`) и helper-функции; для union-семантики в языке
// есть безопасная альтернатива `:Variant`.
#include <cstdint>

namespace legacy {

union SassNumber {
    int32_t i;
    double  d;
};

struct SassFlags {
    unsigned bold   : 1;
    unsigned italic : 1;
    unsigned size   : 6;
};

inline SassNumber make_int(int32_t v) {
    SassNumber u;
    u.i = v;
    return u;
}
inline int32_t number_as_int(SassNumber u) { return u.i; }

inline SassFlags make_flags(unsigned bold, unsigned italic, unsigned size) {
    SassFlags f;
    f.bold = bold;
    f.italic = italic;
    f.size = size;
    return f;
}
inline unsigned flags_size(SassFlags f) { return f.size; }

} // namespace legacy