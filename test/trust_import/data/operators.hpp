#pragma once

namespace ops {

struct Num {
    int operator[](int i) const;
    bool operator==(const Num& other) const;
    int operator+(int value) const;
    explicit operator bool() const;
};

bool operator==(const Num& a, int b);

}
