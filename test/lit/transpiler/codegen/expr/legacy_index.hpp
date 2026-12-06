#pragma once
#include <string>
namespace ext {
// Нативный контейнер проекта, чей C++ `operator[]` не проверяет границы.
using ExtString = std::string;
} // namespace ext
