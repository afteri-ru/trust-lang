#pragma once
#define MY_CONST 42
namespace legacy {
struct Thing { int x; };
inline int get_value() { return MY_CONST; }
}
