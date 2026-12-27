#pragma once

namespace doc {

/// A widget.
/// Second line with explanation.
class Widget {
  public:
    /// Returns the size of the widget.
    int size() const;
    /// Legacy value.
    int legacy; ///< Use size() instead.
};

/// Computes the answer.
///
/// Detailed explanation is preserved in full.
int answer(int x);

} // namespace doc
