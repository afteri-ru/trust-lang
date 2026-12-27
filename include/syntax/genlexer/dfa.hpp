// Построение DFA по NFA: подмножества + компактные таблицы.
// Хранимое представление автомата — ЕДИНСТВЕННОЕ: классы эквивалентности байтов и
// диапазоны переходов по классам. Чтение — только через transitionOf ([fact.owner]/[fact.single-derivation]).
#pragma once

#include <string>
#include <vector>

#include "syntax/genlexer/regex.hpp"
#include "syntax/genlexer/spec.hpp"

namespace lexgen {

inline constexpr int kAlphabetSize = 256;

struct Dfa {
    int stateCount = 0;
    std::vector<int> accept;           ///< [state] -> номер правила | -1
    std::vector<int> startByCondition; ///< [conditionId] -> стартовое состояние
    std::vector<int> classOf;          ///< [byte] -> класс эквивалентности
    int classCount = 0;
    std::vector<int> edgeOff; ///< [state + 1] -> конец диапазонов состояния
    std::vector<int> edgeLo;  ///< диапазон классов [lo, hi] -> переход
    std::vector<int> edgeHi;
    std::vector<int> edgeTo; ///< -1 — перехода нет (диапазон не хранится)
};

/// Единственный путь чтения перехода: state × byte -> state | -1.
[[nodiscard]] int transitionOf(const Dfa& dfa, int state, int byte);

/// Строит DFA из NFA и описания (старты по правилам каждого start-condition).
[[nodiscard]] Dfa buildDfa(Nfa& nfa, const LexSpec& spec);

} // namespace lexgen