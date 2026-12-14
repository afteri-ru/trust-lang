// Регулярные выражения Flex: разбор шаблона и построение NFA (Томпсон).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lexgen {

struct ClassRange {
    int lo;
    int hi;
};

enum class RKind : unsigned char { Empty, Char, Any, Set, Concat, Alt, Star, Plus, Opt };

struct RNode;
using RNodePtr = std::shared_ptr<RNode>;

struct RNode {
    RKind kind = RKind::Empty;
    int ch = 0;                     ///< Char
    std::vector<ClassRange> ranges; ///< Set
    std::vector<RNodePtr> kids;     ///< Concat/Alt аргументы, Star/Plus/Opt — один
};

/// Разбор шаблона: раскрывает `{name}` из определений, поддерживает классы, escapes,
/// группировку, альтернативу и кванторы. `where` — позиция для диагностики.
[[nodiscard]] RNodePtr parseRegex(std::string_view pattern, const std::map<std::string, std::string>& definitions, const std::string& where);

// -- NFA (Томпсон) --
struct NfaState {
    std::vector<int> eps;                        ///< ε-переходы
    std::vector<std::pair<ClassRange, int>> out; ///< переходы по символу
    int acceptRule = -1;                         ///< >==0 — принимающее состояние правила
};

struct Nfa {
    std::vector<NfaState> states;

    [[nodiscard]] int addState();
};

struct Frag {
    int start;
    int end;
};

/// Включает правило `rule_id` с шаблоном `root` в автомат; возвращает стартовое состояние фрагмента.
int nfaAddRule(Nfa& nfa, int rule_id, const RNodePtr& root);

} // namespace lexgen