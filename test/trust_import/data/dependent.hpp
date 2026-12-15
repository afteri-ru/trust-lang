#pragma once

namespace dep {

/// Iterator-like class: @[dependent@] is inferred from the class name/return types.
class IterBox {
  public:
    /// Start pointer.
    int* begin();
    /// End pointer.
    int* end();
    /// Plain value is not dependent.
    int size() const;
};

/// Container exposing a raw view through data().
struct Container {
    /// Raw buffer view.
    const char* data() const;
    /// Plain value.
    int count() const;
};

} // namespace dep
