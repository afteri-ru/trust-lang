// Разбор описания Flex (.l) в модель LexSpec.
// Вход — тот же файл, что получает flex; нарушения диагностируются как SpecError.
#include "syntax/genlexer/parse_flex.hpp"

#include <array>
#include <cctype>
#include <fstream>
#include <set>
#include <utility>
#include <sstream>

namespace lexgen {
namespace {

[[nodiscard]] bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] bool isInlineSpace(char c) {
    return c == ' ' || c == '\t';
}

[[nodiscard]] bool isNameStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

[[nodiscard]] bool isNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-';
}

[[nodiscard]] std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpace(text[begin])) {
        ++begin;
    }
    while (end > begin && isSpace(text[end - 1])) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

class FlexParser {
  public:
    FlexParser(std::string text, std::string name)
    : m_text(std::move(text))
    , m_name(std::move(name)) {}

    LexSpec parse() {
        splitSections();
        addInitialCondition();
        parseDeclarations();
        parseRules();
        m_spec.userCode = m_text.substr(m_rule_start);
        return std::move(m_spec);
    }

  private:
    std::string m_text;
    std::string m_name;
    std::size_t m_pos = 0;
    std::size_t m_rule_start = 0;
    std::size_t m_decl_end = 0;
    std::size_t m_rules_begin = 0;
    std::size_t m_rules_end = 0;
    int m_line = 1;
    LexSpec m_spec;

    [[noreturn]] void fail(std::size_t line, const std::string& message) const { throw SpecError(m_name + ":" + std::to_string(line) + ": " + message); }

    [[nodiscard]] bool atEnd() const { return m_pos >= m_text.size(); }
    [[nodiscard]] char peek(std::size_t ahead = 0) const { return (m_pos + ahead < m_text.size()) ? m_text[m_pos + ahead] : '\0'; }

    void advance(std::size_t count = 1) {
        for (std::size_t i = 0; i < count && m_pos < m_text.size(); ++i) {
            if (m_text[m_pos] == '\n') {
                ++m_line;
            }
            ++m_pos;
        }
    }

    void skipInlineSpaces() {
        while (!atEnd() && isInlineSpace(peek())) {
            advance();
        }
    }

    void skipSpaces() {
        while (!atEnd() && isSpace(peek())) {
            advance();
        }
    }

    void skipLineComment() {
        advance(2); // "//"
        while (!atEnd() && peek() != '\n') {
            advance();
        }
    }

    void skipBlockComment(std::size_t start_line) {
        advance(2); // "/*"
        while (!atEnd()) {
            if (peek() == '*' && peek(1) == '/') {
                advance(2);
                return;
            }
            advance();
        }
        fail(start_line, "unterminated /* comment */");
    }

    void skipCommentsAndSpaces() {
        while (true) {
            skipSpaces();
            if (atEnd()) {
                return;
            }
            if (peek() == '/' && peek(1) == '*') {
                skipBlockComment(static_cast<std::size_t>(m_line));
                continue;
            }
            if (peek() == '/' && peek(1) == '/') {
                skipLineComment();
                continue;
            }
            return;
        }
    }

    void splitSections() {
        std::size_t first_mark = std::string::npos;
        std::size_t second_mark = std::string::npos;
        for (std::size_t i = 0; i < m_text.size(); ++i) {
            const bool line_start = (i == 0 || m_text[i - 1] == '\n');
            if (line_start && m_text[i] == '%' && i + 1 < m_text.size() && m_text[i + 1] == '%') {
                if (first_mark == std::string::npos) {
                    first_mark = i;
                } else {
                    second_mark = i;
                    break;
                }
            }
        }
        if (first_mark == std::string::npos) {
            fail(1, "missing '%%' section separator");
        }
        if (second_mark == std::string::npos) {
            fail(1, "missing second '%%' section separator");
        }
        m_decl_end = first_mark;
        m_rules_begin = first_mark + 2;
        while (m_rules_begin < m_text.size() && m_text[m_rules_begin] != '\n') {
            ++m_rules_begin; // хвост строки `%% ...`
        }
        if (m_rules_begin < m_text.size()) {
            ++m_rules_begin;
        }
        m_rules_end = second_mark;
        m_rule_start = second_mark + 2;
        while (m_rule_start < m_text.size() && m_text[m_rule_start] != '\n') {
            ++m_rule_start;
        }
        if (m_rule_start < m_text.size()) {
            ++m_rule_start;
        }
    }

    void addInitialCondition() {
        if (m_spec.conditionId("INITIAL") < 0) {
            m_spec.conditions.insert(m_spec.conditions.begin(), StartCondition{"INITIAL", false, 0});
            for (std::size_t i = 1; i < m_spec.conditions.size(); ++i) {
                m_spec.conditions[i].id = static_cast<int>(i);
            }
        }
    }

    void parseDeclarations() {
        std::istringstream stream(m_text.substr(0, m_decl_end));
        std::string line;
        int line_no = 0;
        std::string last_definition;
        bool in_prologue = false;
        bool in_block_comment = false;
        while (std::getline(stream, line)) {
            ++line_no;
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (in_prologue) {
                if (trim(line).rfind("%}", 0) == 0) {
                    in_prologue = false;
                } else {
                    // Пролог переносится ДОСЛОВНО: это C++-код описания, его нельзя переразбирать.
                    m_spec.prologueCode += line;
                    m_spec.prologueCode += '\n';
                }
                continue;
            }
            // Вне пролога блочные комментарии удаляются (состояние переносится через строки).
            std::string stripped;
            for (std::size_t i = 0; i < line.size(); ++i) {
                if (in_block_comment) {
                    if (line[i] == '*' && i + 1 < line.size() && line[i + 1] == '/') {
                        in_block_comment = false;
                        ++i;
                    }
                    continue;
                }
                if (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '*') {
                    in_block_comment = true;
                    ++i;
                    continue;
                }
                stripped.push_back(line[i]);
            }
            const std::string trimmed = trim(stripped);
            if (trimmed.empty()) {
                continue;
            }
            if (trimmed.rfind("%{", 0) == 0) {
                in_prologue = true;
                const std::string tail = trim(trimmed.substr(2));
                if (!tail.empty()) {
                    m_spec.prologueCode += tail;
                    m_spec.prologueCode += '\n';
                }
                continue;
            }
            if (trimmed.rfind("%option", 0) == 0) {
                m_spec.options.push_back(trim(trimmed.substr(7)));
                continue;
            }
            if (trimmed.rfind("%x", 0) == 0 || trimmed.rfind("%s", 0) == 0) {
                const bool exclusive = trimmed[1] == 'x';
                std::istringstream names(trimmed.substr(2));
                std::string name;
                while (names >> name) {
                    while (!name.empty() && name.back() == ',') {
                        name.pop_back();
                    }
                    if (name.empty()) {
                        continue;
                    }
                    if (name == "INITIAL") {
                        continue; // INITIAL объявлен неявно
                    }
                    if (m_spec.conditionId(name) >= 0) {
                        fail(static_cast<std::size_t>(line_no), "duplicate start condition '" + name + "'");
                    }
                    m_spec.conditions.push_back(StartCondition{name, exclusive, static_cast<int>(m_spec.conditions.size())});
                }
                continue;
            }
            const bool continuation = !line.empty() && isInlineSpace(line[0]);
            if (continuation && !last_definition.empty()) {
                m_spec.definitions[last_definition] += " " + trimmed;
                continue;
            }
            std::size_t name_end = 0;
            if (!isNameStart(trimmed[0])) {
                fail(static_cast<std::size_t>(line_no), "unrecognised declaration: " + trimmed);
            }
            while (name_end < trimmed.size() && isNameChar(trimmed[name_end])) {
                ++name_end;
            }
            const std::string name = trimmed.substr(0, name_end);
            const std::string body = trim(trimmed.substr(name_end));
            if (body.empty()) {
                fail(static_cast<std::size_t>(line_no), "definition '" + name + "' has no body");
            }
            if (m_spec.definitions.contains(name)) {
                fail(static_cast<std::size_t>(line_no), "duplicate definition '" + name + "'");
            }
            m_spec.definitions[name] = body;
            last_definition = name;
        }
        if (in_prologue) {
            fail(1, "unterminated %{ ... %} prologue");
        }
    }

    std::vector<std::string> readConditionList() {
        advance(); // '<'
        std::string content;
        while (!atEnd() && peek() != '>') {
            content.push_back(peek());
            advance();
        }
        if (atEnd()) {
            fail(static_cast<std::size_t>(m_line), "unterminated <start conditions>");
        }
        advance(); // '>'
        std::vector<std::string> names;
        std::istringstream stream(content);
        std::string name;
        while (std::getline(stream, name, ',')) {
            names.push_back(trim(name));
        }
        return names;
    }

    std::string readPattern() {
        std::string out;
        while (!atEnd()) {
            const char c = peek();
            if (isSpace(c)) {
                break;
            }
            if (c == '"') {
                out.push_back(c);
                advance();
                while (!atEnd()) {
                    const char q = peek();
                    out.push_back(q);
                    advance();
                    if (q == '\\' && !atEnd()) {
                        out.push_back(peek());
                        advance();
                        continue;
                    }
                    if (q == '"') {
                        break;
                    }
                }
                continue;
            }
            if (c == '[') {
                out.push_back(c);
                advance();
                while (!atEnd()) {
                    const char q = peek();
                    out.push_back(q);
                    advance();
                    if (q == '\\' && !atEnd()) {
                        out.push_back(peek());
                        advance();
                        continue;
                    }
                    if (q == ']') {
                        break;
                    }
                }
                continue;
            }
            if (c == '{') {
                out.push_back(c);
                advance();
                while (!atEnd() && peek() != '}') {
                    out.push_back(peek());
                    advance();
                }
                if (!atEnd()) {
                    out.push_back('}');
                    advance();
                }
                continue;
            }
            if (c == '\\') {
                out.push_back(c);
                advance();
                if (!atEnd()) {
                    out.push_back(peek());
                    advance();
                }
                continue;
            }
            out.push_back(c);
            advance();
        }
        return out;
    }

    std::string readAction() {
        const auto action_line = static_cast<std::size_t>(m_line);
        if (peek() == '{') {
            advance();
            const std::size_t content_start = m_pos;
            int depth = 1;
            while (!atEnd()) {
                const char c = peek();
                if (c == '"' || c == '\'') {
                    const char quote_char = c;
                    advance();
                    while (!atEnd()) {
                        const char q = peek();
                        if (q == '\\' && m_pos + 1 < m_text.size()) {
                            advance(2);
                            continue;
                        }
                        advance();
                        if (q == quote_char) {
                            break;
                        }
                    }
                    continue;
                }
                if (c == '/' && peek(1) == '/') {
                    skipLineComment();
                    continue;
                }
                if (c == '/' && peek(1) == '*') {
                    skipBlockComment(action_line);
                    continue;
                }
                if (c == '{') {
                    ++depth;
                    advance();
                    continue;
                }
                if (c == '}') {
                    --depth;
                    if (depth == 0) {
                        const std::string action = m_text.substr(content_start, m_pos - content_start);
                        advance();
                        return action;
                    }
                    advance();
                    continue;
                }
                advance();
            }
            fail(action_line, "unterminated action block");
        }
        // Действие-оператор без скобок: flex берёт всё до конца строки (может быть несколько
        // операторов через ';').
        std::string action;
        while (!atEnd() && peek() != '\n') {
            action.push_back(peek());
            advance();
        }
        if (trim(action).empty()) {
            fail(action_line, "action must be a { ... } block or a statement");
        }
        return action;
    }

    int tokenRegId(const std::string& name) {
        for (std::size_t i = 0; i < m_spec.tokenRegisters.size(); ++i) {
            if (m_spec.tokenRegisters[i] == name) {
                return static_cast<int>(i);
            }
        }
        m_spec.tokenRegisters.push_back(name);
        return static_cast<int>(m_spec.tokenRegisters.size()) - 1;
    }

    [[nodiscard]] bool isTokenRegister(const std::string& name) const {
        for (const auto& reg : m_spec.tokenRegisters) {
            if (reg == name) {
                return true;
            }
        }
        return false;
    }

    int tokenIdFor(const std::string& name) {
        for (std::size_t i = 0; i < m_spec.tokenNames.size(); ++i) {
            if (m_spec.tokenNames[i] == name) {
                return static_cast<int>(i);
            }
        }
        m_spec.tokenNames.push_back(name);
        return static_cast<int>(m_spec.tokenNames.size()) - 1;
    }

    [[nodiscard]] int stateIdOrFail(const std::string& name) {
        const int id = m_spec.conditionId(name);
        if (id < 0) {
            fail(static_cast<std::size_t>(m_line), "unknown start condition '" + name + "'");
        }
        return id;
    }

    [[nodiscard]] static std::string macroArg(const std::string& action, const std::string& macro, int index) {
        const std::string needle = macro + "(";
        const std::size_t at = action.find(needle);
        if (at == std::string::npos) {
            return {};
        }
        int depth = 1;
        int arg = 0;
        std::string current;
        for (std::size_t cursor = at + needle.size(); cursor < action.size(); ++cursor) {
            const char c = action[cursor];
            if (c == '(') {
                ++depth;
            } else if (c == ')') {
                --depth;
                if (depth == 0) {
                    return arg == index ? trim(current) : std::string{};
                }
            } else if (c == ',' && depth == 1) {
                if (arg == index) {
                    return trim(current);
                }
                ++arg;
                current.clear();
                continue;
            }
            current.push_back(c);
        }
        return {};
    }

    [[nodiscard]] static std::string leadingIdent(std::string_view text) {
        std::size_t i = 0;
        while (i < text.size() && isSpace(text[i])) {
            ++i;
        }
        const std::size_t begin = i;
        while (i < text.size() && isNameChar(text[i])) {
            ++i;
        }
        return std::string(text.substr(begin, i - begin));
    }

    void classifyAction(Rule& rule) {
        const std::string& action = rule.actionText;
        const auto has = [&action](std::string_view needle) { return action.find(needle) != std::string::npos; };

        // 1) Структурная операция над start-состоянием (независима от выдачи токена).
        if (has("yy_push_state")) {
            const std::size_t at = action.find("state_");
            if (at != std::string::npos) {
                std::size_t end = at;
                while (end < action.size() && isNameChar(action[end])) {
                    ++end;
                }
                rule.stateOp = StateOp::Push;
                rule.stateArg = stateIdOrFail(action.substr(at, end - at));
            }
        } else if (has("yy_pop_state")) {
            rule.stateOp = StateOp::Pop;
        } else if (has("BEGIN")) {
            const std::size_t at = action.find("BEGIN");
            const std::size_t open = action.find('(', at);
            if (open != std::string::npos && open + 1 < action.size()) {
                std::size_t begin = open + 1;
                while (begin < action.size() && isInlineSpace(action[begin])) {
                    ++begin;
                }
                std::size_t end = begin;
                while (end < action.size() && isNameChar(action[end])) {
                    ++end;
                }
                rule.stateOp = StateOp::Begin;
                rule.stateArg = stateIdOrFail(action.substr(begin, end - begin));
            }
        }

        // 2) Вид результата действия.
        if (has("yyterminate")) {
            rule.kind = ActionKind::Terminate;
            return;
        }
        for (const auto& [macro, arg_index] :
             std::array<std::pair<const char*, int>, 4>{{{"YY_TOKEN_SRC_AS", 1}, {"YY_TOKEN_AS", 1}, {"YY_TOKEN_SRC", 0}, {"YY_TOKEN", 0}}}) {
            const std::string token = leadingIdent(macroArg(action, macro, arg_index));
            if (!token.empty()) {
                rule.kind = ActionKind::Token;
                rule.tokenId = tokenIdFor(token);
                return;
            }
        }
        // `return token::X` — единственный возвращаемый токен (несколько разных — не статически
        // разрешимо, остаётся UserAction).
        std::set<std::string> returned;
        std::size_t pos = 0;
        const std::string needle = "return token::";
        while ((pos = action.find(needle, pos)) != std::string::npos) {
            pos += needle.size();
            const std::string name = leadingIdent(std::string_view(action).substr(pos));
            if (!name.empty()) {
                returned.insert(name);
            }
        }
        if (returned.size() == 1) {
            rule.kind = ActionKind::Token;
            rule.tokenId = tokenIdFor(*returned.begin());
            return;
        }
        // Регистр токена: `var = token::X;` (присваивание в открывающем правиле).
        if (const std::size_t eq = action.find("= token::"); eq != std::string::npos) {
            std::size_t name_end = eq;
            while (name_end > 0 && isSpace(action[name_end - 1])) {
                --name_end;
            }
            std::size_t name_begin = name_end;
            while (name_begin > 0 && isNameChar(action[name_begin - 1])) {
                --name_begin;
            }
            const std::string reg_name = action.substr(name_begin, name_end - name_begin);
            const std::string token = leadingIdent(std::string_view(action).substr(eq + std::string("= token::").size()));
            if (!reg_name.empty() && !token.empty()) {
                rule.setReg = tokenRegId(reg_name);
                rule.setToken = tokenIdFor(token);
            }
        }
        // Выдача токена из регистра: `return var;` (закрывающее правило).
        if (const std::size_t ret = action.find("return "); ret != std::string::npos) {
            const std::string var_name = leadingIdent(std::string_view(action).substr(ret + std::string("return ").size()));
            if (!var_name.empty() && var_name != "token" && isTokenRegister(var_name)) {
                rule.kind = ActionKind::Token;
                rule.emitReg = tokenRegId(var_name);
                return;
            }
        }
        // Чисто структурное действие (push/pop/BEGIN) токена не выдаёт: flex продолжает
        // сканирование (аналог — Skip).
        if (rule.stateOp != StateOp::None) {
            rule.kind = ActionKind::Skip;
            return;
        }
        const std::string trimmed = trim(action);
        if (trimmed.empty() || trimmed.rfind("/*", 0) == 0) {
            rule.kind = ActionKind::Skip;
            return;
        }
        rule.kind = ActionKind::UserAction;
    }

    void parseRules() {
        m_pos = m_rules_begin;
        m_line = 1;
        for (std::size_t i = 0; i < m_rules_begin; ++i) {
            if (m_text[i] == '\n') {
                ++m_line;
            }
        }
        std::vector<int> blockStates;
        while (m_pos < m_rules_end) {
            skipCommentsAndSpaces();
            if (m_pos >= m_rules_end) {
                break;
            }
            if (peek() == '}') {
                if (blockStates.empty()) {
                    fail(static_cast<std::size_t>(m_line), "unexpected '}' outside a <state>{ ... } block");
                }
                blockStates.clear();
                advance();
                continue;
            }
            if (peek() == '<' && peek(1) == '<') {
                const std::string marker = "<<EOF>>";
                for (std::size_t i = 0; i < marker.size(); ++i) {
                    if (peek() != marker[i]) {
                        fail(static_cast<std::size_t>(m_line), "malformed <<EOF>> rule");
                    }
                    advance();
                }
                skipInlineSpaces();
                EofRule eof;
                eof.startStates = blockStates;
                eof.actionText = trim(readAction());
                eof.kind = eof.actionText.find("yyterminate") != std::string::npos ? ActionKind::Terminate : ActionKind::UserAction;
                m_spec.eofRules.push_back(std::move(eof));
                continue;
            }
            std::vector<int> states;
            if (peek() == '<') {
                const std::vector<std::string> names = readConditionList();
                bool any_state = false;
                for (const auto& name : names) {
                    if (name == "*") {
                        any_state = true;
                        continue;
                    }
                    states.push_back(stateIdOrFail(name));
                }
                if (any_state) {
                    states.clear();
                    for (const auto& condition : m_spec.conditions) {
                        states.push_back(condition.id);
                    }
                }
                skipInlineSpaces();
                if (peek() == '{') {
                    advance();
                    for (const int id : states) {
                        blockStates.push_back(id);
                    }
                    continue;
                }
            } else {
                states = blockStates;
            }
            if (states.empty()) {
                states.push_back(m_spec.conditionId("INITIAL"));
                for (const auto& condition : m_spec.conditions) {
                    if (!condition.exclusive && condition.name != "INITIAL") {
                        states.push_back(condition.id);
                    }
                }
            }
            skipInlineSpaces();
            if (atEnd() || m_pos >= m_rules_end || peek() == '\n') {
                fail(static_cast<std::size_t>(m_line), "rule without pattern");
            }
            Rule rule;
            rule.id = static_cast<int>(m_spec.rules.size());
            rule.patternText = readPattern();
            if (rule.patternText.empty()) {
                fail(static_cast<std::size_t>(m_line), "empty rule pattern");
            }
            skipInlineSpaces();
            if (atEnd() || m_pos >= m_rules_end || peek() == '\n') {
                fail(static_cast<std::size_t>(m_line), "rule '" + rule.patternText + "' has no action");
            }
            // Действие может быть пустым: комментарий или `;` (flex: «skip»).
            if (peek() == '/' && peek(1) == '*') {
                skipBlockComment(static_cast<std::size_t>(m_line));
                skipInlineSpaces();
                if (peek() == ';') {
                    advance();
                }
                rule.actionText.clear();
                rule.kind = ActionKind::Skip;
            } else if (peek() == '/' && peek(1) == '/') {
                skipLineComment();
                rule.actionText.clear();
                rule.kind = ActionKind::Skip;
            } else if (peek() == ';') {
                advance();
                rule.actionText.clear();
                rule.kind = ActionKind::Skip;
            } else {
                if (peek() == '|') {
                    fail(static_cast<std::size_t>(m_line), "shared action '|' is not supported");
                }
                rule.actionText = trim(readAction());
                classifyAction(rule);
            }
            rule.startStates = states;
            m_spec.rules.push_back(std::move(rule));
        }
        if (!blockStates.empty()) {
            fail(static_cast<std::size_t>(m_line), "unterminated <state>{ ... } block");
        }
    }
};

} // namespace

int LexSpec::conditionId(const std::string& name) const {
    for (const auto& condition : conditions) {
        if (condition.name == name) {
            return condition.id;
        }
    }
    return -1;
}

bool LexSpec::hasOption(const std::string& name) const {
    for (const auto& option : options) {
        std::size_t end = 0;
        while (end < option.size() && isNameChar(option[end])) {
            ++end;
        }
        if (option.substr(0, end) == name) {
            return true;
        }
    }
    return false;
}

LexSpec parseFlexText(std::string_view text, std::string_view source_name) {
    FlexParser parser{std::string(text), std::string(source_name)};
    return parser.parse();
}

LexSpec parseFlexFile(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw SpecError(path + ": cannot open description");
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return parseFlexText(buffer.str(), path);
}

} // namespace lexgen