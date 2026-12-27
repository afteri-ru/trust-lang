#pragma once

#include <cstddef>

namespace demo {

class Widget {
  public:
    Widget();
    explicit Widget(int value);

    int always() const;
    void set(int value);
    std::size_t size() const;

#if __cplusplus >= 201703L
    int since17() const;
#endif

#if __cplusplus >= 202002L
    int since20() const;
#endif

    int id;
    static int count;
};

int freefn(int a, double b);

extern int global_value;

using Handle = unsigned long long;

enum class Color : int { Red = 0, Green = 1 };

} // namespace demo
