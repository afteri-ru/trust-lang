#pragma once
namespace legacy {
inline char* get() {
    static char s[] = "ok";
    return s;
}
} // namespace legacy
