#pragma once

namespace attrs {

class Service {
  public:
    virtual int run(int value) const;
    int plain() const;
    [[nodiscard]] int checked() const;
    [[deprecated("use run")]] int old() const;
    [[gnu::always_inline]] inline int fast() const { return 1; }
    [[noreturn]] void stop();
    void use([[maybe_unused]] int value);
    [[maybe_unused]] int hint;
};

} // namespace attrs
