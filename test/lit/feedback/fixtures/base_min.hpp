#pragma once
// C++ fixture for b009_native_virtual_base.src: minimal native base with a virtual method.
#include <cstdint>
struct Base {
    virtual ~Base() = default;
    virtual int32_t f() { return 1; }
};
