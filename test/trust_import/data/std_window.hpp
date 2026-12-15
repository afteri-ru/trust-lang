#if __cplusplus < 201703L
#error "std_window.hpp requires C++17"
#endif

namespace windowed {
struct Value {
    int get() const;
};
}
