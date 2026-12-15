#pragma once
// C++ fixture for tl4014_shared_interop.src (the generated C++ includes this header
// before the stdlib trusted-cpp runtime, so it uses std::shared_ptr at the boundary).
#include <cstdint>
#include <memory>
namespace legacy_shared {
struct Obj {
    int32_t x{0};
};
inline std::shared_ptr<Obj> make_obj() {
    return std::make_shared<Obj>();
}
inline int32_t read_obj(std::shared_ptr<Obj> o) {
    return o ? o->x : 0;
}
} // namespace legacy_shared
