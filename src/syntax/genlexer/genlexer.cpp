// Фасад генератора DFA-лексеров: описание flex (.l) -> TrustLang-модуль лексера.
#include "syntax/genlexer.hpp"

#include <string>

#include "syntax/genlexer/dfa.hpp"
#include "syntax/genlexer/emit.hpp"
#include "syntax/genlexer/parse_flex.hpp"

namespace trust {

std::string emitLexerModuleFromFlexFile(std::string const& path) {
    lexgen::LexSpec spec = lexgen::parseFlexFile(path);
    lexgen::Nfa nfa;
    const lexgen::Dfa dfa = lexgen::buildDfa(nfa, spec);
    return lexgen::emitTrustLang(spec, dfa);
}

} // namespace trust