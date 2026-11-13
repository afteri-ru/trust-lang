#pragma once

// Зона «привязка объявлений»: какие FuncDecl HIR обозначают ОДНУ функцию (forward + определение),
// а какие — РАЗНЫЕ. Идентичность привязки — каноническое объявление владельца (таблица символов),
// а не текст имени (R1/R21/R23).
//
// `FunctionGroup` — ОДИН контейнер записей функции (R14) из трёх подзаписей, каждая с единственным
// писателем-зоной: декларация (`binding`), политика допуска (`eligibility`), факты использования
// (`usage`). Подзаписи приватны; читатели получают const-аксессоры. Ручные фикстуры используют
// seam `FunctionGroupTestAccess` (test/unit/support).

#include "location/decl_id.hpp"
#include "optimize/analysis/signature.hpp"

#include <cstddef>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace trust {

class AstNodeBase;
class AttrPool;
class CallExpr;
class DiagnosticEngine;
class FuncDecl;
class HirModule;
class Options;
class SemanticModel;

} // namespace trust

namespace trust::optimize {

class FunctionBinding;

/// Неизменяемые факты привязки ОДНОЙ функции (writer: `collectBinding`).
struct DeclarationFacts {
    std::vector<const FuncDecl*> nodes;            ///< узлы одной привязки в порядке обхода HIR
    const FuncDecl* body = nullptr;                ///< узел с телом (решение принимается по нему)
    const FunctionTypeData* signature = nullptr;   ///< сигнатура функции (владелец факта — `semantic`)
};

/// Факты использования ОДНОЙ функции (writer: `collectUsage`). Сайт — ВХОЖДЕНИЕ вызова:
/// `...` повторяет узел в разных позициях, поэтому запись уникальна по узлу (R14).
struct UsageFacts {
    std::vector<const CallExpr*> sites;
    const AstNodeBase* firstValueUse = nullptr;    ///< адрес/косвенный вызов/захват: сайты ненаблюдаемы
};

/// Политика допуска ОДНОЙ функции (writer: `eligibility`). Порог представления сюда НЕ копируется:
/// это вход `decision` (значение глобального флага). Когда появится per-function политика, эффективный
/// порог станет полем этой подзаписи, а не второй копией глобального значения.
struct PolicyFacts {
    std::vector<std::size_t> candidatePositions;
    bool admitted = false;
};

/// ОДНА функция = узлы одной ПРИВЯЗКИ (каноническое объявление владельца): forward-объявление и
/// определение попадают в одну группу, разные перегрузки/области — в разные.
class FunctionGroup {
  public:
    [[nodiscard]] const std::vector<const FuncDecl*>& nodes() const noexcept { return m_decl.nodes; }
    [[nodiscard]] const FuncDecl* body() const noexcept { return m_decl.body; }
    /// Узел с телом либо первое объявление — единственное вычисление репрезентанта.
    [[nodiscard]] const FuncDecl& representativeOf() const;
    [[nodiscard]] const FunctionTypeData* signature() const noexcept { return m_decl.signature; }

    [[nodiscard]] const std::vector<std::size_t>& candidatePositions() const noexcept { return m_policy.candidatePositions; }
    [[nodiscard]] bool isAdmitted() const noexcept { return m_policy.admitted; }

    [[nodiscard]] const UsageFacts& usage() const noexcept { return m_usage; }

  private:
    friend FunctionBinding collectBinding(const HirModule& hir, const SemanticModel& semantics);
    friend void admitDeclaration(FunctionGroup& group, const AttrPool& attrs, const std::set<DeclId>* publishedDecls, DiagnosticEngine& diag,
                                 const Options& options);
    friend void admitUsage(FunctionGroup& group, const std::unordered_set<const AstNodeBase*>& referencedDecls, DiagnosticEngine& diag,
                           const Options& options);
    friend std::unordered_set<const AstNodeBase*> collectUsage(const HirModule& hir, FunctionBinding& binding);
    friend struct FunctionGroupTestAccess;

    DeclarationFacts m_decl;
    PolicyFacts m_policy;
    UsageFacts m_usage;
};

/// Владелец привязки: группы в порядке обхода HIR (R42) + производный индекс принадлежности.
class FunctionBinding {
  public:
    [[nodiscard]] std::size_t size() const noexcept { return m_groups.size(); }

    [[nodiscard]] FunctionGroup& at(std::size_t index) noexcept { return m_groups[index]; }
    [[nodiscard]] const FunctionGroup& at(std::size_t index) const noexcept { return m_groups[index]; }

    /// Индекс группы, к которой принадлежит узел; `nullopt` — узел не свободная функция привязки.
    [[nodiscard]] std::optional<std::size_t> groupIndexOf(const AstNodeBase* node) const noexcept;

  private:
    friend FunctionBinding collectBinding(const HirModule& hir, const SemanticModel& semantics);

    std::vector<FunctionGroup> m_groups;
    std::unordered_map<const AstNodeBase*, std::size_t> m_groupOfNode;
};

/// Отобрать свободные функции HIR и сгруппировать их (детерминированный порядок обхода — R42).
/// Лямбды, алиасы (`f :- g;`), делегаты, методы и вложенные в тело функции не входят: собственной
/// C++-функции они не эмитят.
[[nodiscard]] FunctionBinding collectBinding(const HirModule& hir, const SemanticModel& semantics);

} // namespace trust::optimize
