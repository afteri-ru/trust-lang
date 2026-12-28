#pragma once
#include <cstdint>

struct NamedBox {
    std::int32_t base;
    explicit NamedBox(std::int32_t b = 0) : base(b) {}
    std::int32_t sum(std::int32_t x, std::int32_t y = 1) const { return base + x + y; }
    static std::int32_t make(std::int32_t x, std::int32_t y = 2) { return x * 10 + y; }
};