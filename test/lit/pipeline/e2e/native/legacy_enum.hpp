#pragma once
// legacy_enum.hpp — минимальный C-заголовок с существующим C-совместимое перечисление.
// Демонстрирует полную типовую идентичность: тег `SassValueKind` объявлен здесь (opaque),
// а определение эмитит TrustLang (`@[export("SassValueKind")@] ... :Enum`). Opaque-объявление
// enum с фиксированным underlying — complete type (C++11), поэтому inline-функция может его использовать,
// а определение в том же TU дополняет его (допустимо).
#include <cstdint>

enum SassValueKind : int;

extern "C" inline int32_t sass_kind_code(SassValueKind k) {
    return static_cast<int32_t>(k);
}