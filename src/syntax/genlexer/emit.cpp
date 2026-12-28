// Эмиссия кода на TrustLang: автомат + драйвер сканирования (аналог yylex-цикла flex).
#include "syntax/genlexer/emit.hpp"

#include <sstream>

namespace lexgen {
namespace {

constexpr std::size_t kChunk = 16;

[[nodiscard]] int kindCode(ActionKind kind) {
    switch (kind) {
    case ActionKind::Skip:
        return 0;
    case ActionKind::Token:
        return 1;
    case ActionKind::UserAction:
        return 2;
    case ActionKind::Terminate:
        return 3;
    }
    return 2;
}

[[nodiscard]] int stateOpCode(StateOp op) {
    switch (op) {
    case StateOp::None:
        return 0;
    case StateOp::Push:
        return 1;
    case StateOp::Pop:
        return 2;
    case StateOp::Begin:
        return 3;
    }
    return 0;
}

void emitIntArray(std::ostringstream& out, std::string_view name, const std::vector<int>& values) {
    out << name << ":Array := [";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i % kChunk == 0) {
            out << "\n    ";
        }
        out << values[i] << ", ";
    }
    out << "\n];\n";
}

void emitStrArray(std::ostringstream& out, std::string_view name, const std::vector<std::string>& values) {
    out << name << ":Array := [";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i % kChunk == 0) {
            out << "\n    ";
        }
        out << '"';
        for (const char c : values[i]) {
            if (c == '"' || c == '\\') {
                out << '\\';
            }
            out << c;
        }
        out << "\", ";
    }
    out << "\n];\n";
}

} // namespace

std::string emitTrustLang(const LexSpec& spec, const Dfa& dfa) {
    std::ostringstream out;
    out << "#!/usr/bin/env -S trustc --run\n";
    out << "# Автогенерация: DFA-лексер по описанию лексики в формате flex (.l).\n";
    out << "# Запуск: ./<lexer> <input.src>; вывод — по строке '<текст>\\t<TOKEN>' на лексему.\n";
    out << "\\\\std();\n";
    out << "@[include(\"@trust/io.hpp\")@]\n";
    out << "lexReadFile(path: @[reftype(\"ref\")@] std::string^): std::string := %trust::readFile ...;\n\n";

    out << "# -- Таблицы автомата (единственное хранимое представление) --\n";
    out << "kAlphabet:Int32 := " << kAlphabetSize << ";\n";
    out << "kStateCount:Int32 := " << dfa.stateCount << ";\n";
    emitIntArray(out, "classOf", dfa.classOf);
    emitIntArray(out, "edgeOff", dfa.edgeOff);
    emitIntArray(out, "edgeLo", dfa.edgeLo);
    emitIntArray(out, "edgeHi", dfa.edgeHi);
    emitIntArray(out, "edgeTo", dfa.edgeTo);
    emitIntArray(out, "accept", dfa.accept);
    emitIntArray(out, "startCond", dfa.startByCondition);

    std::vector<int> ruleKind(spec.rules.size());
    std::vector<int> ruleStateOp(spec.rules.size());
    std::vector<int> ruleToken(spec.rules.size(), -1);
    std::vector<int> ruleState(spec.rules.size(), -1);
    for (std::size_t i = 0; i < spec.rules.size(); ++i) {
        ruleKind[i] = kindCode(spec.rules[i].kind);
        ruleStateOp[i] = stateOpCode(spec.rules[i].stateOp);
        ruleToken[i] = spec.rules[i].tokenId;
        ruleState[i] = spec.rules[i].stateArg;
    }
    std::vector<int> ruleSetReg(spec.rules.size(), -1);
    std::vector<int> ruleSetToken(spec.rules.size(), -1);
    std::vector<int> ruleEmitReg(spec.rules.size(), -1);
    for (std::size_t i = 0; i < spec.rules.size(); ++i) {
        ruleSetReg[i] = spec.rules[i].setReg;
        ruleSetToken[i] = spec.rules[i].setToken;
        ruleEmitReg[i] = spec.rules[i].emitReg;
    }
    emitIntArray(out, "ruleKind", ruleKind);
    emitIntArray(out, "ruleStateOp", ruleStateOp);
    emitIntArray(out, "ruleToken", ruleToken);
    emitIntArray(out, "ruleState", ruleState);
    emitIntArray(out, "ruleSetReg", ruleSetReg);
    emitIntArray(out, "ruleSetToken", ruleSetToken);
    emitIntArray(out, "ruleEmitReg", ruleEmitReg);
    emitStrArray(out, "tokenNames", spec.tokenNames);

    out << R"(
# -- Печать лексемы (аналог yytext): посимвольно, без копирования строки --
printSlice(text:std::string, from:Int32, to:Int32):Int32 := {
    $j:Int32 := from;
    while (j < to) {
        @print("{}", text[j]);
        $j = j + 1;
    };
    return 0;
};

# -- Переход автомата: state × byte -> state | -1 (классы + диапазоны) --
nextState(state:Int32, byte:Int32):Int32 := {
    $cls:Int32 := classOf[byte];
    $result:Int32 := -1;
    $i:Int32 := edgeOff[state];
    $end:Int32 := edgeOff[state + 1];
    while (i < end) {
        if (cls >= edgeLo[i] && cls <= edgeHi[i]) {
            $result = edgeTo[i];
            $i = end;
        } else {
            $i = i + 1;
        };
    };
    return result;
};

# -- Следующее правило: longest match в состоянии cond начиная с pos --
scanNext(text:std::string, pos:Int32, cond:Int32):Tuple(rule:Int32, len:Int32) := {
    $state:Int32 := startCond[cond];
    $i:Int32 := pos;
    $bestRule:Int32 := -1;
    $bestLen:Int32 := 0;
    $n:Int32 := text.size();
    $alive:Int32 := 1;
    $acc:Int32 := -1;
    while (i < n && alive == 1) {
        $code:Int32 := :Int32(text[i]) .&. 255;
        $next:Int32 := nextState(state, code);
        if (next < 0) {
            $alive = 0;
        } else {
            $state = next;
            $i = i + 1;
            $acc = accept[state];
            if (acc >= 0) {
                $bestRule = acc;
                $bestLen = i - pos;
            };
        };
    };
    return (bestRule, bestLen,):Tuple;
};

# -- Драйвер (аналог yylex): позиция, start-состояние, стек, EOF, действия --
lex(text:std::string):Int32 := {
    $pos:Int32 := 0;
    $cond:Int32 := 0;
    $depth:Int32 := 0;
    $stack:Array := [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,];
    $regs:Array := [__LEXGEN_REGS__];
    $n:Int32 := text.size();
    $running:Int32 := 1;
    while (running == 1) {
        $r := scanNext(text, pos, cond);
        if (r.rule < 0) {
            if (pos >= n) {
                $running = 0;
            } else {
                @print("ERROR pos={} cond={}\n", pos, cond);
                $running = 0;
            };
        } else {
            $kind:Int32 := ruleKind[r.rule];
            $op:Int32 := ruleStateOp[r.rule];
            $sr:Int32 := ruleSetReg[r.rule];
            if (sr >= 0) {
                $regs[sr] = ruleSetToken[r.rule];
            };
            if (op == 1) {
                $stack[depth] = cond;
                $depth = depth + 1;
                $cond = ruleState[r.rule];
            } elif (op == 2) {
                $depth = depth - 1;
                $cond = stack[depth];
            } elif (op == 3) {
                $cond = ruleState[r.rule];
            };
            if (kind == 0) {
                $pos = pos + r.len;
            } elif (kind == 3) {
                $running = 0;
            } elif (kind == 2) {
                printSlice(text, pos, pos + r.len);
                @print("\t?\n");
                $pos = pos + r.len;
            } else {
                $tokId:Int32 := ruleToken[r.rule];
                $er:Int32 := ruleEmitReg[r.rule];
                if (er >= 0) {
                    $tokId = regs[er];
                };
                printSlice(text, pos, pos + r.len);
                if (tokId >= 0) {
                    @print("\t{}\n", tokenNames[tokId]);
                } else {
                    @print("\t?\n");
                };
                $pos = pos + r.len;
            };
        };
    };
    return 0;
};
)";

    out << "\n@main(argv^:Dict, args^:Dict): Int32 := {\n";
    out << "    if (argv.size() == 0) {\n";
    out << "        @eprint(\"usage: lexer <input.src>\\n\");\n";
    out << "        return 2;\n";
    out << "    };\n";
    out << "    $path:std::string := :std::string(argv[0]);\n";
    out << "    $text:std::string := lexReadFile(path);\n";
    out << "    lex(text);\n";
    out << "    return 0;\n};\n";

    std::string result = out.str();
    const std::size_t reg_count = spec.tokenRegisters.empty() ? 1 : spec.tokenRegisters.size();
    std::string regs;
    for (std::size_t i = 0; i < reg_count; ++i) {
        regs += "-1, ";
    }
    const std::string placeholder = "__LEXGEN_REGS__";
    const std::size_t at = result.find(placeholder);
    if (at != std::string::npos) {
        result.replace(at, placeholder.size(), regs);
    }
    return result;
}

std::string dumpDfa(const LexSpec& spec, const Dfa& dfa) {
    std::ostringstream out;
    out << "states: " << dfa.stateCount << '\n';
    out << "classes: " << dfa.classCount << '\n';
    out << "edges: " << dfa.edgeLo.size() << '\n';
    out << "rules: " << spec.rules.size() << '\n';
    out << "conditions: " << spec.conditions.size() << '\n';
    for (const auto& condition : spec.conditions) {
        out << "  cond " << condition.id << " " << condition.name << " start=" << dfa.startByCondition[static_cast<std::size_t>(condition.id)] << '\n';
    }
    for (int state = 0; state < dfa.stateCount; ++state) {
        out << "state " << state << " accept=" << dfa.accept[static_cast<std::size_t>(state)] << '\n';
        for (int cls = 0; cls < dfa.classCount; ++cls) {
            int byte = 0;
            while (byte < kAlphabetSize && dfa.classOf[static_cast<std::size_t>(byte)] != cls) {
                ++byte;
            }
            if (byte == kAlphabetSize) {
                continue;
            }
            const int next = transitionOf(dfa, state, byte);
            if (next >= 0) {
                out << "  cls " << cls << " -> " << next << '\n';
            }
        }
    }
    return out.str();
}

} // namespace lexgen