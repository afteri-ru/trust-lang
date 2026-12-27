#pragma once
// C++ fixture for tl4008_native_base_fields.src.
#include <cstdint>
namespace legacy_base {
struct Base {
    int32_t x{0};
    virtual ~Base() = default;
    virtual int32_t value() { return 0; }
};
} // namespace legacy_base
