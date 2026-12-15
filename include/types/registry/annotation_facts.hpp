#pragma once

// Маркеры объявлений, видимые из ИМПОРТИРУЕМЫХ модулей: их AST не входит в корневой AST программы,
// поэтому `@[dependent@]`/`@[thread_safe@]` регистрируются здесь (владелец — зона, не корень TypeSystem).
// Ключ — написание trust-имени: потребитель сопоставляет маркер с написанием в AST-узле (тип/вызов).

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "types/type_id.hpp"

namespace trust {

class TypeAnnotationFacts {
  public:
    void markDependentClass(std::string name) { m_dependentClasses.insert(std::move(name)); }
    void markDependentMethod(std::string name) { m_dependentMethods.insert(std::move(name)); }
    void markThreadSafeType(std::string name) { m_threadSafeTypes.insert(std::move(name)); }

    /// Устаревший (`@[deprecated@]`) конструктор типа: `arity` — число параметров, `message` — текст
    /// атрибута (или общее сообщение). Ключ — TypeId (виден из точки построения `:T(args)`).
    void markDeprecatedCtor(TypeId type, std::size_t arity, std::string message) {
        m_deprecatedCtors.insert_or_assign(std::pair{type, arity}, std::move(message));
    }

    [[nodiscard]] const std::set<std::string>& dependentClasses() const noexcept { return m_dependentClasses; }
    [[nodiscard]] const std::set<std::string>& dependentMethods() const noexcept { return m_dependentMethods; }
    [[nodiscard]] bool isThreadSafeType(std::string_view name) const { return m_threadSafeTypes.contains(std::string(name)); }
    [[nodiscard]] const std::string* deprecatedCtorMessage(TypeId type, std::size_t arity) const {
        const auto it = m_deprecatedCtors.find(std::pair{type, arity});
        return it != m_deprecatedCtors.end() ? &it->second : nullptr;
    }

    /// Единственная точка инвалидации: вызывается `TypeSystem::reset()`.
    void reset() noexcept {
        m_dependentClasses.clear();
        m_dependentMethods.clear();
        m_threadSafeTypes.clear();
        m_deprecatedCtors.clear();
    }

  private:
    std::set<std::string> m_dependentClasses;
    std::set<std::string> m_dependentMethods;
    std::set<std::string> m_threadSafeTypes;
    std::map<std::pair<TypeId, std::size_t>, std::string> m_deprecatedCtors;
};

} // namespace trust