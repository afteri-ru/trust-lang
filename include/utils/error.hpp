#pragma once

// Единственный источник проверок компилятора: все проверки идут через ICE-канал `utils/ice.hpp`
// (печать id/места/контекста ДО завершения). Разделение по смыслу:
//   EXPECT — контракт внутреннего API; INVARIANT(id, …) — всегда-включённый инвариант владельца
//   (аналог gcc_assert); FAULT/FAULT_ID — недостижимая ветка или невалидные данные;
//   UNREACHABLE(id) — исчерпывающий switch; DEBUG_ASSERT — ТОЛЬКО debug-предположение.

#include "utils/ice.hpp"

#include <cassert>
#include <format>

// clang-format off
#ifndef EXPECT
#define EXPECT(expr)                                                                                    \
    do {                                                                                                \
        if (!static_cast<bool>(expr)) {                                                                 \
            ::trust::ice::fail(::trust::ice::Kind::kContract, {}, #expr, {});                           \
        }                                                                                               \
    } while (0)
#endif

#ifndef INVARIANT
#define INVARIANT(id, expr)                                                                             \
    do {                                                                                                \
        if (!static_cast<bool>(expr)) {                                                                 \
            ::trust::ice::fail(::trust::ice::Kind::kInvariant, id, #expr, {});                          \
        }                                                                                               \
    } while (0)
#endif

#ifndef INVARIANT_TERMINATE
#define INVARIANT_TERMINATE(id, expr)                                                                   \
    do {                                                                                                \
        if (!static_cast<bool>(expr)) {                                                                 \
            ::trust::ice::terminate(::trust::ice::Kind::kInvariant, id, #expr, {});                     \
        }                                                                                               \
    } while (0)
#endif

#ifndef FAULT
#define FAULT(...) ::trust::ice::fail(::trust::ice::Kind::kUnreachable, {}, {}, ::std::format(__VA_ARGS__))
#endif

#ifndef FAULT_ID
#define FAULT_ID(id, ...) ::trust::ice::fail(::trust::ice::Kind::kUnreachable, id, {}, ::std::format(__VA_ARGS__))
#endif

#ifndef UNREACHABLE
#define UNREACHABLE(id) ::trust::ice::fail(::trust::ice::Kind::kUnreachable, id, {}, "unreachable branch")
#endif

#ifndef DEBUG_ASSERT
#define DEBUG_ASSERT(...) assert(__VA_ARGS__)
#endif
// clang-format on

#ifdef NDEBUG // For RELEASE build
#ifndef VERIFY
#define VERIFY(...) (void)(__VA_ARGS__)
#endif
#else // For DEBUG build
#ifndef VERIFY
#define VERIFY(...) assert(__VA_ARGS__)
#endif
#endif