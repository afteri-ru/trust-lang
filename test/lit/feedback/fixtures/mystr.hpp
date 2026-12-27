#pragma once
// C++ fixture for s005_native_operators.src.
#include <cstdint>
struct mystr {
    std::uint64_t size() const { return 0; }
};
inline bool operator==(const mystr&, const mystr&) {
    return true;
}
