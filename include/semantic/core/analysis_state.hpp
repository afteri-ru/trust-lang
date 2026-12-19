#pragma once

// Изменяемое состояние ОДНОГО прогона семантики, не являющееся фактом AST:
// проекция символов для LSP, набор уже проанализированных тел модулей и счётчики
// синтезируемых временных. Факты для бэкендов живут в полях узлов AST, не здесь.

#include "location/module_index.hpp"
#include "symbols/symbol_index.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace trust {

class AstNodeBase;

class AnalysisState {
  public:
    /// Проекция объявлений для LSP (заполняется SymbolCollectorHook).
    SymbolIndex& symbolIndex() { return m_symbolIndex; }
    const SymbolIndex& symbolIndex() const { return m_symbolIndex; }

    /// Объявление с невалидной сигнатурой: диагностика уже выдана, тело не анализируется,
    /// обращение к имени не даёт каскада `undefined name` (recovery-факт прогона, не AST).
    void markInvalidSignature(const AstNodeBase* decl) { m_invalidSignatures.insert(decl); }
    [[nodiscard]] bool isInvalidSignature(const AstNodeBase* decl) const { return m_invalidSignatures.contains(decl); }

    /// Тело модуля уже проанализировано в этой компиляции (одна AST на модуль).
    [[nodiscard]] bool isModuleBodyAnalyzed(ModuleIndex module) const { return m_analyzedModuleBodies.contains(module); }
    void markModuleBodyAnalyzed(ModuleIndex module) { m_analyzedModuleBodies.insert(module); }

    /// Единственный владелец факта «ожидаемый (целевой) тип выражения в конкретной позиции»
    /// (например, `x : T := <expr>` или `@return <expr>` в функции с объявленным `:T`).
    /// Ставится объявлением-родителем ДО обхода дочернего выражения, потребляется типизатором
    /// этого же узла один раз (ожидаемый тип не течёт через произвольные выражения).
    void setExpectedType(const AstNodeBase* expr, TypeId type) {
        if (expr != nullptr && type != INVALID_TYPE_ID) {
            m_expectedTypes[expr] = type;
        }
    }
    [[nodiscard]] std::optional<TypeId> takeExpectedType(const AstNodeBase* expr) {
        if (expr == nullptr) {
            return std::nullopt;
        }
        const auto it = m_expectedTypes.find(expr);
        if (it == m_expectedTypes.end()) {
            return std::nullopt;
        }
        const TypeId type = it->second;
        m_expectedTypes.erase(it);
        return type;
    }

    /// Уникальный id синтезируемой временной scrutinee match (`_matchN`).
    int nextMatchTempId() noexcept { return ++m_match_temp_counter; }
    /// Уникальный id синтезируемой временной hoist возврата (`trust_res_N`).
    int nextResultTempId() noexcept { return ++m_result_temp_counter; }

  private:
    SymbolIndex m_symbolIndex;
    std::unordered_set<ModuleIndex> m_analyzedModuleBodies;
    std::unordered_set<const AstNodeBase*> m_invalidSignatures;
    std::unordered_map<const AstNodeBase*, TypeId> m_expectedTypes;
    int m_match_temp_counter = 0;
    int m_result_temp_counter = 0;
};

} // namespace trust
