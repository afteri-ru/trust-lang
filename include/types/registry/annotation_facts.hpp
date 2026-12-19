#pragma once

// Маркеры объявлений, видимые из ИМПОРТИРУЕМЫХ модулей: их AST не входит в корневой AST программы,
// поэтому `@[dependent@]`/`@[thread_safe@]` регистрируются здесь (владелец — зона, не корень TypeSystem).
// Ключ зависимого объявления — типизированная идентичность: `TypeId` (типы, помеченные
// `@[container@]`), `DeclId` (функции/методы с объявлением, включая `=`-реализации builtin).

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "location/decl_id.hpp"
#include "types/type/reference_contract.hpp"
#include "types/type_id.hpp"

namespace trust {

class TypeAnnotationFacts {
  public:
    void markDependentType(TypeId type) { m_dependentTypes.insert(type); }
    void markDependentFunction(DeclId decl) {
        if (decl.isValid()) {
            m_dependentFunctions.insert(decl);
        }
    }
    void markContainerType(TypeId type) {
        if (type != INVALID_TYPE_ID) {
            m_containerTypes.insert(type);
        }
    }
    /// Контракт ссылки для импортируемого шаблона/класса (`@[ref_contract(...)]` в `.src`).
    /// Ключ — канонический TypeId объявления-шаблона; инстансы наследуют через `templateOf`.
    void markRefContract(TypeId type, ReferenceContract contract) {
        if (type != INVALID_TYPE_ID) {
            m_refContracts.insert_or_assign(type, contract);
        }
    }
    void markReleaseMethod(DeclId decl) {
        if (decl.isValid()) {
            m_releaseMethods.insert(decl);
        }
    }
    void markThreadSafeType(std::string name) { m_threadSafeTypes.insert(std::move(name)); }
    /// Тип реализует контракт хешируемости (`hash^(): UInt64`) — факт семантики для кодогена
    /// (автоспециализация импортированного `std::hash<T>`).
    void markHasHashContract(TypeId type) {
        if (type != INVALID_TYPE_ID) {
            m_hashContractTypes.insert(type);
        }
    }

    /// Устаревший (`@[deprecated@]`) конструктор типа: `arity` — число параметров, `message` — текст
    /// атрибута (или общее сообщение). Ключ — TypeId (виден из точки построения `:T(args)`).
    void markDeprecatedCtor(TypeId type, std::size_t arity, std::string message) {
        m_deprecatedCtors.insert_or_assign(std::pair{type, arity}, std::move(message));
    }

    [[nodiscard]] bool isDependentTypeMarked(TypeId type) const noexcept { return m_dependentTypes.contains(type); }
    [[nodiscard]] bool isDependentFunction(DeclId decl) const noexcept { return decl.isValid() && m_dependentFunctions.contains(decl); }
    [[nodiscard]] bool isContainerTypeMarked(TypeId type) const noexcept { return m_containerTypes.contains(type); }
    [[nodiscard]] std::optional<ReferenceContract> refContractOf(TypeId type) const noexcept {
        const auto it = m_refContracts.find(type);
        if (it == m_refContracts.end()) {
            return std::nullopt;
        }
        return it->second;
    }
    [[nodiscard]] bool isReleaseMethod(DeclId decl) const noexcept { return decl.isValid() && m_releaseMethods.contains(decl); }
    [[nodiscard]] bool isThreadSafeType(std::string_view name) const { return m_threadSafeTypes.contains(std::string(name)); }
    [[nodiscard]] bool hasHashContract(TypeId type) const noexcept { return m_hashContractTypes.contains(type); }
    [[nodiscard]] const std::string* deprecatedCtorMessage(TypeId type, std::size_t arity) const {
        const auto it = m_deprecatedCtors.find(std::pair{type, arity});
        return it != m_deprecatedCtors.end() ? &it->second : nullptr;
    }

    /// Единственная точка инвалидации: вызывается `TypeSystem::reset()`.
    void reset() noexcept {
        m_dependentTypes.clear();
        m_dependentFunctions.clear();
        m_containerTypes.clear();
        m_refContracts.clear();
        m_releaseMethods.clear();
        m_threadSafeTypes.clear();
        m_hashContractTypes.clear();
        m_deprecatedCtors.clear();
    }

  private:
    std::set<TypeId> m_dependentTypes;
    std::set<DeclId> m_dependentFunctions;
    std::set<TypeId> m_containerTypes;
    std::map<TypeId, ReferenceContract> m_refContracts;
    std::set<DeclId> m_releaseMethods;
    std::set<std::string> m_threadSafeTypes;
    std::set<TypeId> m_hashContractTypes;
    std::map<std::pair<TypeId, std::size_t>, std::string> m_deprecatedCtors;
};

} // namespace trust