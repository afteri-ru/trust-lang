#pragma once

namespace container {

struct Raw {
    int* begin() const;
    int* end() const;
    int size() const;
};

}
