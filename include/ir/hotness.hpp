#pragma once

// Горячесть функции — read-model flow-анализа по MIR (`FlowAnalyses`).
// Факт: функция ГОРЯЧАЯ (подсказка `@[hot@]` либо цикл в её CFG) или ХОЛОДНАЯ (`@[cold@]`).
// Потребитель — стадия `Optimize` (cost-model специализации): горячие функции специализируются
// (де-эрэйз многовариантного параметра), холодные — НЕ специализируются. Уровень представления
// (T1/T2/T3) hotness не задаёт: T1/T2 выбираются по набору типов, `@[cold@]` их не понижает.
// Модель детерминирована ([determinism.reproducibility]): обход в порядке MIR/блоков, без хеш-итерации для решений.

#include "ast/token.hpp"
#include "ir/cfg.hpp"

#include <unordered_set>
#include <vector>

namespace trust {

class AstNodeBase;
class AttrPool;
class FuncDecl;

namespace flow {

/// Горячесть объявления функции: решение cost-model (булево, без числовых весов).
class HotnessModel {
  public:
    void markHot(const FuncDecl* func) {
        EXPECT(func != nullptr && "hot function must not be null");
        m_hot.insert(func);
    }
    void markCold(const FuncDecl* func) {
        EXPECT(func != nullptr && "cold function must not be null");
        m_cold.insert(func);
    }

    /// Функция горячая: явная подсказка `@[hot@]` либо в её CFG есть цикл (статическая частота).
    [[nodiscard]] bool isHotFunction(const FuncDecl* func) const noexcept { return m_hot.count(func) != 0; }
    /// Функция холодная: явная подсказка `@[cold@]` — специализация запрещена (уровень представления
    /// выбирается по набору типов, общим правилом).
    [[nodiscard]] bool isColdFunction(const FuncDecl* func) const noexcept { return m_cold.count(func) != 0; }

  private:
    std::unordered_set<const FuncDecl*> m_hot;
    std::unordered_set<const FuncDecl*> m_cold;
};

/// Построить модель горячести: наличие естественного цикла (обратного ребра) делает функцию
/// горячей; подсказки `@[hot@]`/`@[cold@]` читаются со ВСЕХ FuncDecl-узлов HIR (forward-объявление —
/// тоже объявление, его подсказка не должна теряться). `attrs` — владелец атрибутов.
[[nodiscard]] HotnessModel computeHotness(const MirModule& mir, const AttrPool& attrs, const std::vector<AstNodePtr>& hirRoots);

} // namespace flow
} // namespace trust
