#pragma once

// Маркеры объявлений, видимые из ИМПОРТИРУЕМЫХ модулей: их AST не входит в корневой AST программы,
// поэтому `@[dependent]`/`@[thread_safe]` регистрируются здесь (владелец — зона, не корень TypeSystem).
// Ключ — написание trust-имени: потребитель сопоставляет маркер с написанием в AST-узле (тип/вызов).

#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace trust {

class TypeAnnotationFacts {
  public:
    void markDependentClass(std::string name) { m_dependentClasses.insert(std::move(name)); }
    void markDependentMethod(std::string name) { m_dependentMethods.insert(std::move(name)); }
    void markThreadSafeType(std::string name) { m_threadSafeTypes.insert(std::move(name)); }

    [[nodiscard]] const std::set<std::string>& dependentClasses() const noexcept { return m_dependentClasses; }
    [[nodiscard]] const std::set<std::string>& dependentMethods() const noexcept { return m_dependentMethods; }
    [[nodiscard]] bool isThreadSafeType(std::string_view name) const { return m_threadSafeTypes.contains(std::string(name)); }

    /// Единственная точка инвалидации: вызывается `TypeSystem::reset()`.
    void reset() noexcept {
        m_dependentClasses.clear();
        m_dependentMethods.clear();
        m_threadSafeTypes.clear();
    }

  private:
    std::set<std::string> m_dependentClasses;
    std::set<std::string> m_dependentMethods;
    std::set<std::string> m_threadSafeTypes;
};

} // namespace trust