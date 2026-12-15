// LLVM-backend runtime ABI shim: prints a C string through the C++-ABI runtime archive.
// Compiled once at compiler build time into `libtrust_llvm_rt.a`; the LLVM backend
// references its symbol by the C++-mangled name obtained via Clang MangleContext.
#include <cstdio>

namespace trust {

void _llvm_print_cstr(const char* text) {
    std::fputs(text, stdout);
}

} // namespace trust
