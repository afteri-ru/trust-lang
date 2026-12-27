#pragma once

namespace divergent {
struct Shape {
#if __cplusplus >= 202002L
    virtual int draw() const;
#else
    int draw() const;
#endif
};
}
