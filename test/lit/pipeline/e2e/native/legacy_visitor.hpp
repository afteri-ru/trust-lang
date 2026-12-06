#pragma once
// legacy_visitor.hpp — существующий C++-код проекта с полиморфной иерархией, базы которой НЕ
// перечислены в `::-`-импорте TrustLang. Это мотивация диагностики `-Wunproven-downcast`: компилятор
// не видит иерархию `Circle : Shape`, поэтому `~>` требует runtime-проверки (`dynamic_cast`), а не
// `static_cast`. См. `cast_native_downcast_run.src` и раздел §8.5 руководства.
#include <cstdint>

namespace legacy {

struct Shape {
    virtual ~Shape() = default;
    virtual std::int32_t area() const = 0;
};

struct Circle : Shape {
    std::int32_t area() const override { return 42; }
};

inline Shape* make_circle() {
    static Circle c;
    return &c;
}

} // namespace legacy
