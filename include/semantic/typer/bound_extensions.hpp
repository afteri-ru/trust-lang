#pragma once

// [call.scope-aware-bounds]: провайдер свободных функций/расширений из ЛЕКСИЧЕСКОЙ области объявления ограниченной
// сущности (definition-site). Кандидатов поставляет semantic; `types` остаётся владельцем
// отношений/требований (`BoundFreeExtensionProvider` в types/call/template_bound.hpp).

#include "semantic/core/pass.hpp"
#include "types/call/template_bound.hpp"
#include "types/type_read.hpp"

#include <string_view>
#include <vector>

namespace trust {

class AstNodeBase;
class DeclNodeIndex;
class Symbol;
struct MethodRef;
struct ExtensionCandidateSet;

/// Проекция объявлений, задающих ЛЕКСИЧЕСКУЮ область definition-site: все объявления-перегрузки
/// (для символа свободной функции) либо записи-объявления метода (для `MethodRef`). ЕДИНЫЙ
/// сборщик области для всех потребителей [call.scope-aware-bounds] (без него фабрики ниже повторяли бы цикл).
void appendBoundDeclarations(AnalysisContext& actx, const Symbol& symbol, std::vector<const AstNodeBase*>& out);
void appendBoundDeclarations(AnalysisContext& actx, const MethodRef& method, std::vector<const AstNodeBase*>& out);

/// Область объявления: набор объявлений-владельцев ограничений (функция/тип) и функция-провайдер
/// кандидатов для `boundViolationReason`. Время жизни — один вызов резолва (без кеша).
class BoundExtensionScope {
  public:
    BoundExtensionScope(AnalysisContext& actx, std::vector<const AstNodeBase*> declarations);
    /// Definition-site область по одному узлу-объявлению типа ([call.scope-aware-bounds]): для путей `TypeResolution`,
    /// где нет `AnalysisContext` (только read-модель типов и таблица символов). `declaration == nullptr` —
    /// явная type-keyed область без free-кандидатов.
    BoundExtensionScope(const TypeReadModel& reg, const SymbolTable& symbols, const AstNodeBase* declaration);

    /// Фабрики области definition-site по владельцу факта ([fact.owner]/[call.scope-aware-bounds]): единая точка сбора объявлений.
    [[nodiscard]] static BoundExtensionScope forSymbol(AnalysisContext& actx, const Symbol& symbol);
    [[nodiscard]] static BoundExtensionScope forMethod(AnalysisContext& actx, const MethodRef& method);
    [[nodiscard]] static BoundExtensionScope forCandidates(AnalysisContext& actx, const ExtensionCandidateSet& set);
    /// Definition-site область объединённого набора `member ∪ extension` ([call.single-resolver]/[call.scope-aware-bounds]): объявления
    /// перегрузок метода (если задан) плюс объявления-владельцы видимых type-scope расширений.
    [[nodiscard]] static BoundExtensionScope forMemberAndExtensions(AnalysisContext& actx, const MethodRef* method, const ExtensionCandidateSet& set);
    [[nodiscard]] static BoundExtensionScope none(AnalysisContext& actx);

    [[nodiscard]] BoundFreeExtensionProvider provider() noexcept;

    [[nodiscard]] std::vector<BoundFreeExtension> candidates(TypeId candidate, std::string_view memberName);

  private:
    TypeReadModel m_reg;
    const SymbolTable* m_symbols;
    const DeclNodeIndex* m_declNodes = nullptr;
    std::vector<const AstNodeBase*> m_declarations;
};

} // namespace trust
