#pragma once
// legacy_sass.hpp — пример C++-заголовка проекта, импортирующего свою allocator-aware строку.
//
// Соответствует тесту `allocator_string_import_run.src`: TrustLang импортирует allocator-aware
// строку не через вложенный template-id в `%target` (парсер принимает только простые имена),
// а через C++-АЛИАС, объявленный в заголовке проекта. Импорт `::-` сохраняет ABI (без обёртки).
//
// `SassAllocator` — минимальный производный аллокатор (демонстрация отличного от std::allocator
// третьего template-аргумента); доверенный партнёр может подставить реальный пул/аллокатор.

#include <cstdint>
#include <memory>
#include <string>

namespace legacy {

template <class T>
struct SassAllocator : std::allocator<T> {};

using SassString = std::basic_string<char, std::char_traits<char>, SassAllocator<char>>;

// Хелперы проекта: создание строки и её размер (C++-ABI: SassString по значению/ссылке).
inline SassString sass_make() { return SassString("abc"); }
inline std::uint64_t sass_len(const SassString& s) { return s.size(); }

} // namespace legacy