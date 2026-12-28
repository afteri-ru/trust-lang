#pragma once

// Компиляторный слой над ОБЩИМ заголовком контракта представления рантайма
// `runtime/trust/type_state.hpp`:
// TypeId/QualType, layout-константы и разбор битов определены РОВНО ОДИН РАЗ (там же, где их
// использует рантайм), чтобы компилятор и рантайм не могли разойтись в представлении.
// Здесь остаются только компилятор-специфичные операции:
//   * makeTypeId — валидирующее конструирование (EXPECT на 24-битный registry_index);
//   * isTrustedType — семантический флаг TypeKind (компиляторное понятие).
// Путь `runtime/trust/...` разрешается через PROJECT_INCLUDE_DIR (include/): include-путь
// компилятора НЕ расширяется, прочие переопределяемые runtime-заголовки ему не видны.

#include <cstdint>
#include <optional>

#include "trust/type_state.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"

namespace trust {

/// Проекции TypeKind от готовой identity/state: единственный путь декодирования ([fact.single-derivation]).
/// Канонизация НЕ выполняется — вызывающий сам решает, применять ли `desugaredTypeId`.
constexpr Group typeGroupOf(TypeId id) noexcept {
    return typeGroupOf(getTypeKind(id));
}
constexpr Group typeGroupOf(QualType state) noexcept {
    return typeGroupOf(kindOf(state));
}
constexpr uint8_t typeDataOf(TypeId id) noexcept {
    return typeDataOf(getTypeKind(id));
}
constexpr uint8_t typeDataOf(QualType state) noexcept {
    return typeDataOf(kindOf(state));
}
constexpr std::optional<RefType> typeRefOf(TypeId id) noexcept {
    return typeRefOf(getTypeKind(id));
}
constexpr std::optional<RefType> typeRefOf(QualType state) noexcept {
    return typeRefOf(kindOf(state));
}
constexpr TypeClass typeClassOf(TypeId id) noexcept {
    return typeClassOf(getTypeKind(id));
}
constexpr TypeClass typeClassOf(QualType state) noexcept {
    return typeClassOf(kindOf(state));
}
constexpr SizeUnit typeSizeUnitOf(TypeId id) noexcept {
    return typeSizeUnitOf(getTypeKind(id));
}
constexpr SizeUnit typeSizeUnitOf(QualType state) noexcept {
    return typeSizeUnitOf(kindOf(state));
}
/// Ось вида ссылки типа; тип без вида ссылки (значение) — `RefAxis::Value`.
constexpr RefAxis refAxisOf(TypeId id) noexcept {
    const std::optional<RefType> ref = typeRefOf(id);
    return ref.has_value() ? refAxisOf(*ref) : RefAxis::Value;
}
constexpr RefAxis refAxisOf(QualType state) noexcept {
    const std::optional<RefType> ref = typeRefOf(state);
    return ref.has_value() ? refAxisOf(*ref) : RefAxis::Value;
}

/// true, если константность относится к ЦЕЛИ: низкоуровневый const pointee
/// (`const T*`/`const T&`/`shared<const T>`, bit 26 identity) ЛИБО top-level const у невладеющего
/// view (`&^`/`*^`). У умных видов (shared/weak/unique) top-level const — константность
/// ПРИВЯЗКИ (перепривязка запрещена), целью не является: запись `*ref` разрешена (REFType.md §15.3).
/// Единственный предикат канона «константность цели» — используется и проверкой присваивания,
/// и проекцией pointee при разыменовании.
[[nodiscard]] constexpr bool isConstView(QualType state) noexcept {
    if (!state.isValid()) {
        return false;
    }
    const TypeId id = state.getTypeId();
    const std::optional<RefType> ref = typeRefOf(id);
    return hasPointeeConstFlag(getTypeKind(id)) || (ref.has_value() && isViewRefKind(*ref) && state.isConst());
}

/// Низкоуровневый const ЗНАЧЕНИЯ (`const T` как identity, не qualifier): бит 26 на не-ссылочном
/// типе. Единственный потребитель — типовой АРГУМЕНТ шаблона (`std::span<const T>`,
/// `std::pair<const K, V>`): в C++ `const T` и `T` — разные инстансы шаблона. В позициях
/// значения низкоуровневый const затухает (decay), как в C++.
[[nodiscard]] constexpr bool isLowConstValueType(TypeId id) noexcept {
    return id != INVALID_TYPE_ID && !typeRefOf(id).has_value() && hasPointeeConstFlag(getTypeKind(id));
}
[[nodiscard]] constexpr TypeId withLowConst(TypeId id) noexcept {
    return TypeId::fromParts(setPointeeConstFlag(getTypeKind(id)), getRegistryIndex(id));
}
[[nodiscard]] constexpr TypeId withoutLowConst(TypeId id) noexcept {
    return TypeId::fromParts(clearPointeeConstFlag(getTypeKind(id)), getRegistryIndex(id));
}

/// Единственный предикат «тип несёт ссылочный вид» (fast-path бит или составной RefTypeData):
/// вид ссылки читается из TypeKind, поэтому покрывает оба представления. Алиас наследует RefType
/// базы, канонизация не требуется. INVALID → false.
[[nodiscard]] constexpr bool isReferenceType(TypeId id) noexcept {
    return id != INVALID_TYPE_ID && typeRefOf(id).has_value();
}

/// registry_index обязан влезать в 24 бита (kMaxTypeIndex); новые индексы проверяет
/// TypeStore::allocateTypeIndex (EXPECT). Явная диагностика вместо молчаливой маски: значение
/// вне диапазона заняло бы qualifier-байт и схлопнулось бы с другим identity-ключом.
inline TypeId makeTypeId(TypeKind kind, uint32_t registry_index = 0) {
    EXPECT(registry_index <= kMaxTypeIndex && "makeTypeId: registry_index exceeds 24 bits");
    return TypeId::fromParts(kind, registry_index);
}

// Бит в TypeKind (верхняя половина TypeId, Reserved). Это СЕМАНТИЧЕСКИЙ дифференциатор
// идентичности: тип/функция с пред-/пост-условиями/утверждениями не эквивалентен идентичному
// без условий. В отличие от kInferred/kConst (нижняя половина, квалификаторы вхождения),
// бит НЕ снимается getRegistryIndex/getDesugaredTypeId (маскируют нижнюю половину) и входит в
// ключи структурного интернирования (TypeKey::kind). Используется для защиты от автоматического
// вывода типа: переменная, чей выведенный тип несёт trust-условия, обязана иметь явную
// аннотацию типа (см. types/MEMORY.md, семантика analyzeVarDecl/typeExpr).
constexpr bool isTrustedType(TypeId id) noexcept {
    return hasTrustFlag(getTypeKind(id));
}

} // namespace trust
