#pragma once

namespace inh {

/// Base interface.
struct Base {
    /// Element type alias.
    using value_type = int;
    /// Base field.
    int baseField;
    /// Base method.
    int baseMethod(int x) const;
};

/// Derived interface inherits public members of Base.
struct Derived : Base {
    /// Own field.
    int own;
    /// Overload of base method.
    int baseMethod(int x, int y) const;
};

} // namespace inh
