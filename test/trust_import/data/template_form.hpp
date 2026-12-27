#pragma once

namespace tmpl {
template <typename T>
class Box {
  public:
    T get() const;
    void set(const T& value);
    T* peek();
    int size() const;
};
}
