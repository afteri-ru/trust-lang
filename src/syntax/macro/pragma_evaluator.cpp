#include "syntax/macro/pragma_evaluator.hpp"
#include "syntax/util/diag.hpp"

#include "syntax/predef_macro.hpp"
#include "syntax/parser.h"
#include "syntax/term/term.h"

#include "syntax/check_area.hpp"
#include "syntax/macro/macro_split.hpp"
#include "syntax/parser_services.hpp"
#include "diag/severity.hpp"
#include "utils/utils.hpp"

#include "syntax/util/warning_push.h"
#include "parser.yy.h"
#include "syntax/util/warning_pop.h"

#include <algorithm>
#include <utility>

namespace trust {
namespace syntax {

namespace {

/// Снятие обрамляющих кавычек у аргумента-строки ("area"/'area').
std::string stripQuotes(std::string_view t) {
    if (t.size() >= 2 && t.front() == t.back() && (t.front() == '"' || t.front() == '\'')) {
        return std::string(t.substr(1, t.size() - 2));
    }
    return std::string(t);
}

/// Разбор сырых токенов буфера [begin, close) на аргументы по ',' (строковые аргументы приходят
/// единым токеном, поэтому ',' внутри строки не режет). Кавычки снимаются.
std::vector<std::string> splitRawArgs(const SequenceType& buf, size_t begin, size_t close) {
    std::vector<std::string> args;
    for (const auto& group : splitTopLevel(buf, begin, close, TermID::COMMA)) {
        std::string text;
        for (const auto& term : group) {
            text += std::string(term->getText());
        }
        args.push_back(stripQuotes(text));
    }
    return args;
}

} // namespace

PragmaEvaluator::PragmaEvaluator(trust::ParserServices ctx, syntax::PredefMacroResolver& predef)
: m_ctx(ctx)
, m_predef(predef) {
}

PragmaEvaluator::BuiltinCall PragmaEvaluator::parseBuiltinCall(const SequenceType& buf, std::initializer_list<std::string_view> names) const {
    BuiltinCall call;
    if (buf.empty()) {
        return call;
    }
    const std::string_view name = buf[0]->getText();
    if (std::find(names.begin(), names.end(), name) == names.end()) {
        return call;
    }
    // Уже материализованный маркер (m_id = MACRO_CONTEXT) повторно не захватываем: после вставки
    // он сам оказывается во главе буфера, и разбор зациклился бы.
    if (buf[0]->m_id == TermID::MACRO_CONTEXT) {
        return call;
    }
    call.recognized = true;
    call.name = name;
    call.nameRange = buf[0]->m_mapperRange;
    if (buf.size() < 2 || buf[1]->getTermID() != TermID::LPAREN) {
        return call;
    }
    try {
        call.close = Parser::SkipBrackets(buf, 1); // токены от '(' до ')' включительно; buf[close] = ')'
    } catch (const ParserError&) {
        call.unbalanced = true;
        return call;
    }
    if (call.close >= buf.size() || buf[call.close]->getTermID() != TermID::RPAREN) {
        return call;
    }
    call.ok = true;
    call.callRange = MapperRange(buf[1]->m_mapperRange.begin, buf[call.close]->m_mapperRange.end);
    return call;
}

bool PragmaEvaluator::evalOptionTrueFalseRaw(SequenceType& macroBuf) {
    SequenceType& buf = macroBuf;
    const auto call = parseBuiltinCall(buf, {pragmaMacroName(PragmaMacroId::OptionTrue), pragmaMacroName(PragmaMacroId::OptionFalse)});
    if (!call.recognized) {
        return false; // обрабатываем только TRUE/FALSE; остальные - через ParseTerm/pragmaEval
    }
    const std::string ptext(call.name);
    // Доки сидируются здесь (реальный обработчик TRUE/FALSE), а не только в fallback-ветке
    // pragmaEval - иначе при успешном «сыром» разборе ветка pragmaEval не достигается.
    m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionTrue), pragmaMacroDesc(PragmaMacroId::OptionTrue));
    m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionFalse), pragmaMacroDesc(PragmaMacroId::OptionFalse));
    m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionIIf), pragmaMacroDesc(PragmaMacroId::OptionIIf));
    // Форма обязана содержать имя флага: `@_OPTION_*( <flag> [, <lex>...] )`.
    if (!call.ok || call.close < 3) {
        return false; // не распознан «сырой» синтаксис - обработка через ParseTerm/pragmaEval
    }
    const trust::MapperRange prange = call.nameRange;
    std::string flag(buf[2]->getText());
    const size_t skip = call.close;

    size_t content_begin = 3;
    if (content_begin < skip && buf[content_begin]->getText() == ",") {
        content_begin++; // съём ведущей запятой формы "@flag", <lex>)
    }

    // «Сырое» содержимое между именем флага и закрывающей скобкой. Каждому токену
    // присваивается range сайта вызова прагмы (prange) - как при раскрытии остальных
    // макросов/прагм (t->m_mapperRange = term->m_mapperRange). Это нужно, чтобы
    // преdef-макросы и управляющие конструкции (напр. FOLLOW) внутри содержимого имели
    // единый call-site range (иначе маппер падает, а локация «запекается» к dsl.src).
    SequenceType content;
    for (size_t i = content_begin; i < skip; i++) {
        TermPtr t = buf[i];
        if (!t) {
            continue;
        }
        if (t->getTermID() == TermID::RAW_SEQUENCE) {
            SequenceType expanded = expandRawSequence(t, prange);
            content.insert(content.end(), expanded.begin(), expanded.end());
        } else {
            t->m_mapperRange = prange;
            content.push_back(t);
        }
    }

    // Стереть саму прагму @_OPTION_*(...) из буфера.
    buf.erase(buf.begin(), buf.begin() + skip + 1);

    if (flag.empty()) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagName, prange, ptext);
    }
    if (!m_ctx.opts().isFlagByName(flag)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagUnknown, prange, flag, ptext);
    }

    const bool enabled = m_ctx.opts().isEnabledByName(flag);
    const bool fire = (ptext == "@_OPTION_TRUE_") ? enabled : !enabled;

    if (fire) {
        buf.insert(buf.begin(), content.begin(), content.end());
    }
    return true;
}

bool PragmaEvaluator::evalOptionSwitchRaw(SequenceType& macroBuf) {
    SequenceType& buf = macroBuf;
    const auto call = parseBuiltinCall(buf, {pragmaMacroName(PragmaMacroId::OptionSwitch)});
    if (!call.recognized) {
        return false; // обрабатываем только SWITCH; остальные - через ParseTerm/pragmaEval
    }
    m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionSwitch), pragmaMacroDesc(PragmaMacroId::OptionSwitch));
    const MapperRange prange = call.nameRange;
    if (!call.ok || call.close < 3) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchArgs, prange);
        buf.erase(buf.begin()); // потребляем имя, чтобы не зациклиться
        return true;
    }
    // Аргументы между '(' (buf[1]) и ')' (buf[close]): группы по запятым верхнего уровня.
    std::vector<SequenceType> groups;
    SequenceType cur;
    int depth = 0;
    for (size_t i = 2; i < call.close; ++i) {
        TermPtr t = buf[i];
        if (!t) {
            continue;
        }
        const TermID id = t->getTermID();
        if (id == TermID::LPAREN) {
            ++depth;
        } else if (id == TermID::RPAREN && depth > 0) {
            --depth;
        }
        if (depth == 0 && id == TermID::COMMA) {
            groups.push_back(std::move(cur));
            cur.clear();
            continue;
        }
        cur.push_back(t);
    }
    groups.push_back(std::move(cur));

    // Селектор + пары <label>, <branch>: groups.size() = 1 + 2k, k >= 1.
    if (groups.size() < 3 || groups.size() % 2 == 0 || groups.front().size() != 1) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchArgs, prange);
        buf.erase(buf.begin(), buf.begin() + call.close + 1);
        return true;
    }
    TermPtr selector = groups.front().front();
    m_predef.expandPredefMacro(selector);
    const std::string sel(selector->getText());

    SequenceType defaultBranch;
    SequenceType matched;
    bool hasDefault = false;
    bool hasMatched = false;
    std::vector<std::string> labels;
    for (size_t g = 1; g + 1 < groups.size(); g += 2) {
        const SequenceType& lbl = groups[g];
        const SequenceType& br = groups[g + 1];
        if (lbl.size() != 1 || br.empty()) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchArgs, prange);
            buf.erase(buf.begin(), buf.begin() + call.close + 1);
            return true;
        }
        TermPtr label = lbl.front();
        if (label->getTermID() == TermID::NONE || label->getText() == "_") {
            if (hasDefault) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchLabel, prange, "_");
                buf.erase(buf.begin(), buf.begin() + call.close + 1);
                return true;
            }
            hasDefault = true;
            defaultBranch = br;
            continue;
        }
        const std::string name(label->getText());
        for (const auto& prev : labels) {
            if (prev == name) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchLabel, prange, name);
                buf.erase(buf.begin(), buf.begin() + call.close + 1);
                return true;
            }
        }
        labels.push_back(name);
        if (!hasMatched && name == sel) {
            hasMatched = true;
            matched = br;
        }
    }
    if (!hasMatched && !hasDefault) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaSwitchNoMatch, prange, sel);
        buf.erase(buf.begin(), buf.begin() + call.close + 1);
        return true;
    }

    // Стереть сам вызов и вставить выбранную ветку (с ре-лексировкой ``...``).
    buf.erase(buf.begin(), buf.begin() + call.close + 1);
    const SequenceType& chosen = hasMatched ? matched : defaultBranch;
    SequenceType materialized;
    for (const auto& t : chosen) {
        if (!t) {
            continue;
        }
        if (t->getTermID() == TermID::RAW_SEQUENCE) {
            SequenceType expanded = expandRawSequence(t, prange);
            materialized.insert(materialized.end(), expanded.begin(), expanded.end());
        } else {
            t->m_mapperRange = prange;
            materialized.push_back(t);
        }
    }
    buf.insert(buf.begin(), materialized.begin(), materialized.end());
    return true;
}

bool PragmaEvaluator::evalOptionIIfRaw(SequenceType& macroBuf) {
    SequenceType& buf = macroBuf;
    const auto call = parseBuiltinCall(buf, {pragmaMacroName(PragmaMacroId::OptionIIf)});
    if (!call.recognized || !call.ok || call.close < 2) {
        return false; // нет валидной call-формы - штатный путь сообщит об ошибке
    }
    // Группы между '(' (buf[1]) и ')' (buf[close]) по запятым верхнего уровня.
    std::vector<SequenceType> groups;
    SequenceType cur;
    int depth = 0;
    for (size_t i = 2; i < call.close; ++i) {
        TermPtr t = buf[i];
        if (!t) {
            continue;
        }
        const TermID id = t->getTermID();
        if (id == TermID::LPAREN) {
            ++depth;
        } else if (id == TermID::RPAREN && depth > 0) {
            --depth;
        }
        if (depth == 0 && id == TermID::COMMA) {
            groups.push_back(std::move(cur));
            cur.clear();
            continue;
        }
        cur.push_back(t);
    }
    groups.push_back(std::move(cur));
    if (groups.size() != 3 || groups.front().size() != 1) {
        return false; // форма не <flag>, <true>, <false> - штатный путь
    }
    const auto hasRaw = [](const SequenceType& g) {
        for (const auto& t : g) {
            if (t && t->getTermID() == TermID::RAW_SEQUENCE) {
                return true;
            }
        }
        return false;
    };
    if (!hasRaw(groups[1]) && !hasRaw(groups[2])) {
        return false; // штатный (без ``...``) случай - без изменений
    }
    // Дальше обрабатываем сами (ветки ``...`` грамматика не знает).
    m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionIIf), pragmaMacroDesc(PragmaMacroId::OptionIIf));
    const MapperRange prange = call.nameRange;
    const std::string flag(groups.front().front()->getText());
    const std::string ptext(pragmaMacroName(PragmaMacroId::OptionIIf));
    buf.erase(buf.begin(), buf.begin() + call.close + 1);
    if (!m_ctx.opts().isFlagByName(flag)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagUnknown, prange, flag, ptext);
        return true;
    }
    const bool enabled = m_ctx.opts().isEnabledByName(flag);
    const SequenceType& chosen = enabled ? groups[1] : groups[2];
    SequenceType materialized;
    for (const auto& t : chosen) {
        if (!t) {
            continue;
        }
        if (t->getTermID() == TermID::RAW_SEQUENCE) {
            SequenceType expanded = expandRawSequence(t, prange);
            materialized.insert(materialized.end(), expanded.begin(), expanded.end());
        } else {
            t->m_mapperRange = prange;
            materialized.push_back(t);
        }
    }
    buf.insert(buf.begin(), materialized.begin(), materialized.end());
    return true;
}

bool PragmaEvaluator::evalCheckArea(SequenceType& buf) {
    const auto call = parseBuiltinCall(buf, {contextMacroName(ContextMacroId::CheckArea)});
    if (!call.recognized) {
        return false;
    }
    // Док контекст-макроса сидируется из x-macro-реестра (единый источник описаний).
    m_ctx.addMacroDoc(contextMacroName(ContextMacroId::CheckArea), contextMacroDesc(ContextMacroId::CheckArea));

    const MapperRange prange = call.nameRange;
    // Аргумент обязан быть обрамлён скобками: @_CHECK_AREA_( <area> [, <behavior>] [, <attr>...] ).
    if (!call.ok) {
        if (call.unbalanced) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::CheckArea, prange);
        } else {
            m_ctx.diag().reportError(trust::syntax::ErrorId::CheckAreaArgs, prange);
        }
        buf.erase(buf.begin()); // съедаем имя, чтобы не сыпать вторичных ошибок грамматики
        return true;
    }
    const size_t close = call.close;

    // Диапазон всего вызова (для корректной локации маркера в диагностике семантики).
    const MapperRange callRange = call.callRange;

    // Разбор аргументов из сырых токенов между '(' и ')' (разделитель - ',').
    std::vector<std::string> args = splitRawArgs(buf, 2, close);

    // Стереть сам вызов @_CHECK_AREA_(...) (токены 0..close включительно).
    buf.erase(buf.begin(), buf.begin() + close + 1);

    // Валидация области (1-й аргумент) и поведения (2-й, если задан). Ошибки строгие.
    if (args.empty() || args[0].empty()) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::CheckAreaMissing, prange);
        return true;
    }
    if (!areaKindFromString(args[0]).has_value()) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::CheckAreaUnknown, prange, args[0]);
        return true;
    }
    if (args.size() >= 2) {
        const std::string& b = args[1];
        if (b != "default" && b != "ignore" && b != "warning" && b != "error") {
            m_ctx.diag().reportError(trust::syntax::ErrorId::CheckAreaInvalid, prange, b);
            return true;
        }
    }

    // Единый терм-маркер (TermID::MACRO_CONTEXT - statement-позиция уже допустима в грамматике
    // через rval_name): аргументы - дочерние NAME-термы [area, behavior?, attr...]. term_to_ast
    // по тексту "@_CHECK_AREA_" построит узел CheckAreaStmt.
    TermPtr marker = Term::Create(TermID::MACRO_CONTEXT, "@_CHECK_AREA_", callRange, parser::token_type::MACRO_CONTEXT);
    for (const auto& a : args) {
        marker->m_sequence.push_back(Term::Create(TermID::NAME, a, callRange, parser::token_type::NAME));
    }
    buf.insert(buf.begin(), std::move(marker));
    return true;
}

bool PragmaEvaluator::evalDebug(SequenceType& buf) {
    const auto call = parseBuiltinCall(buf, {contextMacroName(ContextMacroId::Debug), contextMacroName(ContextMacroId::DebugScope)});
    if (!call.recognized) {
        return false;
    }
    const std::string name(call.name);
    const bool isScope = (name == contextMacroName(ContextMacroId::DebugScope));

    m_ctx.addMacroDoc(contextMacroName(ContextMacroId::Debug), contextMacroDesc(ContextMacroId::Debug));
    m_ctx.addMacroDoc(contextMacroName(ContextMacroId::DebugScope), contextMacroDesc(ContextMacroId::DebugScope));

    const trust::MapperRange prange = call.nameRange;
    const char* expected = isScope ? "( [<name-mask>...] [, key=value...] )" : "( <masks> ) or ( )";

    // Аргумент обязан быть обрамлён скобками.
    if (!call.ok) {
        if (call.unbalanced) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaUnbalanced, prange, name);
        } else {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaArgs, prange, name, expected);
        }
        buf.erase(buf.begin()); // съедаем имя, чтобы не сыпать вторичных ошибок грамматики
        return true;
    }
    const size_t close = call.close;
    const MapperRange callRange = call.callRange;

#if TRUST_TRACE_ENABLED
    // Разбор аргументов из сырых токенов между '(' и ')' (разделитель - ','). Строковые
    // аргументы приходят единым токеном (кавычки внутри), поэтому ',' внутри строки не режет.
    std::vector<std::string> args = splitRawArgs(buf, 2, close);

    // Стереть сам вызов (токены 0..close включительно).
    buf.erase(buf.begin(), buf.begin() + close + 1);

    if (isScope) {
        // Позиционные аргументы - ФИЛЬТР ИМЁН (маски, можно несколько; пусто - полный дамп),
        // затем именованные опции `key=value` (значения без кавычек: level=all, types=on, max=10).
        // Имена/значения опций валидируются ЗДЕСЬ (на парсинге макроса); при ошибке выдаём полный
        // список поддерживаемых опций с допустимыми значениями.
        std::size_t namedCount = 0;
        for (const std::string& a : args) {
            if (a.find('=') == std::string::npos) { // позиционный: маска имени
                if (namedCount != 0) {
                    m_ctx.diag().reportError(trust::syntax::ErrorId::DebugScope, prange, trust::trace::scopeDumpOptionsUsage());
                    return true;
                }
                if (a.empty()) {
                    m_ctx.diag().reportError(trust::syntax::ErrorId::DebugScopeEmpty, prange);
                    return true;
                }
                continue;
            }
            ++namedCount;
            trust::trace::ScopeDumpOptionId optId{};
            std::string_view value;
            std::string optErr;
            if (!trust::trace::parseScopeDumpOption(a, optId, value, optErr)) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::DebugScopeOption, prange, optErr, trust::trace::scopeDumpOptionsUsage());
                return true;
            }
        }
    } else if (args.size() > 1) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::DebugArgs, prange, expected);
        return true;
    }

    TermPtr marker = Term::Create(TermID::MACRO_CONTEXT, name, callRange, parser::token_type::MACRO_CONTEXT);
    for (const auto& a : args) {
        marker->m_sequence.push_back(Term::Create(TermID::NAME, a, callRange, parser::token_type::NAME));
    }
    buf.insert(buf.begin(), std::move(marker));
    return true;
#else
    // Релизная сборка компилятора: отладочный вывод недоступен - вызов стирается, вместо вывода
    // выдаётся предупреждение (маркер/узел AST не создаётся).
    buf.erase(buf.begin(), buf.begin() + close + 1);
    m_ctx.diag().report(Severity::Warning, prange, syntax::DiagId::DebugUnavailable, "{}: debug output is not available in a release build", name);
    (void)callRange;
    return true;
#endif
}

} // namespace syntax
} // namespace trust
