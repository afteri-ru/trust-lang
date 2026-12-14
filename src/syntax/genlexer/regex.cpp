// Регулярные выражения Flex: разбор шаблона в дерево и построение NFA (Томпсон).
#include "syntax/genlexer/regex.hpp"

#include <cctype>
#include <limits>

#include "syntax/genlexer/spec.hpp"

namespace lexgen {
namespace {

constexpr int kMaxDefinitionDepth = 32;

[[nodiscard]] RNodePtr makeNode(RKind kind) {
    auto node = std::make_shared<RNode>();
    node->kind = kind;
    return node;
}

class RParser {
  public:
    RParser(std::string_view text, const std::map<std::string, std::string>& definitions, std::string where, int depth)
    : m_text(text)
    , m_definitions(definitions)
    , m_where(std::move(where))
    , m_depth(depth) {}

    RNodePtr parse() {
        auto root = parseAlt();
        if (!atEnd()) {
            fail("unexpected '" + std::string(1, peek()) + "'");
        }
        return root;
    }

  private:
    std::string_view m_text;
    const std::map<std::string, std::string>& m_definitions;
    std::string m_where;
    int m_depth;
    std::size_t m_pos = 0;

    [[nodiscard]] bool atEnd() const { return m_pos >= m_text.size(); }
    [[nodiscard]] char peek() const { return atEnd() ? '\0' : m_text[m_pos]; }

    [[noreturn]] void fail(const std::string& message) const { throw SpecError(m_where + ": bad pattern '" + std::string(m_text) + "': " + message); }

    RNodePtr parseAlt() {
        std::vector<RNodePtr> alternatives;
        alternatives.push_back(parseConcat());
        while (!atEnd() && peek() == '|') {
            ++m_pos;
            alternatives.push_back(parseConcat());
        }
        if (alternatives.size() == 1) {
            return alternatives.front();
        }
        auto node = makeNode(RKind::Alt);
        node->kids = std::move(alternatives);
        return node;
    }

    RNodePtr parseConcat() {
        std::vector<RNodePtr> items;
        while (!atEnd() && peek() != '|' && peek() != ')') {
            items.push_back(parseRepeat());
        }
        if (items.empty()) {
            return makeNode(RKind::Empty);
        }
        if (items.size() == 1) {
            return items.front();
        }
        auto node = makeNode(RKind::Concat);
        node->kids = std::move(items);
        return node;
    }

    RNodePtr parseRepeat() {
        auto atom = parseAtom();
        while (!atEnd()) {
            const char c = peek();
            if (c == '*') {
                ++m_pos;
                auto node = makeNode(RKind::Star);
                node->kids.push_back(atom);
                atom = node;
            } else if (c == '+') {
                ++m_pos;
                auto node = makeNode(RKind::Plus);
                node->kids.push_back(atom);
                atom = node;
            } else if (c == '?') {
                ++m_pos;
                auto node = makeNode(RKind::Opt);
                node->kids.push_back(atom);
                atom = node;
            } else {
                break;
            }
        }
        return atom;
    }

    RNodePtr parseAtom() {
        if (atEnd()) {
            fail("unexpected end of pattern");
        }
        const char c = peek();
        switch (c) {
        case '(': {
            ++m_pos;
            auto inner = parseAlt();
            if (atEnd() || peek() != ')') {
                fail("unbalanced '('");
            }
            ++m_pos;
            return inner;
        }
        case '[':
            return parseClass();
        case '.': {
            ++m_pos;
            return makeNode(RKind::Any);
        }
        case '"':
            return parseQuoted();
        case '\\':
            return parseEscape();
        case '{':
            return parseDefinitionRef();
        case ')':
        case '|':
        case '*':
        case '+':
        case '?':
            fail(std::string("unexpected '") + c + "'");
        case ']':
        case '}':
            fail(std::string("unexpected '") + c + "'");
        default:
            ++m_pos;
            return charNode(static_cast<unsigned char>(c));
        }
    }

    [[nodiscard]] RNodePtr charNode(int value) const {
        auto node = makeNode(RKind::Char);
        node->ch = value;
        return node;
    }

    [[nodiscard]] int parseEscapeCode() {
        // Вызывается на '\\': возвращает код символа и сдвигает курсор.
        if (atEnd()) {
            fail("trailing backslash");
        }
        const char e = m_text[m_pos++];
        switch (e) {
        case 'n':
            return '\n';
        case 't':
            return '\t';
        case 'r':
            return '\r';
        case 'f':
            return '\f';
        case 'v':
            return '\v';
        case 'a':
            return '\a';
        case 'b':
            return '\b';
        case 'x': {
            int value = 0;
            int digits = 0;
            while (!atEnd() && digits < 2 && std::isxdigit(static_cast<unsigned char>(peek()))) {
                const char h = peek();
                value = value * 16 + (std::isdigit(static_cast<unsigned char>(h)) ? h - '0' : (std::tolower(static_cast<unsigned char>(h)) - 'a' + 10));
                ++m_pos;
                ++digits;
            }
            if (digits == 0) {
                fail("\\x requires hex digits");
            }
            return value;
        }
        default:
            if (e >= '0' && e <= '7') {
                int value = e - '0';
                int digits = 1;
                while (!atEnd() && digits < 3 && peek() >= '0' && peek() <= '7') {
                    value = value * 8 + (peek() - '0');
                    ++m_pos;
                    ++digits;
                }
                return value;
            }
            return static_cast<unsigned char>(e);
        }
    }

    RNodePtr parseEscape() {
        ++m_pos; // '\\'
        return charNode(parseEscapeCode());
    }

    RNodePtr parseQuoted() {
        ++m_pos; // '"'
        std::vector<RNodePtr> items;
        while (true) {
            if (atEnd()) {
                fail("unterminated \"...\"");
            }
            const char c = m_text[m_pos];
            if (c == '"') {
                ++m_pos;
                break;
            }
            if (c == '\\') {
                ++m_pos;
                items.push_back(charNode(parseEscapeCode()));
                continue;
            }
            ++m_pos;
            items.push_back(charNode(static_cast<unsigned char>(c)));
        }
        if (items.empty()) {
            return makeNode(RKind::Empty);
        }
        if (items.size() == 1) {
            return items.front();
        }
        auto node = makeNode(RKind::Concat);
        node->kids = std::move(items);
        return node;
    }

    RNodePtr parseDefinitionRef() {
        ++m_pos; // '{'
        std::string name;
        while (!atEnd() && peek() != '}') {
            name.push_back(peek());
            ++m_pos;
        }
        if (atEnd()) {
            fail("unterminated {name}");
        }
        ++m_pos; // '}'
        if (name.empty()) {
            fail("empty {name}");
        }
        // Числовые формы `{n}`, `{n,m}` — повторение. В lexer.l они не используются;
        // молча трактовать их как определение запрещено (fail-closed).
        const bool numeric = name.find_first_not_of("0123456789,") == std::string::npos;
        if (numeric) {
            fail("bounded repetition {" + name + "} is not supported");
        }
        const auto it = m_definitions.find(name);
        if (it == m_definitions.end()) {
            fail("undefined definition {" + name + "}");
        }
        if (m_depth >= kMaxDefinitionDepth) {
            fail("definition nesting too deep at {" + name + "}");
        }
        RParser nested(it->second, m_definitions, m_where + " {" + name + "}", m_depth + 1);
        return nested.parse();
    }

    RNodePtr parseClass() {
        ++m_pos; // '['
        bool negate = false;
        if (!atEnd() && peek() == '^') {
            negate = true;
            ++m_pos;
        }
        std::vector<ClassRange> ranges;
        bool first = true;
        while (true) {
            if (atEnd()) {
                fail("unterminated [class]");
            }
            if (peek() == ']' && !first) {
                ++m_pos;
                break;
            }
            first = false;
            int lo = 0;
            if (peek() == '\\') {
                ++m_pos;
                lo = parseEscapeCode();
            } else if (peek() == ']') {
                // ']' первым символом класса — литерал.
                lo = ']';
                ++m_pos;
            } else {
                lo = static_cast<unsigned char>(peek());
                ++m_pos;
            }
            int hi = lo;
            if (!atEnd() && peek() == '-') {
                ++m_pos;
                if (atEnd()) {
                    fail("unterminated range in [class]");
                }
                if (peek() == '\\') {
                    ++m_pos;
                    hi = parseEscapeCode();
                } else {
                    hi = static_cast<unsigned char>(peek());
                    ++m_pos;
                }
                if (hi < lo) {
                    fail("invalid range in [class]");
                }
            }
            ranges.push_back(ClassRange{lo, hi});
        }
        if (!negate) {
            auto node = makeNode(RKind::Set);
            node->ranges = std::move(ranges);
            return node;
        }
        std::vector<bool> member(kAlphabetSizeBytes(), false);
        for (const auto& r : ranges) {
            for (int c = r.lo; c <= r.hi && c < kAlphabetSizeBytes(); ++c) {
                member[static_cast<std::size_t>(c)] = true;
            }
        }
        auto node = makeNode(RKind::Set);
        int c = 0;
        while (c < kAlphabetSizeBytes()) {
            if (member[static_cast<std::size_t>(c)]) {
                ++c;
                continue;
            }
            const int begin = c;
            while (c < kAlphabetSizeBytes() && !member[static_cast<std::size_t>(c)]) {
                ++c;
            }
            node->ranges.push_back(ClassRange{begin, c - 1});
        }
        return node;
    }

    static constexpr int kAlphabetSizeBytes() { return 256; }
};

} // namespace

std::shared_ptr<RNode> parseRegex(std::string_view pattern, const std::map<std::string, std::string>& definitions, const std::string& where) {
    RParser parser(pattern, definitions, where, 0);
    return parser.parse();
}

int Nfa::addState() {
    states.push_back(NfaState{});
    return static_cast<int>(states.size()) - 1;
}

namespace {

Frag buildFrag(Nfa& nfa, const RNodePtr& node) {
    switch (node->kind) {
    case RKind::Empty: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        nfa.states[static_cast<std::size_t>(start)].eps.push_back(end);
        return Frag{start, end};
    }
    case RKind::Char: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        nfa.states[static_cast<std::size_t>(start)].out.emplace_back(ClassRange{node->ch, node->ch}, end);
        return Frag{start, end};
    }
    case RKind::Any: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        nfa.states[static_cast<std::size_t>(start)].out.emplace_back(ClassRange{0, '\n' - 1}, end);
        nfa.states[static_cast<std::size_t>(start)].out.emplace_back(ClassRange{'\n' + 1, 255}, end);
        return Frag{start, end};
    }
    case RKind::Set: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        for (const auto& range : node->ranges) {
            nfa.states[static_cast<std::size_t>(start)].out.emplace_back(range, end);
        }
        return Frag{start, end};
    }
    case RKind::Concat: {
        Frag result{-1, -1};
        for (const auto& kid : node->kids) {
            const Frag part = buildFrag(nfa, kid);
            if (result.start < 0) {
                result = part;
            } else {
                nfa.states[static_cast<std::size_t>(result.end)].eps.push_back(part.start);
                result.end = part.end;
            }
        }
        return result;
    }
    case RKind::Alt: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        for (const auto& kid : node->kids) {
            const Frag part = buildFrag(nfa, kid);
            nfa.states[static_cast<std::size_t>(start)].eps.push_back(part.start);
            nfa.states[static_cast<std::size_t>(part.end)].eps.push_back(end);
        }
        return Frag{start, end};
    }
    case RKind::Star: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        const Frag body = buildFrag(nfa, node->kids.front());
        nfa.states[static_cast<std::size_t>(start)].eps.push_back(body.start);
        nfa.states[static_cast<std::size_t>(start)].eps.push_back(end);
        nfa.states[static_cast<std::size_t>(body.end)].eps.push_back(body.start);
        nfa.states[static_cast<std::size_t>(body.end)].eps.push_back(end);
        return Frag{start, end};
    }
    case RKind::Plus: {
        const Frag body = buildFrag(nfa, node->kids.front());
        nfa.states[static_cast<std::size_t>(body.end)].eps.push_back(body.start);
        return body;
    }
    case RKind::Opt: {
        const int start = nfa.addState();
        const int end = nfa.addState();
        const Frag body = buildFrag(nfa, node->kids.front());
        nfa.states[static_cast<std::size_t>(start)].eps.push_back(body.start);
        nfa.states[static_cast<std::size_t>(start)].eps.push_back(end);
        nfa.states[static_cast<std::size_t>(body.end)].eps.push_back(end);
        return Frag{start, end};
    }
    }
    throw SpecError("internal: unknown regex node kind");
}

} // namespace

int nfaAddRule(Nfa& nfa, int rule_id, const RNodePtr& root) {
    const Frag frag = buildFrag(nfa, root);
    nfa.states[static_cast<std::size_t>(frag.end)].acceptRule = rule_id;
    return frag.start;
}

} // namespace lexgen