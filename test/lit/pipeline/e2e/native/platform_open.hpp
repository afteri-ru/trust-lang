#pragma once
// platform_open.hpp — C++-шов примера порта: разные системы за ОДНИМ стабильным интерфейсом.
// Низкоуровневый платформенный API остаётся в C++ (#ifdef _WIN32 — проекция платформы),
// а TrustLang выбирает нужную ветку через @_OPTION_SWITCH_(@_TARGET_OS_, ...) без C-препроцессора.

#include <cstdint>

namespace legacy {

#if defined(_WIN32)
// Windows: демонстрационно «широкий» API отдаёт смещённое значение.
inline std::int64_t win_open(std::int64_t code) { return code + 100; }
#else
// POSIX: байтовый API.
inline std::int64_t posix_open(std::int64_t code) { return code; }
#endif

} // namespace legacy