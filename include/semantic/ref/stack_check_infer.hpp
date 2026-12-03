#pragma once

// Контроль переполнения стека для рекурсивных функций (режимы --stack-check=recursion|auto).
// Пост-проход после `inferAndValidateFunctionAttrs`: использует ЕДИНЫЙ AST-граф вызовов
// (`semantic/verify/call_graph.hpp`), рекурсия = SCC>1 или self-loop:
//   - recursion: диагностика -Wstack-check-infer на незащищённые рекурсивные функции;
//   - auto: авто-добавление атрибута stack_check (manual=false) на рекурсивные функции, чтобы
//     транспилятор вставил проверку перед каждым вызовом.
// В режимах off/explicit политика не применяется.

#include "semantic/verify/call_graph.hpp"

namespace trust {

class AnalysisContext;

/// Применить политику контроля стека к рекурсивным функциям общего графа вызовов.
void inferStackCheck(AnalysisContext& actx, const AstCallGraph& graph);

} // namespace trust
