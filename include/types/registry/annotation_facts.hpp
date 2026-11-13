#pragma once

// Маркеры объявлений, видимые из ИМПОРТИРУЕМЫХ модулей: их AST не входит в корневой AST программы,
// поэтому `@[borrowed]`/`@[thread_safe]` регистрируются здесь (владелец — зона, не корень TypeSystem).
// Ключ — написание trust-имени: потребитель сопоставляет маркер с написанием в AST-узле (тип/вызов).

#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace trust {

class TypeAnnotationFacts {
  public:
    void markBorrowedClass(std::string name) { m_borrowedClasses.insert(std::move(name)); }
    void markBorrowedMethod(std::string name) { m_borrowedMethods.insert(std::move(name)); }
    void markThreadSafeType(std::string name) { m_threadSafeTypes.insert(std::move(name)); }

    [[nodiscard]] const std::set<std::string>& borrowedClasses() const noexcept { return m_borrowedClasses; }
    [[nodiscard]] const std::set<std::string>& borrowedMethods() const noexcept { return m_borrowedMethods; }
    [[nodiscard]] bool isThreadSafeType(std::string_view name) const { return m_threadSafeTypes.contains(std::string(name)); }

    /// Единственная точка инвалидации: вызывается `TypeSystem::reset()`.
    void reset() noexcept {
        m_borrowedClasses.clear();
        m_borrowedMethods.clear();
        m_threadSafeTypes.clear();
    }

  private:
    std::set<std::string> m_borrowedClasses;
    std::set<std::string> m_borrowedMethods;
    std::set<std::string> m_threadSafeTypes;
};

} // namespace trust