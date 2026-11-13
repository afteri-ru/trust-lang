#pragma once

// Реестры встроенных рефлекторов (`__name__`) и их проекции.
// ЕДИНСТВЕННЫЙ источник перечня — `types/reflect/reflect_builtin_x.hpp` (x-macro).
// Проекции (enum, таблица имён/описаний, поиск по имени, подсказка ближайшего имени,
// список для LSP/справки) производятся из него; второго списка нет.

#include "types/reflect/reflect_builtin_x.hpp"

#include "utils/strings.hpp"

#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust::reflect {

/// Вид аргументов рефлектора (см. WHY-комментарий в reflect_builtin_x.hpp).
enum class ReflectArgKind : std::uint8_t {
    kTypeOrValue,
    kType,
    /// Тип-имя или имя объявления-типа: `:T` резолвится как символ (не инстанциируется), поэтому
    /// достижим АБСТРАКТНЫЙ шаблон (`__templateparams__(:Box)`); значение — по статическому типу.
    kTypeOrDecl,
    kDecl,
    kDeclAndString,
    /// Один аргумент — литерал системного имени оператора (`funcname(`==`)`): результат —
    /// каноническое dunder-имя (`__eq__`). Не тип и не значение: аргумент не типизируется.
    kOperatorSymbol,
};

/// Идентификаторы встроенных рефлекторов (генерируются из TRUST_REFLECT_BUILTINS).
enum class ReflectId : int {
#define X(Name, Str, Kind, Desc) Name,
    TRUST_REFLECT_BUILTINS(X)
#undef X
        Count,
};

inline constexpr struct ReflectEntry {
    const char* name;
    ReflectArgKind kind;
    const char* desc;
} kReflectBuiltins[] = {
#define X(Name, Str, Kind, Desc) {Str, Kind, Desc},
    TRUST_REFLECT_BUILTINS(X)
#undef X
};

inline constexpr std::size_t kReflectBuiltinCount = static_cast<std::size_t>(ReflectId::Count);
static_assert(std::size(kReflectBuiltins) == kReflectBuiltinCount, "reflect registry: table/enum size mismatch");

constexpr const char* reflectName(ReflectId id) {
    return kReflectBuiltins[static_cast<std::size_t>(id)].name;
}
constexpr const char* reflectDesc(ReflectId id) {
    return kReflectBuiltins[static_cast<std::size_t>(id)].desc;
}
constexpr ReflectArgKind reflectArgKind(ReflectId id) {
    return kReflectBuiltins[static_cast<std::size_t>(id)].kind;
}

/// Число аргументов рефлектора — ОДНА точка (не выводить частным случаем в expander).
constexpr std::size_t reflectArity(ReflectArgKind kind) noexcept {
    return kind == ReflectArgKind::kDeclAndString ? 2u : 1u;
}
constexpr std::size_t reflectArity(ReflectId id) noexcept {
    return reflectArity(reflectArgKind(id));
}

/// Поверхностное имя без reserved-обёртки: "__fields__" → "fields".
/// Предикат reserved-пространства - единый `utils::isCompilerReservedName` (R1).
constexpr std::string_view reflectSurfaceName(std::string_view name) noexcept {
    if (utils::isCompilerReservedName(name)) {
        return name.substr(2, name.size() - 4);
    }
    return name;
}

/// Reserved-форма (обратная проекция): "fields" → "__fields__".
inline std::string reflectReservedName(std::string_view surface) {
    return "__" + std::string(surface) + "__";
}
inline std::string reflectReservedName(ReflectId id) {
    return reflectReservedName(reflectName(id));
}

/// Каноническая reserved-форма из ЛЮБОЙ равноправной записи имени: и "fields", и "__fields__" → "__fields__".
/// Единственная точка нормализации surface→reserved (call-путь SYSTEM_NAME).
inline std::string reflectReservedFormOf(std::string_view name) {
    return reflectReservedName(reflectSurfaceName(name));
}

/// Единственный вход распознавания имени рефлектора: принимает обе равноправные формы.
inline std::optional<ReflectId> reflectIdOf(std::string_view name) {
    const std::string_view surface = reflectSurfaceName(name);
    for (std::size_t i = 0; i < kReflectBuiltinCount; ++i) {
        if (std::string_view(kReflectBuiltins[i].name) == surface) {
            return static_cast<ReflectId>(i);
        }
    }
    return std::nullopt;
}

std::vector<std::string> reflectBuiltinNames();

/// Ближайшее по написанию имя реестра (подсказка «did you mean»); пусто — нет близкого.
std::string_view closestReflectName(std::string_view name) noexcept;

} // namespace trust::reflect