#pragma once

// Зона «встроенные определения»: доступ к общему иммутабельному ядру BuiltinTypeCore и языковой
// предикат абстрактного структурного контейнера. Целевые C++-факты (реализации/привязки) живут ВНЕ
// языковой модели — в компоненте `target` ([target.facts-owner]); здесь их нет.

#include "location/decl_id.hpp"
#include "types/registry/builtin_type_core.hpp"
#include "types/type_id.hpp"

#include <string_view>

namespace trust {

class TypeStore;

/// [call.single-entity-and-axes]: синтетическая идентичность программного core-метода `shape` (единственный builtin-метод
/// вне `.src`): `:Tensor`/`:SparseTensor` — разные объявления. Целевое C++-имя (`DeclCppFacts`)
/// сидится `Pipeline::seedIntrinsicCppFacts` и тестовым фикстуром.
[[nodiscard]] inline DeclId builtinTensorShapeDeclId(bool sparse) noexcept {
    return syntheticDeclId(builtinSyntheticOwnerHash(), sparse ? "tensor.shape.sparse" : "tensor.shape");
}

/// Абстрактный builtin-тип, которому принадлежит реализация структурного контейнера
/// (`Array<T>`→`:Array`, `Vector<T>`→`:Vector`, `Range<T>`→`:Range`, `Tensor<T,shape>`→`:Tensor`/
/// `:SparseTensor`, `std::basic_string<E>`→`:std::basic_string`). INVALID — id не является структурным контейнером.
/// ЕДИНСТВЕННЫЙ источник правила «где живёт реализация инстанса»: используются и поиском методов/
/// членов (`BuiltinRegistry::abstractBuiltinOf`), и overlay член-типов (`TypeStore`-проекция). [fact.owner]/[fact.single-derivation].
[[nodiscard]] TypeId abstractBuiltinOfType(const TypeStore& store, TypeId id) noexcept;

/// ЕДИНЫЙ владелец членов (методов и член-типов) инстанса встроенного шаблона: абстрактный builtin
/// структурного контейнера (`abstractBuiltinOfType`: Array/Vector/Range/Tensor/Str) ЛИБО маркер
/// generic native-шаблона (`templateOf`: Optional/Pair/…). INVALID — тип не встроенный шаблон.
/// Единственный источник правила «где живёт реализация/члены инстанса» для поиска членов ([fact.owner]/[fact.single-derivation]).
[[nodiscard]] TypeId memberOwnerBuiltinOf(const TypeStore& store, TypeId id) noexcept;

class BuiltinRegistry {
  public:
    explicit BuiltinRegistry(TypeStore& store) noexcept
    : m_store(store) {}

    /// Абстрактный builtin-тип, которому принадлежит реализация структурного контейнера
    /// (`Array<T>` → `:Array`, `Range<T>` → `:Range`, `Tensor<T,shape>` → `:Tensor`/`:SparseTensor`).
    /// INVALID — id не является структурным контейнером. ЕДИНАЯ точка «где живёт реализация инстанса»:
    /// используется provider-gate и аксессорами целевых фактов (не дублировать).
    [[nodiscard]] TypeId abstractBuiltinOf(TypeId id) const noexcept;

  private:
    TypeStore& m_store;
};

} // namespace trust
