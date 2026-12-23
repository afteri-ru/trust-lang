#pragma once

// Query-сервис «текущая позиция в скоуп-стеке»: путь области имён, текущая функция/класс,
// признаки тела типа/цикла/локального скоупа. Собственного состояния не добавляет: всё
// выводится из SymbolTable, кэшируется только namespace-путь (ключ: глубина стека +
// узел-создатель — каждый creator посещается ОДИН раз).

#include "ast/ast_nodes.hpp"
#include "ast/trust_prop.hpp"
#include "symbols/symbol_table.hpp"
#include "types/type/scope_role.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class Context;

class NamespaceScope {
  public:
    NamespaceScope(Context& ctx, const SymbolTable& symbols);

    /// Путь текущей области имён (например "ns::inner"); пустой - глобальная.
    [[nodiscard]] std::string namespacePath() const;
    /// Роли сегментов текущего namespacePath (Namespace/TypeScope), внешний→внутренний.
    [[nodiscard]] const std::vector<TypeScopeRole>& namespaceRoles() const;
    /// Полная область имён: "::ns::name::" (глобальная → "::").
    [[nodiscard]] std::string namespaceFull() const;
    /// Include-директивы (`@[include(...)@]`) ВСЕХ объемлющих namespace-областей (внутренняя→внешняя,
    /// с аргументами в порядке объявления). Единственный аксессор факта «C++-зависимости области»:
    /// потребитель не хранит копию, а анализатор типа материализует её в `CppTypeFacts` (on-use).
    [[nodiscard]] std::vector<std::string> scopeIncludeDirectives() const;
    /// Имена библиотек (`@[link(...)@]`) объёмлющих namespace-областей (там же, где include).
    [[nodiscard]] std::vector<std::string> scopeLinkLibs() const;
    /// Ближайшая функция (по скоупам снизу вверх) или nullptr.
    [[nodiscard]] const FuncDecl* currentFunc() const;
    /// Ближайший класс (по скоупам снизу вверх) или nullptr.
    [[nodiscard]] const ClassDecl* currentClass() const;
    /// Анализ идёт ВНУТРИ тела типа (Record/Class) - член-объявление, а не top-level функция.
    [[nodiscard]] bool insideTypeBody() const;
    /// Доступен ли неявный приёмник `$0` в текущей позиции: тело экземплярного (не static)
    /// метода типа, не лямбда. Единственный предикат для `$0`/`self`/`this`/`: $0` и
    /// разрешения членов «текущего объекта» без объекта.
    [[nodiscard]] bool hasImplicitReceiver() const;
    /// TypeId ближайшего тела типа (Record/Class) в стеке скоупов; INVALID_TYPE_ID - вне тела типа.
    /// Идентичность материализует семантика на узле-объявлении (`IdentName::resolvedTypeId`);
    /// используется проверкой C++-доступа к членам класса.
    [[nodiscard]] TypeId currentTypeBodyId() const;
    /// Краткое имя текущей функции (без native-префикса '%').
    [[nodiscard]] std::string funcShortName() const;
    /// Полное имя функции: "ns::name" (квалифицированное областью имён).
    [[nodiscard]] std::string qualifiedFuncName() const;
    /// Требует нахождения внутри функции: иначе диагностика Severity::Error и false.
    [[nodiscard]] bool requireFunction(const AstNodeBase& node, const char* macro) const;
    /// True, если текущий скоуп локальный (в стеке скоупов есть FuncDecl).
    [[nodiscard]] bool isInLocalScope() const;
    /// True, если текущий узел находится ВНУТРИ тела цикла.
    [[nodiscard]] bool isInLoop() const;
    /// Вид ближайшего trust-контракта из стека скоупов (kUnknown - вне контракта).
    [[nodiscard]] PropertyKind currentTrustKind() const;

  private:
    Context& m_ctx;
    const SymbolTable& m_symbols;

    mutable std::size_t m_pathDepth = 0;
    mutable const AstNodeBase* m_pathCreator = nullptr;
    mutable std::string m_path;
    mutable std::vector<TypeScopeRole> m_pathRoles;
};

} // namespace trust
