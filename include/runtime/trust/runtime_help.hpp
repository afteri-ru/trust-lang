// trust/runtime_help.hpp - справка по системным опциям рантайма (`--trust:`).
// Delivery: package file `include/trust/runtime_help.hpp` inside share/trust/stdlib.trust (via -Istdlib/include).
//
// ВЫНЕСЕНО из `trust/args.hpp` ([target.facts-owner]/[target.executability]): справка НЕ зависит от Dict/Any/string_view и должна
// инклудиться безусловной main-обёрткой без аргументов (её ветвь не разбирает аргументы). Вынос
// убирает из графа минимальной программы `args.hpp` -> `dict.hpp` -> `any.hpp` (std::any/std::variant,
// C++17), поэтому программа БЕЗ разбора аргументов компилируется под C++11.
#pragma once

#include <cstdio>

extern "C" {
/// Provided by the tensor runtime loader (libtrust_tensor). Declared WEAK so a program that does not
/// link the tensor runtime still compiles and links (the symbol resolves to null).
const char* trust_tensor_providers(void) __attribute__((weak));
}

namespace trust {
namespace runtime {

/// Печатает справку по системным опциям среды (`--trust:`) и список УСТАНОВЛЕННЫХ вариантов
/// tensor-провайдера (если tensor-рантайм слинкован). Для `--trust:help`.
inline void printRuntimeHelp() {
    std::printf("trust runtime system options:\n");
    std::printf("  --trust:tensor-device=auto|cpu|cuda[:N]|roc[:N]\n");
    std::printf("  --trust:tensor-provider=<variant>|auto\n");
    std::printf("  --trust:tensor-path=<dir>[:<dir>...]   (env TRUST_TENSOR_PATH)\n");
    std::printf("  --trust:help\n");
    if (trust_tensor_providers != nullptr) {
        const char* list = trust_tensor_providers();
        std::printf("  installed tensor provider variants: %s\n", (list != nullptr && *list != '\0') ? list : "(none)");
    }
}

} // namespace runtime
} // namespace trust
