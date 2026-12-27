#pragma once

#include <cstdint>

namespace trust {

/// Роль сегмента scope-пути типа: namespace-область или тело типа (класс/record).
/// Класс-скоуп (вложенный тип `Class::Type`) — не namespace: extension-манглинг к нему не
/// применяется.
enum class TypeScopeRole : std::uint8_t { kNamespace = 0, kTypeScope };

} // namespace trust