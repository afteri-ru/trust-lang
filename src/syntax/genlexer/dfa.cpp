// Построение DFA по NFA: подмножества, затем сжатие в классы эквивалентности и диапазоны.
#include "syntax/genlexer/dfa.hpp"

#include <algorithm>
#include <deque>
#include <map>

namespace lexgen {
namespace {

void addClosure(const Nfa& nfa, std::vector<int>& set) {
    std::vector<bool> seen(nfa.states.size(), false);
    for (const int state : set) {
        seen[static_cast<std::size_t>(state)] = true;
    }
    std::deque<int> work(set.begin(), set.end());
    while (!work.empty()) {
        const int state = work.front();
        work.pop_front();
        for (const int next : nfa.states[static_cast<std::size_t>(state)].eps) {
            if (!seen[static_cast<std::size_t>(next)]) {
                seen[static_cast<std::size_t>(next)] = true;
                work.push_back(next);
                set.push_back(next);
            }
        }
    }
    std::sort(set.begin(), set.end());
    set.erase(std::unique(set.begin(), set.end()), set.end());
}

} // namespace

int transitionOf(const Dfa& dfa, int state, int byte) {
    const int cls = dfa.classOf[static_cast<std::size_t>(byte)];
    for (int i = dfa.edgeOff[static_cast<std::size_t>(state)]; i < dfa.edgeOff[static_cast<std::size_t>(state) + 1]; ++i) {
        if (cls >= dfa.edgeLo[static_cast<std::size_t>(i)] && cls <= dfa.edgeHi[static_cast<std::size_t>(i)]) {
            return dfa.edgeTo[static_cast<std::size_t>(i)];
        }
    }
    return -1;
}

Dfa buildDfa(Nfa& nfa, const LexSpec& spec) {
    if (spec.rules.empty()) {
        throw SpecError("description has no rules");
    }

    std::vector<int> ruleStart(spec.rules.size(), -1);
    for (const auto& rule : spec.rules) {
        const std::string where = "rule " + std::to_string(rule.id) + " '" + rule.patternText + "'";
        const RNodePtr root = parseRegex(rule.patternText, spec.definitions, where);
        ruleStart[static_cast<std::size_t>(rule.id)] = nfaAddRule(nfa, rule.id, root);
    }

    std::map<std::vector<int>, int> stateIndex;
    std::vector<std::vector<int>> keys;
    const auto state_for = [&](std::vector<int> set) -> int {
        addClosure(nfa, set);
        const auto it = stateIndex.find(set);
        if (it != stateIndex.end()) {
            return it->second;
        }
        const int id = static_cast<int>(keys.size());
        stateIndex.emplace(set, id);
        keys.push_back(set);
        return id;
    };

    std::vector<int> conditionStart(spec.conditions.size(), -1);
    for (const auto& condition : spec.conditions) {
        std::vector<int> startSet;
        for (const auto& rule : spec.rules) {
            if (std::find(rule.startStates.begin(), rule.startStates.end(), condition.id) != rule.startStates.end()) {
                startSet.push_back(ruleStart[static_cast<std::size_t>(rule.id)]);
            }
        }
        conditionStart[static_cast<std::size_t>(condition.id)] = state_for(std::move(startSet));
    }

    // -- Подмножества: dense-таблица как промежуточный (производный) факт --
    for (std::size_t cursor = 0; cursor < keys.size(); ++cursor) {
        const std::vector<int>& set = keys[cursor];
        std::vector<std::vector<int>> buckets(kAlphabetSize);
        for (const int state : set) {
            for (const auto& edge : nfa.states[static_cast<std::size_t>(state)].out) {
                const int begin = std::max(0, edge.first.lo);
                const int end = std::min(kAlphabetSize - 1, edge.first.hi);
                for (int c = begin; c <= end; ++c) {
                    buckets[static_cast<std::size_t>(c)].push_back(edge.second);
                }
            }
        }
        for (int c = 0; c < kAlphabetSize; ++c) {
            std::vector<int>& target = buckets[static_cast<std::size_t>(c)];
            if (target.empty()) {
                continue;
            }
            std::sort(target.begin(), target.end());
            target.erase(std::unique(target.begin(), target.end()), target.end());
            addClosure(nfa, target);
            state_for(std::move(target));
        }
    }

    Dfa dfa;
    dfa.stateCount = static_cast<int>(keys.size());
    dfa.accept.assign(static_cast<std::size_t>(dfa.stateCount), -1);
    dfa.startByCondition.assign(spec.conditions.size(), -1);

    const std::size_t stride = static_cast<std::size_t>(dfa.stateCount) * kAlphabetSize;
    std::vector<int> dense(stride, -1);

    for (std::size_t id = 0; id < keys.size(); ++id) {
        const std::vector<int>& set = keys[id];
        int accept = -1;
        for (const int state : set) {
            const int rule = nfa.states[static_cast<std::size_t>(state)].acceptRule;
            if (rule >= 0 && (accept < 0 || rule < accept)) {
                accept = rule; // при равной длине побеждает более раннее правило
            }
        }
        dfa.accept[id] = accept;

        std::vector<std::vector<int>> buckets(kAlphabetSize);
        for (const int state : set) {
            for (const auto& edge : nfa.states[static_cast<std::size_t>(state)].out) {
                const int begin = std::max(0, edge.first.lo);
                const int end = std::min(kAlphabetSize - 1, edge.first.hi);
                for (int c = begin; c <= end; ++c) {
                    buckets[static_cast<std::size_t>(c)].push_back(edge.second);
                }
            }
        }
        for (int c = 0; c < kAlphabetSize; ++c) {
            std::vector<int>& target = buckets[static_cast<std::size_t>(c)];
            if (target.empty()) {
                continue;
            }
            std::sort(target.begin(), target.end());
            target.erase(std::unique(target.begin(), target.end()), target.end());
            addClosure(nfa, target);
            const auto it = stateIndex.find(target);
            if (it == stateIndex.end()) {
                throw SpecError("internal: DFA subset was not enumerated");
            }
            dense[id * kAlphabetSize + static_cast<std::size_t>(c)] = it->second;
        }
    }

    for (const auto& condition : spec.conditions) {
        const int start = conditionStart[static_cast<std::size_t>(condition.id)];
        dfa.startByCondition[static_cast<std::size_t>(condition.id)] = start;
        if (start >= 0 && dfa.accept[static_cast<std::size_t>(start)] >= 0) {
            throw SpecError("rule " + std::to_string(dfa.accept[static_cast<std::size_t>(start)]) + " matches the empty string");
        }
    }

    // -- Сжатие: классы эквивалентности байтов по вектору переходов --
    dfa.classOf.assign(kAlphabetSize, 0);
    std::map<std::vector<int>, int> classIndex;
    for (int byte = 0; byte < kAlphabetSize; ++byte) {
        std::vector<int> signature(static_cast<std::size_t>(dfa.stateCount));
        for (int state = 0; state < dfa.stateCount; ++state) {
            signature[static_cast<std::size_t>(state)] = dense[static_cast<std::size_t>(state) * kAlphabetSize + static_cast<std::size_t>(byte)];
        }
        const auto it = classIndex.find(signature);
        if (it != classIndex.end()) {
            dfa.classOf[static_cast<std::size_t>(byte)] = it->second;
        } else {
            const int id = static_cast<int>(classIndex.size());
            classIndex.emplace(signature, id);
            dfa.classOf[static_cast<std::size_t>(byte)] = id;
        }
    }
    dfa.classCount = static_cast<int>(classIndex.size());

    // -- Диапазоны переходов по классам --
    dfa.edgeOff.assign(static_cast<std::size_t>(dfa.stateCount) + 1, 0);
    for (int state = 0; state < dfa.stateCount; ++state) {
        std::vector<int> targetOfClass(static_cast<std::size_t>(dfa.classCount), -1);
        for (int byte = 0; byte < kAlphabetSize; ++byte) {
            const int cls = dfa.classOf[static_cast<std::size_t>(byte)];
            targetOfClass[static_cast<std::size_t>(cls)] = dense[static_cast<std::size_t>(state) * kAlphabetSize + static_cast<std::size_t>(byte)];
        }
        int cls = 0;
        while (cls < dfa.classCount) {
            const int target = targetOfClass[static_cast<std::size_t>(cls)];
            if (target < 0) {
                ++cls;
                continue;
            }
            const int lo = cls;
            while (cls + 1 < dfa.classCount && targetOfClass[static_cast<std::size_t>(cls + 1)] == target) {
                ++cls;
            }
            dfa.edgeLo.push_back(lo);
            dfa.edgeHi.push_back(cls);
            dfa.edgeTo.push_back(target);
            ++cls;
        }
        dfa.edgeOff[static_cast<std::size_t>(state) + 1] = static_cast<int>(dfa.edgeLo.size());
    }

    return dfa;
}

} // namespace lexgen