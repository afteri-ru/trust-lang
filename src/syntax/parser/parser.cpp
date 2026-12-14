#include "syntax/parser.h"
#include "syntax/util/diag.hpp"

#include "syntax/lexer.h"
#include "syntax/macro.h"
#include "syntax/parser_services.hpp"
#include "module_api/module_resolver.hpp"
#include "location/module_name.hpp"
#include "location/module_path.hpp"

#include "syntax/util/warning_push.h"
#include <sys/stat.h>
#include "syntax/util/warning_pop.h"

#include "syntax/term/term.h"
#include "attrs/attr_builtin.hpp"
#include "trust/version.h"
#include "diag/registry.hpp"
#include "diag/severity.hpp"
#include "syntax/util/diag.hpp"
#include "utils/operator_spelling.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <optional>
#include <string_view>
#include <utility>

namespace trust {

namespace {

/// Токен завершает ОПЕРАНД (значение) — `%` после него является бинарным оператором остатка
/// от целочисленного деления (`a % b`), а не префиксом нативной привязки. Используется только
/// защитой `%`-имени от макроса.
bool endsOperand(TermID id) {
    switch (id) {
    case TermID::NAME:
    case TermID::DOTNAME:
    case TermID::LOCAL:
    case TermID::MACRO:
    case TermID::MODULE:
    case TermID::NATIVE:
    case TermID::NONE:
    case TermID::INTEGER:
    case TermID::NUMBER:
    case TermID::COMPLEX:
    case TermID::RATIONAL:
    case TermID::STRWCHAR:
    case TermID::STRTCHAR:
    case TermID::STRCHAR:
    case TermID::STRCHAR8:
    case TermID::STRCHAR16:
    case TermID::STRCHAR32:
    case TermID::SYSTEM_NAME:
    case TermID::ARGUMENT:
    case TermID::ARGS:
    case TermID::TRUST_ELEM_END:
    case TermID::RPAREN:
    case TermID::RBRACKET:
    case TermID::RBRACE:
        return true;
    default:
        return false;
    }
}

} // namespace

bool Parser::consumeMacroProtection(const TermPtr& term) {
    if (!term || term->getTermID() != TermID::NAME) {
        return false;
    }
    if (m_native_name_protected) {
        return true; // продолжение цепочки `%a::b` (NAME после NAMESPACE)
    }
    if (m_prev_emitted == TermID::PERCENT && !endsOperand(m_prev_prev_emitted)) {
        m_native_name_protected = true;
        return true;
    }
    return false;
}

// Регистрирует на static-init severity-диагностику, которой владеет компонент syntax.
namespace {
struct SyntaxDiagnosticsRegistrar {
    SyntaxDiagnosticsRegistrar() {
        registerDiagnostics([](Options& opts) {
            opts.add(syntax::DiagId::MacroRedefined);
            opts.add(syntax::DiagId::DslMacroRedefined);
            opts.add(syntax::DiagId::TrailingDocLine);
            opts.add(syntax::DiagId::MixedEncoding);
            opts.add(syntax::DiagId::LineContinuedNumber);
            opts.add(syntax::DiagId::MacroMetadataError);
            opts.add(syntax::DiagId::PragmaWarning);
            opts.add(syntax::DiagId::DebugUnavailable);
            opts.add(syntax::DiagId::TypeArgNoSigil);
        });
    }
};
const SyntaxDiagnosticsRegistrar kSyntaxDiagnostics;
} // namespace

// @_PRAGMA_TRY_CLOSE_ уже резолвит закрывающий в parser::token_type (TRY_*_END) в pragmaEval;
// здесь отдельного маппинга не нужно.

// Forward-объявлены в прологе parser.y; вызываются из действий грамматики
// (правила doc_list/expression/sequence).

// Распаковка doc_list: сам док + его m_sequence (если он был бандлом из нескольких доков),
// порядок сохраняется. Для одиночного DOCUMENT m_sequence пуст, поэтому возвращается [док].
std::vector<TermPtr> Parser::flattenDocs(TermPtr docs) {
    std::vector<TermPtr> out;
    out.reserve(1 + docs->m_sequence.size());
    out.push_back(docs);
    out.insert(out.end(), docs->m_sequence.begin(), docs->m_sequence.end());
    docs->m_sequence.clear();
    return out;
}

// SEQUENCE из доков + опционального statement (valid m_mapperRange: [первый док, stmt/последний док]).
TermPtr Parser::makeDocBundle(TermPtr docs, TermPtr stmt) {
    auto all = flattenDocs(docs);
    if (stmt) {
        all.push_back(stmt);
    }
    auto seq = Term::Create(TermID::SEQUENCE, "");
    seq->m_sequence = std::move(all);
    MapperLocation end = stmt ? stmt->m_mapperRange.end : (seq->m_sequence.empty() ? docs->m_mapperRange.end : seq->m_sequence.back()->m_mapperRange.end);
    seq->m_mapperRange = MapperRange{docs->m_mapperRange.begin, end};
    return seq;
}

// Добавляет доки в конец m_sequence контейнера (последовательности).

// Привязывает trust-контракты (trust_pre/trust_post/@{}), собранные trust_cond_seq, к терму-имени
// объявления (в его m_sequence) - ЕДИНАЯ точка для функций, методов и операторов (assign_seq,
// type_def_seq, class_member, free-оператор). conds == nullptr (контрактов нет) - ничего не делаем;
// голова-конд приходит как $2, остальные - в его m_sequence.
void Parser::appendTrustConds(TermPtr name, TermPtr conds) {
    if (!name || !conds) {
        return;
    }
    auto& seq = name->m_sequence;
    seq.push_back(conds);
    seq.insert(seq.end(), conds->m_sequence.begin(), conds->m_sequence.end());
}

TermPtr Parser::makeAssign(TermPtr lhs, TermPtr rhs) {
    EXPECT(lhs && rhs && "makeAssign: null operand");
    auto term = Term::Create(TermID::ASSIGN, "=", MapperRange{lhs->m_mapperRange.begin, rhs->m_mapperRange.end}, parser::token_type::EQ);
    term->AppendLeft(std::move(lhs));
    term->AppendRight(std::move(rhs));
    return term;
}

TermPtr Parser::makeCondPrefix(TermPtr prefix, TermPtr decl, TermPtr separator) {
    EXPECT(decl && separator && "makeCondPrefix: null declaration/separator");
    // Диапазон объявления — от цели (m_left) до инициализатора (m_right): сам терм `:=`
    // покрывает только токен оператора, поэтому границы берём у операндов.
    MapperRange declRange = decl->m_mapperRange;
    if (decl->m_left && !decl->m_left->m_mapperRange.begin.isInvalid()) {
        declRange.begin = decl->m_left->m_mapperRange.begin;
    }
    if (decl->m_right && !decl->m_right->m_mapperRange.end.isInvalid()) {
        declRange.end = decl->m_right->m_mapperRange.end;
    }
    TermPtr seq = std::move(prefix);
    if (!seq) {
        seq = Term::Create(TermID::SEQUENCE, "", declRange);
    }
    seq->m_sequence.push_back(std::move(decl));
    seq->m_mapperRange.end = separator->m_mapperRange.end;
    return seq;
}

TermPtr Parser::makeCondSeq(TermPtr prefix, TermPtr cond) {
    EXPECT(prefix && cond && "makeCondSeq: null prefix/condition");
    EXPECT(prefix->getTermID() == TermID::SEQUENCE && "makeCondSeq: prefix must be a SEQUENCE container");
    // Init-носитель: объявления — в m_sequence, финальное условие — в m_left (НЕ последний
    // элемент списка: позиционная связка запрещена R14).
    auto term = Term::Create(TermID::INIT_COND, "", MapperRange{prefix->m_mapperRange.begin, cond->m_mapperRange.end});
    term->m_sequence = std::move(prefix->m_sequence);
    term->m_left = std::move(cond);
    return term;
}

void Parser::appendOptionalMarker(TermPtr term, const TermPtr& marker) {
    EXPECT(term && marker && "appendOptionalMarker: null term/marker");
    TermPtr attrTerm = Term::Create(TermID::NAME, std::string(attr::Optional), marker->m_mapperRange, parser::token_type::NAME);
    term->m_attr.push_back(std::move(attrTerm));
}

TermPtr Parser::dotNameAsName(const TermPtr& dotName) {
    if (!dotName || (dotName->getTermID() != TermID::DOTNAME && dotName->getTermID() != TermID::SAFE_DOTNAME)) {
        FAULT("dotNameAsName: expected DOTNAME/SAFE_DOTNAME term, got '{}' text '{}'", dotName ? trust::toString(dotName->getTermID()) : "<null>",
              dotName ? dotName->getText() : "");
    }
    const std::string_view text = dotName->getText();
    // Сигил: safe-dot `?.` (2) либо обычный dot `.` (1).
    const std::size_t sigil = (dotName->getTermID() == TermID::SAFE_DOTNAME) ? 2 : 1;
    EXPECT(text.size() > sigil && text.compare(0, sigil, sigil == 2 ? "?." : ".") == 0 && "dotNameAsName: text must be '<sigil>'+name");
    trust::MapperRange range = dotName->m_mapperRange;
    if (!range.begin.isInvalid()) {
        range.begin = range.begin.inc(sigil);
    }
    // Копия (std::string), а не сдвиг string_view: DOTNAME-терм МУТИРУЕТСЯ после нормализации
    // (`field` делает setTextOwned(".") на том же терме, макро-конкатенация — mutableText()),
    // поэтому view на его текст стал бы висячим. Имя живёт в Term-дереве до конвертации в AST,
    // где текст интернируется; владение исходным буфером DOTNAME не гарантируется.
    return Term::Create(TermID::NAME, std::string(text.substr(sigil)), range, parser::token_type::NAME);
}

void Parser::mergeAttrs(TermPtr dst, const TermPtr& src) {
    if (!dst || !src) {
        return;
    }
    dst->m_attr.insert(dst->m_attr.begin(), src->m_attr.begin(), src->m_attr.end());
}

void Parser::markTypeRoot(TermPtr term) {
    EXPECT(term && "markTypeRoot: null term");
    const TermID id = term->getTermID();
    if (id != TermID::OPERATOR_PTR && id != TermID::TAKE && id != TermID::TYPE_SET) {
        term->m_id = TermID::TYPE;
    }
}

TermPtr Parser::createTypeSet(TermPtr sign, TermPtr type) {
    EXPECT(type && "createTypeSet: null member type");
    TermPtr set = Term::Create(TermID::TYPE_SET, "", type->m_mapperRange);
    TermPtr member = Term::Create(TermID::ARGUMENT, "", type->m_mapperRange);
    member->m_left = sign ? sign : Term::CreateSymbol('+');
    member->m_type = type;
    set->m_sequence.push_back(member);
    return set;
}

TermPtr Parser::appendTypeSetMember(TermPtr set, TermPtr sign, TermPtr type) {
    EXPECT(type && "appendTypeSetMember: null member type");
    TermPtr result = set;
    if (!result || result->getTermID() != TermID::TYPE_SET) {
        // Первый член без связки: исходный тип становится началом первой ветки (знак '+').
        result = createTypeSet(nullptr, set);
    }
    TermPtr member = Term::Create(TermID::ARGUMENT, "", type->m_mapperRange);
    member->m_left = sign ? sign : Term::CreateSymbol('+');
    member->m_type = type;
    result->m_sequence.push_back(member);
    if (!type->m_mapperRange.isInvalid()) {
        result->m_mapperRange.end = type->m_mapperRange.end;
    }
    return result;
}

TermPtr Parser::createConjunctGroup(TermPtr firstElem) {
    EXPECT(firstElem && "createConjunctGroup: null element");
    TermPtr group = Term::Create(TermID::TYPE_SET, "", firstElem->m_mapperRange);
    group->m_isConjunctGroup = true; // члены — КОНЪЮНКТЫ одной ветки, а не ветки-объединения
    TermPtr member = Term::Create(TermID::ARGUMENT, "", firstElem->m_mapperRange);
    member->m_type = firstElem;
    group->m_sequence.push_back(member);
    return group;
}

TermPtr Parser::appendConjunct(TermPtr group, TermPtr elem) {
    EXPECT(group && elem && "appendConjunct: null argument");
    TermPtr member = Term::Create(TermID::ARGUMENT, "", elem->m_mapperRange);
    member->m_type = elem;
    group->m_sequence.push_back(member);
    if (!elem->m_mapperRange.isInvalid()) {
        group->m_mapperRange.end = elem->m_mapperRange.end;
    }
    return group;
}

void Parser::setConjunctSign(TermPtr group, TermPtr sign) {
    EXPECT(group && sign && "setConjunctSign: null argument");
    for (const TermPtr& member : group->m_sequence) {
        if (member) {
            member->m_left = sign;
        }
    }
}

// Оператор match: обычный оператор сравнения/проверки без стрелок. Глифы берутся из ЕДИНОГО
// источника (utils/operator_spelling.hpp) — match и выражения используют одни и те же написания.
TermPtr Parser::makeMatchOperator(TermPtr op, TermPtr value, TermPtr body, TermPtr attr) {
    EXPECT(op && value && body && "makeMatchOperator: incomplete match");
    std::string glyph{op->getText()};
    if (glyph != spell::kEq && glyph != spell::kEqExact && glyph != spell::kTypeInherits && glyph != spell::kTypeFields && glyph != spell::kTypeFieldsStrict &&
        glyph != spell::kTypeIface && glyph != spell::kTypeIfaceStrict) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::MatchOperator, op->m_mapperRange, glyph);
        // Компиляция уже невозможна; AST не должен получить неизвестный глиф (без ICE).
        glyph = std::string(spell::kEq);
    }
    TermPtr match = Term::Create(TermID::MATCHING, glyph, op->m_mapperRange);
    match->AppendLeft(value);
    match->AppendRight(body);
    if (attr) {
        mergeAttrs(match, attr);
    }
    return match;
}

// Истина, если терм - объявление (для привязки документирующего комментария к самому терму).
bool Parser::isDeclTerm(const Term& t) {
    switch (t.m_id) {
    case TermID::CREATE_NAME: // := → VarDecl (или FuncDecl по сигнатуре в m_left)
        // Деструктуризация `a, b := source` - НЕ одиночное объявление: док остаётся sibling-узлом.
        return !(t.m_left && t.m_left->m_left);
    case TermID::CREATE_TYPE: // ::= → TypeDecl
    case TermID::TYPE_DEFINE: // =   → TypeDecl (определение ранее объявленного типа)
    case TermID::LAMBDA:      // FuncDecl (лямбда-выражение)
        return true;
    default:
        return false;
    }
}

// Ведущий док (`doc_list expression`): если выражение - объявление, цепляем док на терм
// (m_docs); иначе возвращаем bundle (отдельный sibling-узел). Возвращает результат выражения.
// Многострочные ведущие доки редуцируются вложенно (`doc_list expression`): внешний док
// приходит ПОЗЖЕ, поэтому ведущие вставляем В НАЧАЛО m_docs, сохраняя порядок исходника.
TermPtr Parser::processMacro(TermPtr term) {
    return m_macro ? m_macro->EvalOpMacros(term) : term;
}

TermPtr Parser::setTermKind(TermPtr term, TermID kind) {
    term->m_id = kind;
    return term;
}

TermPtr Parser::makeBlock(TermPtr begin, TermPtr sequence, TermID kind) {
    begin->m_id = kind;
    if (!sequence) {
        return begin;
    }
    return begin->AppendBlock(sequence, kind, true);
}

TermPtr Parser::makeClassBody(TermPtr head, TermPtr classProps) {
    EXPECT(head && "makeClassBody: null head");
    head->m_id = TermID::CLASS;
    if (classProps) {
        head->m_sequence = classProps->m_sequence;
    }
    return head;
}

TermPtr Parser::makeNamespaceMarker(TermPtr prefix, TermPtr namespaceToken) {
    EXPECT(prefix && namespaceToken && "makeNamespaceMarker: null operand");
    return Term::Create(TermID::NAMESPACE,
                        std::string(prefix->getText()) + "::", trust::MapperRange{prefix->m_mapperRange.begin, namespaceToken->m_mapperRange.end});
}

TermPtr Parser::makeEmptySequenceAtLastError() {
    return Term::Create(TermID::SEQUENCE, "", lastSyntaxErrorRange());
}

TermPtr Parser::appendTrailingDocStmt(TermPtr seq, TermPtr docs, TermPtr stmt) {
    return attachTrailingDoc(std::move(seq), std::move(docs))->AppendBlock(std::move(stmt), TermID::SEQUENCE);
}

TermPtr Parser::attachLeadingDoc(TermPtr docs, TermPtr stmt) {
    if (stmt && isDeclTerm(*stmt)) {
        auto all = flattenDocs(docs);
        stmt->m_docs.insert(stmt->m_docs.begin(), all.begin(), all.end());
        return stmt;
    }
    return makeDocBundle(docs, std::move(stmt));
}

} // namespace trust

namespace trust {

Parser::Parser(trust::ParserServices ctx, PostLexerType* postlex, bool pragma_enable, bool macro_expand)
: m_stringsScope(ctx.strings())
, m_ctx(ctx)
, m_predef(m_ctx)
, m_pragma(m_ctx, m_predef) {
    m_is_lexer_complete = false;

    m_macro = macro_expand ? ctx.macro() : nullptr;
    m_postlex = postlex;
    m_no_macro = false;
    m_enable_pragma = pragma_enable;

    m_ast = nullptr;
}

TermPtr Parser::ParseText(std::string_view text, std::string_view sourceName, bool expand_module) {
    // Парсит «голый» текстовый фрагмент под фиктивным именем источника (например,
    // DSL-макросы под именем "@stdlib/dsl"). Фиктивные имена помечаются префиксом '@'
    // (in-memory, файла на диске нет). Для реальных файлов/модулей используйте
    // ParseWithSource(зарегистрированный MapperFile).
    // Явное std::string(...) обязательно: неявное string_view -> string не
    // компилируется в GCC 14 / C++23 для by-value параметров addSource.
    trust::MapperFile src = m_ctx.source().addSource(std::string(sourceName), std::string(text));
    return ParseWithSource(src, expand_module);
}

// Парсит из уже зарегистрированного source-файла (не создавая псевдо-источник
// с префиксом '@' / in-memory). Используется модульным загрузчиком для главного
// файла/модуля, чтобы маппинги (mapStart/mapStop) привязывались к реальному
// файлу, а не к новому одноимённому входу - иначе source map невозможно
// сопоставить с исходным .src.
TermPtr Parser::ParseWithSource(trust::MapperFile src, bool expand_module, std::size_t skipPrefix, bool fileInterface) {
    m_expand_module = expand_module;
    m_ast = Term::Create(TermID::END, "");

    // Режим блока интерфейса: раскрытие макросов модуля запрещено до конца первого top-level
    // `block` (снимает грамматика, leaveFileInterfaceIfAt). `skipPrefix` 0-based, диапазоны
    // термов 1-based.
    // Режим интерфейса: первая значимая конструкция — его блок (снимается грамматикой).
    m_inFileInterface = fileInterface;
    m_fileInterfaceBegin = fileInterface ? skipPrefix + 1 : 0;
    // Отложенная диагностика запрета макроса: выдаётся только если блок интерфейса разобран.
    m_pendingInterfaceMacro.reset();

    // Сброс отслеживания токенов между разборами (Parser переиспользуется).
    m_recent.reset();
    // Сброс состояния восстановления после синтаксических ошибок.
    m_lastSyntaxErrorRange.reset();
    m_pendingSyntaxError.reset();

    Scanner scanner(m_ctx, src, skipPrefix);

    lexer = &scanner;

    parser parser(*this);
    if (parser.parse() != 0) {
        lexer = nullptr;
        m_inFileInterface = false;
        // Ошибка в самом конце файла: следующего токена не будет — выводим отложенную.
        flushPendingSyntaxError();
        return m_ast;
    }

    // Исходники требуются для вывода информации ошибках во время анализа типов
    lexer = nullptr;
    m_inFileInterface = false;
    // Ошибка в самом конце файла (`<<EOF>>`): следующего токена не будет — выводим отложенную.
    flushPendingSyntaxError();
    return m_ast;
}

TermPtr Parser::attachTrailingDoc(TermPtr seq, TermPtr docs) {
    EXPECT(seq != nullptr && docs != nullptr && "attachTrailingDoc: null term");
    TermPtr last = seq;
    if (last->getTermID() == TermID::SEQUENCE && !last->m_sequence.empty()) {
        last = last->m_sequence.back();
    }
    // Хвостовой док обязан начинаться на строке документируемого оператора: `##<` отдельной
    // строкой визуально относится к следующему объявлению, а по маркеру документирует предыдущее
    // (тихая ошибка привязки — явная диагностика).
    if (last && !last->m_mapperRange.end.isInvalid() && !docs->m_mapperRange.begin.isInvalid()) {
        const auto stmtLine = m_ctx.source().lineColumn(last->m_mapperRange.end).line;
        const auto docLine = m_ctx.source().lineColumn(docs->m_mapperRange.begin).line;
        if (stmtLine != 0 && docLine != 0 && stmtLine != docLine) {
            m_ctx.report(docs->m_mapperRange, syntax::DiagId::TrailingDocLine,
                         "trailing documentation comment '{}' must start on the same line as the documented statement; use a leading '##' "
                         "comment to document the next declaration",
                         docs->getText());
        }
    }
    if (last && isDeclTerm(*last)) {
        last->m_docs.push_back(std::move(docs));
        return seq;
    }
    // Не-объявление: док — отдельный sibling-узел ПОСЛЕ оператора (в его children не пишется,
    // иначе DOCUMENT попал бы в семантические дети узла).
    return seq->AppendBlock(makeDocBundle(std::move(docs), nullptr), TermID::SEQUENCE);
}

bool Parser::forbidFileInterfaceMacro(const TermPtr& callTerm) {
    if (!m_inFileInterface) {
        return false;
    }
    EXPECT(callTerm != nullptr && "forbidFileInterfaceMacro: null macro call term");
    EXPECT(m_macro != nullptr && "forbidFileInterfaceMacro: macro registry is not available");
    // Макрос базового скоупа (DSL) определён вне модулей - его раскрытие не зависит от импортёра.
    // Базовый скоуп неизменяем из файлов (`Macro::isDslScopeGroup`), поэтому проверка по ключу
    // группы точна: тело базового макроса всегда пришло из DSL/`--dsl`.
    TermPtr call = callTerm;
    if (m_macro->isBaseScopeGroup(m_macro->toMacroHash(call))) {
        return false;
    }
    // Диагностика ОТЛОЖЕНА до успешного разбора блока: при незакрытом интерфейсе блок не свёрнут,
    // интерфейса нет — иначе ошибки в ТЕЛЕ файла получали бы ложный запрет (каскад).
    if (!m_pendingInterfaceMacro.has_value()) {
        m_pendingInterfaceMacro = PendingInterfaceMacro{callTerm->m_mapperRange, std::string(callTerm->getText())};
    }
    return true;
}

void Parser::reportPendingInterfaceMacro() {
    if (!m_pendingInterfaceMacro.has_value()) {
        return;
    }
    const PendingInterfaceMacro pending = std::move(*m_pendingInterfaceMacro);
    m_pendingInterfaceMacro.reset();
    m_ctx.diag().reportError(trust::syntax::ErrorId::MacroIn, pending.range, pending.name);
}

trust::MapperRange RecentTokens::syntaxErrorRange(const trust::ParserServices& ctx) const {
    trust::MapperRange r;
    if (!prev.end.isInvalid() && !cur.begin.isInvalid() && cur.begin.offset() >= prev.end.offset()) {
        // Пропущенный разделитель (';', ',' и т.п.) - в промежутке [конец последнего
        // корректного токена, начало неожиданного]. Подчёркиваем промежуток только если
        // он в пределах одной строки; иначе (напр. пропущенный ';' перед декларацией с
        // ведущим ##-комментарием) он растянулся бы на несколько строк - указываем точкой
        // на место пропущенного разделителя (конец последнего токена).
        const auto sameLine = ctx.source().lineColumn(prev.end).line == ctx.source().lineColumn(cur.begin).line;
        if (sameLine) {
            r = trust::MapperRange(prev.end, cur.begin);
        } else {
            r = trust::MapperRange(prev.end, prev.end);
        }
    } else if (!cur.begin.isInvalid()) {
        r = trust::MapperRange(cur.begin, cur.begin);
    }
    // cur невалиден - не должно происходить (error() вызывается, когда bison уже получил
    // lookahead через GetNextToken). Возвращаем невалидный range; вызывающий не выведет.
    return r;
}

void Parser::error(const std::string& m) {
    // Путь error(syntax_error): прямой generic-отчёт. Синтаксические ошибки bison идут через
    // reportSyntaxError (parse.error custom) — там выбор диагностики идёт по ТОКЕНАМ, не по тексту.
    const auto r = m_recent.syntaxErrorRange(m_ctx);
    m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, r, m);
}

void trust::parser::report_syntax_error(const context& yyctx) const {
    driver.reportSyntaxError(yyctx);
}

std::string Parser::buildSyntaxErrorMessage(const trust::parser::context& yyctx) const {
    if (yyctx.lookahead().empty()) {
        return "syntax error";
    }
    std::string msg = "syntax error, unexpected ";
    msg += trust::parser::symbol_name(yyctx.token());
    trust::parser::symbol_kind_type expected[4];
    const int count = yyctx.expected_tokens(expected, 4);
    if (count > 0) {
        msg += ", expecting ";
        for (int i = 0; i < count; ++i) {
            if (i != 0) {
                msg += " or ";
            }
            msg += trust::parser::symbol_name(expected[i]);
        }
    }
    return msg;
}

bool Parser::expectedContains(const trust::parser::context& yyctx, trust::parser::symbol_kind_type want) {
    trust::parser::symbol_kind_type expected[16];
    const int count = yyctx.expected_tokens(expected, 16);
    for (int i = 0; i < count; ++i) {
        if (expected[i] == want) {
            return true;
        }
    }
    return false;
}

// Границы выражения: после этих токенов начинается НОВОЕ выражение/операнд. Используется для
// отслеживания начала LHS (`m_expr_begin`) ради fix-it `a |= b` → `a = a .|. b`.
static bool isExprBoundary(TermID id) {
    switch (id) {
    case TermID::END: // начало оператора: GetNextToken сбрасывает историю в END на границе
    case TermID::SEMICOLON:
    case TermID::LBRACE:
    case TermID::RBRACE:
    case TermID::LPAREN:
    case TermID::COMMA:
    case TermID::EQ:
    case TermID::CREATE_NAME:
        return true;
    default:
        return false;
    }
}

// true, если сразу после токена-глифа (`&`/`|`/`^`) идёт '=' (C++ compound-присваивание `&=`/`|=`/`^=`):
// это НЕ бинарный битовый оператор. Проверка по тексту источника — синтаксис не расширяем (новых
// токенов/грамматики нет).
static bool isCompoundBitwiseAssign(const trust::ParserServices& ctx, const MapperRange& token) {
    if (token.begin.isInvalid()) {
        return false;
    }
    const std::string_view text = ctx.source().source(token.begin);
    const size_t next = token.begin.offset(); // 0-based индекс символа сразу после однобайтового глифа
    return next < text.size() && text[next] == '=';
}

std::string Parser::compoundAssignLhsText(const MapperRange& op) const {
    const MapperLocation begin = m_expr_begin;
    if (begin.isInvalid() || op.begin.isInvalid() || begin.fileIdx() != op.begin.fileIdx() || begin.offset() >= op.begin.offset()) {
        return "";
    }
    const std::string_view text = m_ctx.source().source(begin);
    const size_t from = begin.offset() - 1;
    const size_t to = op.begin.offset() - 1;
    if (to > text.size() || from >= to) {
        return "";
    }
    std::string_view sub = text.substr(from, to - from);
    while (!sub.empty() && (sub.front() == ' ' || sub.front() == '\t')) {
        sub.remove_prefix(1);
    }
    while (!sub.empty() && (sub.back() == ' ' || sub.back() == '\t')) {
        sub.remove_suffix(1);
    }
    return std::string(sub);
}

void Parser::reportSyntaxError(const trust::parser::context& yyctx) {
    using SymbolKind = trust::parser::symbol_kind;
    // Позиция ошибки - из токенов, реально потреблённых bison (RecentTokens), а не из flex-курсора,
    // который при упреждающей буферизации «убегает» вперёд. Невалидный диапазон не отбрасывает
    // диагностику: она выводится без локации.
    const auto r = m_recent.syntaxErrorRange(m_ctx);
    // Каскад в одной точке (Bison может вызвать report_syntax_error несколько раз до восстановления) -
    // не дублируем диагностику с тем же диапазоном подряд.
    if (m_lastSyntaxErrorRange && *m_lastSyntaxErrorRange == r) {
        return;
    }
    // Предыдущая отложенная (иной диапазон) ошибка выводится: её специфического заменителя не будет.
    flushPendingSyntaxError();
    m_lastSyntaxErrorRange = r;
    const trust::parser::symbol_kind_type tok = yyctx.token();
    // `?` вне допустимой позиции. Если парсер ждёт НЕ начало объявления/типа (CREATE_TYPE/CREATE_NAME/
    // TRUST_BEGIN/APPEND), а продолжение выражения, то это C++-тернарник `cond ? a : b` — специализированная
    // подсказка про `if/else`. В позиции ТИПА (возврат/алиас/cast) — опечатка optional-маркера.
    if (tok == SymbolKind::S_OPTIONAL) {
        const bool declarationExpected = expectedContains(yyctx, SymbolKind::S_CREATE_TYPE) || expectedContains(yyctx, SymbolKind::S_CREATE_NAME) ||
                                         expectedContains(yyctx, SymbolKind::S_TRUST_BEGIN) || expectedContains(yyctx, SymbolKind::S_APPEND);
        if (!declarationExpected) {
            // Точная позиция `?` — из семантического значения lookahead (TermPtr). Для токена,
            // синтезированного макросом (напр. `@return cond ? a : b`), диапазон невалиден — тогда
            // диагностика выводится без локации (ограничение макро-раскрытия).
            const trust::TermPtr& lookahead = yyctx.lookahead().value;
            const MapperRange where = (lookahead != nullptr && !lookahead->m_mapperRange.isInvalid()) ? lookahead->m_mapperRange
                                      : (!r.isInvalid())                                              ? r
                                      : (!m_recent.prev.end.isInvalid())                              ? MapperRange::point(m_recent.prev.end)
                                                                                                      : r;
            m_ctx.diag().reportError(trust::syntax::ErrorId::TernaryConditionalUnsupported, where);
            return;
        }
        m_ctx.diag().reportError(trust::syntax::ErrorId::OptionalInTypePosition, r);
        return;
    }
    // Токен MACRO_CONTEXT на месте оператора означает пропущенный `;` после DSL-конструкции
    // (if/else, while, match, try). Точное сообщение + fixit вставки `;` в конец предыдущего токена.
    if (tok == SymbolKind::S_MACRO_CONTEXT) {
        DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, r,
                                                          std::string("expected ';' after the previous statement; DSL constructs (if/else, while, match, try) "
                                                                      "are statements and must be terminated with ';'"));
        if (entry != nullptr && !m_recent.prev.end.isInvalid()) {
            m_ctx.diag().fixit(entry, trust::MapperRange(m_recent.prev.end, m_recent.prev.end), ";");
        }
        return;
    }
    // `[]`/`[x]` в позиции ЗНАЧЕНИЯ: bison ждёт `(…)` (список захватов лямбды). Типичная причина —
    // литерал массива БЕЗ завершающей запятой (§4.5). Точная диагностика вместо «expecting LPAREN».
    if ((tok == SymbolKind::S_SEMICOLON || tok == SymbolKind::S_RBRACE) && expectedContains(yyctx, SymbolKind::S_LPAREN)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::ArrayLiteralNeedsComma, r);
        return;
    }
    // Натуральные битовые операторы C++. Различаем:
    //  * compound-присваивание `|=`/`&=`/`^=` (глиф + смежный `=`) — составных битовых в TrustLang
    //    нет, отдельная диагностика + fix-it `a op= b` → `a = a .op. b` (текст LHS из источника);
    //  * бинарные `a & b`/`a | b`/`a ^ b` — оператор пунктирный (`.&.`/`.|.`/`.^.`), fix-it замены токена.
    {
        struct NaturalBitwise {
            trust::parser::symbol_kind_type token;
            const char* dotted;
        };
        static constexpr NaturalBitwise kNaturalBitwise[] = {{SymbolKind::S_AMP, ".&."}, {SymbolKind::S_PIPE, ".|."}, {SymbolKind::S_CARET, ".^."}};
        for (const NaturalBitwise& form : kNaturalBitwise) {
            if (tok != form.token) {
                continue;
            }
            const std::string dotted(form.dotted);
            const std::string glyph(1, form.dotted[1]); // '&' / '|' / '^'
            if (isCompoundBitwiseAssign(m_ctx, m_recent.cur)) {
                const std::string lhs = compoundAssignLhsText(m_recent.cur);
                DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseCompoundAssign, r, glyph + "=", dotted);
                if (entry != nullptr && !m_recent.cur.begin.isInvalid() && !lhs.empty()) {
                    const std::string repl = "= " + lhs + " " + dotted + " ";
                    m_ctx.diag().fixit(entry, trust::MapperRange(m_recent.cur.begin, m_recent.cur.begin.inc(2)), repl);
                }
                return;
            }
            DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseForm, r, glyph, dotted);
            if (!m_recent.cur.begin.isInvalid()) {
                m_ctx.diag().fixit(entry, m_recent.cur, dotted);
            }
            return;
        }
    }
    // Унарный `~` в позиции начала операнда — не битовое НЕ: пунктирная форма `.~.` (keyword
    // `bit_not`) ставится ПЕРЕД операндом; одиночный `~` — оператор номинальной проверки типа (`x ~ :T`).
    if (tok == SymbolKind::S_TILDE) {
        DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseNot, r);
        if (entry != nullptr && !m_recent.cur.begin.isInvalid()) {
            m_ctx.diag().fixit(entry, m_recent.cur, ".~.");
        }
        return;
    }
    // Незавершённый член :Struct/:Class: состояние ждёт начало члена (CREATE_NAME/APPEND/TRUST_BEGIN),
    // а встречена `;` — участник объявлен как `name: Type := _;`, инициализатор `:= _` пропущен.
    // Fix-it вставляет `:= _` сразу после последнего корректного токена (конец типа).
    if (tok == SymbolKind::S_SEMICOLON && expectedContains(yyctx, SymbolKind::S_CREATE_NAME)) {
        DiagnosticEntry* entry =
            m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, r,
                                     std::string("incomplete member: expected an initializer before ';' — a :Struct/:Class member is declared as "
                                                 "`name: Type := _;`"));
        if (entry != nullptr && !m_recent.prev.end.isInvalid()) {
            m_ctx.diag().fixit(entry, trust::MapperRange(m_recent.prev.end, m_recent.prev.end), " := _");
        }
        return;
    }
    // Лишний модульный путь: состояние в конце оператора (ждёт END/SEMICOLON/DOCUMENT_INLINE), а встречен
    // MODULE. Частая причина — двойной разделитель в модульном пути: `\\group\\name()` вместо `\\group\name()`.
    if (tok == SymbolKind::S_MODULE && expectedContains(yyctx, SymbolKind::S_YYEOF)) {
        m_ctx.diag().reportError(
            trust::syntax::ErrorId::ParserError, r,
            std::string("unexpected module path: a module path uses a single '\\' separator between group and name — write `\\\\group\\name()`"));
        return;
    }
    // Дефер: generic выводится только если специфическое recovery-правило (digits -> TypedLiteralParen)
    // его не заменит (см. reportTypedLiteralCompareNeedsParens). Сообщение собирается из структурного
    // контекста токенов (lookahead + ожидаемые), а не разбором строки bison.
    m_pendingSyntaxError = PendingSyntaxError{r, buildSyntaxErrorMessage(yyctx)};
}

void Parser::flushPendingSyntaxError() {
    if (!m_pendingSyntaxError.has_value()) {
        return;
    }
    const PendingSyntaxError pending = std::move(*m_pendingSyntaxError);
    m_pendingSyntaxError.reset();
    m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, pending.range, pending.message);
}

bool Parser::syntaxErrorLimitReached() const {
    return m_ctx.diag().errorLimitReached();
}

void Parser::reportTypedLiteralCompareNeedsParens(const TermPtr& literal, const TermPtr& type) {
    // `1:Bool < 5`: в value-пути `:Type<` открывает шаблон (t_tmpl_core), а закрывающего `>` нет.
    // Подсказываем каноническую форму сравнения со скобками `(1:Bool) < 5` и прикладываем fixit.
    if (!literal || !type) {
        return;
    }
    // Специфическая диагностика ЗАМЕНЯЕТ отложенную generic-ошибку разбора: для `1:Bool < 5`
    // generic (`syntax error … expecting COMMA or GT`) был бы шумом перед точной подсказкой.
    m_pendingSyntaxError.reset();
    const MapperRange range(literal->m_mapperRange.begin, type->m_mapperRange.end);
    DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::TypedLiteralParen, range);
    const std::string wrapped = "(" + std::string(literal->getText()) + std::string(type->getText()) + ")";
    m_ctx.diag().fixit(entry, range, wrapped);
}

void Parser::reportIncompleteMacro(const TermPtr& term) {
    TermPtr bag_position;
    bag_position = (m_macro_analisys_buff.size() > 1) ? m_macro_analisys_buff[m_macro_analisys_buff.size() - 2] : term;
    if (bag_position) {
        if (term) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::IncompleteSyntax25, bag_position->m_mapperRange, bag_position->getText(),
                                     m_ctx.source().filename(term->m_mapperRange.begin));
        } else {
            m_ctx.diag().reportError(trust::syntax::ErrorId::IncompleteSyntax25, bag_position->m_mapperRange, bag_position->getText());
        }
    } else {
        // Нет терма для позиции (мягкая обработка ошибок): сообщение без локации.
        m_ctx.diag().reportError(trust::syntax::ErrorId::IncompleteSyntaxMacro, MapperRange{});
    }
}

void Parser::applyTryCloseConversion(TermPtr& current) {
    // Вложенные '{'/'{|' открывают вложенный блок (увеличивают глубину ВСЕХ
    // активных кадров), соответствующие '}' её уменьшают; финальная '}' верхнего кадра
    // (depth==0) конвертируется в его endToken и снимает кадр, попутно закрывая try-begin
    // ({|) во внешних кадрах (компенсируя им -1).
    if (m_pendingTryClose.empty()) {
        return;
    }
    const auto tt = current->m_lexer_type;
    if (tt == parser::token_type::LBRACE || tt == parser::token_type::TRY_ALL_BEGIN) {
        for (auto& f : m_pendingTryClose) {
            ++f.depth;
        }
    } else if (tt == parser::token_type::RBRACE || tt == parser::token_type::TRY_ALL_END) {
        if (m_pendingTryClose.back().depth > 0) {
            --m_pendingTryClose.back().depth;
        } else {
            current->m_lexer_type = m_pendingTryClose.back().endToken;
            m_pendingTryClose.pop_back();
            // Эта '}' закрывает try-begin ({*) вложенного try, который увеличил глубину
            // всех оставшихся (внешних) кадров на 1 - компенсируем им -1.
            for (auto& f : m_pendingTryClose) {
                --f.depth;
            }
        }
    }
}

void Parser::emitPostLex(const TermPtr& current) {
    if (!m_postlex) {
        return;
    }
    // Раскрыть последовательность токенов, т.к. они собираются в термин в лексере, а не парсере.
    // Для определения макроса выводим полную новую лексику:
    //   seq:  @@ <имя> @@ <тело> @@@@
    //   text: @@ <имя> @@ <строка> @@@@   (открытие текста нормализуется в @@)
    //   del:  @@ <имя> @@@@
    if (current->getTermID() == TermID::MACRO_DEL) {
        m_postlex->push_back("@@");
        for (const auto& item : current->m_sequence) {
            m_postlex->push_back(std::string(item->getText()));
        }
        m_postlex->push_back(std::string(current->getText())); // @@@@
        return;
    }
    m_postlex->push_back(std::string(current->getText()));
    if (current->getTermID() != TermID::MACRO_SEQ) {
        return;
    }
    for (const auto& item : current->m_sequence) {
        m_postlex->push_back(std::string(item->getText()));
    }
    m_postlex->push_back(std::string(current->getText()));
    if (current->m_right) {
        if (current->m_right->getTermID() == TermID::MACRO_STR) {
            m_postlex->push_back(std::string(current->m_right->getText()));
        } else {
            for (const auto& item : current->m_right->m_sequence) {
                m_postlex->push_back(std::string(item->getText()));
            }
        }
    }
    m_postlex->push_back("@@@@");
}

void trust::parser::error(const std::string& msg) {
    driver.error(msg);
}

TermPtr Parser::GetAst() {
    return m_ast;
}

void Parser::AstAddTerm(TermPtr term) {
    DEBUG_ASSERT(m_ast);
    if (m_ast->m_id == TermID::END) {
        m_ast = term;
    } else {
        if (m_ast->m_id != TermID::SEQUENCE) {
            TermPtr temp = Term::Create(TermID::SEQUENCE, "", m_ast->m_mapperRange);
            m_ast.swap(temp);
            m_ast->m_sequence.push_back(temp);
        }
        if (term->m_id == TermID::SEQUENCE) {
            m_ast->m_sequence.insert(m_ast->m_sequence.end(), term->m_sequence.begin(), term->m_sequence.end());
        } else {
            m_ast->m_sequence.push_back(term);
        }
    }
}

TermPtr Parser::ParseTerm(const char* proto, trust::ParserServices ctx, bool pragma_enable, bool macro_expand) {
    try {
        // Прототип-выражение: термин или термин + тип.
        Parser p(ctx, nullptr, pragma_enable, macro_expand);
        return p.ParseText(proto);
    } catch (const std::exception& first) {
        // Прототип-объявление: `proto := {}` даёт m_left = имя/сигнатура.
        const std::string func = std::string(proto) + ":={}";
        try {
            Parser p(ctx, nullptr, pragma_enable, macro_expand);
            TermPtr ast = p.ParseText(func);
            return ast ? ast->m_left : nullptr;
        } catch (const std::exception& second) {
            throw ParserError("Fail parsing prototype '%s' as expression (%s) and as declaration '%s' (%s)", proto, first.what(), func.c_str(), second.what());
        }
    }
}

size_t Parser::SkipBrackets(const SequenceType& buffer, const size_t offset) {

    if (offset >= buffer.size()) {
        return 0;
    }

    TermID open = buffer[offset]->getTermID();
    TermID close = TermID::END;
    if (open == TermID::LPAREN) {
        close = TermID::RPAREN;
    } else if (open == TermID::LBRACKET) {
        close = TermID::RBRACKET;
    } else {
        return 0;
    }

    size_t shift = 1;
    int count = 1;
    while (offset + shift < buffer.size()) {
        const TermID id = buffer[offset + shift]->getTermID();
        if (id == open) {
            count++; // Next level bracket
        } else if (id == close) {
            count--; // Leave level bracket
            if (count == 0) {
                return shift + 1;
            }
        }
        shift++;
    }
    throw ParserError("Closed bracket '%s' not found!", toString(close));
}

size_t Parser::ParseTerm(TermPtr& result, const SequenceType& buffer, trust::ParserServices ctx, size_t offset, bool pragma_enable, bool macro_expand) {

    if (offset >= buffer.size()) {
        throw ParserError("Fail skip count %d or buffer size %d!", static_cast<int>(offset), static_cast<int>(buffer.size()));
    }

    // Разбирает первый терм буфера с его скобочной группой: `term` / `func()`. Терм САМОДОСТАТОЧЕН —
    // хвостовая аннотация `: type` НЕ потребляется (следующие за термом токены принадлежат другому
    // объявлению; напр. `@_PRAGMA_TRY_CLOSE_(...)` в try-теле не должен поглощать `: Type` идущего
    // следом типизированного локаля). Возвращает число потреблённых токенов буфера.

    std::string source = buffer[offset]->toString();
    offset++;
    size_t skip = SkipBrackets(buffer, offset);

    if (skip) {
        for (size_t i = 0; i < skip; i++) {
            if (buffer[offset + i]) {
                source += buffer[offset + i]->toString();
            }
        }
        offset += skip;
    }

    result = ParseTerm(source.c_str(), ctx, pragma_enable, macro_expand);
    return offset;
}

TermPtr Parser::CheckModuleTerm(const TermPtr& term) {
    if (!utils::isModuleName(term->getText())) {
        return term;
    }
    // MODULE-терм — только сайт импорта `\path(...)`; `m_right` на MODULE-терме не производится
    // (модуль не является префиксом разрешения имён).
    const std::optional<ModulePath> parsedPath = ModulePath::parse(term->getText());
    if (!parsedPath.has_value() || (!parsedPath->isAnchored() && !isValidModuleLogicalName(term->getText()))) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::InvalidModule, term->m_mapperRange);
        return term; // не обрабатываем невалидное имя модуля (ошибка уже записана)
    }
    if (!m_expand_module) {
        return term;
    }
    if (term->isCall()) {
        // Загрузка модуля: \module(func) - рекурсивный вызов парсера. Индекс загруженного
        // модуля переносится в MODULE-терм: AST модуля конвертируется ОДИН раз, Term-тело
        // сайту импорта не нужно. Зависимость парсера - только узкий ModuleResolver.
        ModuleResolver* resolver = m_ctx.moduleResolver();
        EXPECT(resolver != nullptr && "parser: module resolver is not set (Pipeline must inject ModuleLoader)");
        const std::vector<ModuleIndex> indices = resolver->resolveModules(term->getText(), term->m_mapperRange);
        if (indices.empty()) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::ModuleResolved, term->m_mapperRange, term->getText());
        }
        term->m_moduleIndices = std::move(indices);
        term->m_sequence.clear();
    } else {
        // Обращение \module::var - не грузим, а проверяем факт загрузки модуля.
        ModuleResolver* resolver = m_ctx.moduleResolver();
        EXPECT(resolver != nullptr && "parser: module resolver is not set (Pipeline must inject ModuleLoader)");
        if (!resolver->isModuleLoaded(term->getText())) {
            reportModuleNotLoaded(m_ctx.diag(), term->m_mapperRange, term->getText());
        }
    }
    return term;
}

parser::token_type Parser::GetNextToken(TermPtr* yylval) {

    parser::token_type result;

    DEBUG_ASSERT(yylval);

    // Отложенная generic-ошибка выводится на первом реальном токене после восстановления:
    // если специфическое recovery-правило (digits -> TypedLiteralParen) её погасило — pending пуст.
    flushPendingSyntaxError();

    /*
     * Новая логика работы парсера.
     *
     * Термины считываются из лексера до символа ';' или до конца файла.
     * Каждый термин буфера проверяется на макрос и если находится - заменяется.
     * Для обычного макроса просто заменяются токены и тела макроса,
     * а для текстового макроса используется отдельный буфер до завершения работы лексичсекского анализатора,
     * после чего этот буфер вставляется на место макроса в основонм бефере данных.
     * После обработки всего буфера его элеменеты передаются в парсер для обработки.
     */

    parser::token_type type;
    bool lexer_complete;

go_parse_string:

    TermPtr term;

    if (m_macro_analisys_buff.empty()) {

        // Граница оператора: буфер анализа пуст - сбрасываем счётчик суммарных раскрытий макросов
        // и флаг отчёта о рекурсии, чтобы самовоспроизведение в пределах одного оператора не
        // накапливалось между операторами.
        m_macro_expansion_total = 0;
        m_macro_recursion_reported = false;
        // Граница оператора: история токенов для защиты `%`-имени тоже сбрасывается.
        m_prev_emitted = TermID::END;
        m_prev_prev_emitted = TermID::END;
        m_native_name_protected = false;

        lexer_complete = false;

        while (!m_is_lexer_complete) {

            term = Term::Create(TermID::END, "");
            {
                type = lexer->lex(&term);
            }

            // Коллбек для внешнего потребителя (напр. форматтера): сырой терм до раскрытия
            // макроса. Вызывается для каждого raw-токена, читаемого лексером (в т.ч. внутри
            // макроопределений и буферных); парсер продолжает работу как обычно.
            if (on_token) {
                on_token(*term);
            }

            DEBUG_ASSERT(type == term->m_lexer_type);

            // Распознавание маркерных макросов по имени (тело = ровно одна framing-лексема).
            // Выполняем закреплённое за токеном действие (переключение состояния лексера),
            // эмитированный MACRO_SEQ/MACRO_DEL отдаём обычным веткам ниже; если токен не
            // нужен (например, вход в текстовое тело) - продолжаем лексинг.
            // Голой NAME-маркер распознаём везде, КРОМЕ первого терма фазы сбора имени нового
            // определения (`@@ имя @@ …`): первый терм - имя самого макроса (маркером не считается),
            // иначе маркер с совпадающим именем ломает счётчик @@ (ложная "Nested '@@'"),
            // а собранный терм макроса остаётся без имени (см. CheckMacro). Но как только сигнатура
            // уже содержит термы (не-первый терм), голой NAME-маркер допустим: так
            // `@macro assert( $cond ) macro_body` открывает тело через `macro_body`/`macro_end`
            // БЕЗ '@' (макрос раскрывается и с сигнатурой @, и без неё).
            const bool in_macro_name_phase = lexer->m_macro_body && !lexer->m_macro_body->m_right;
            const bool bare_marker_ok = !in_macro_name_phase || (lexer->m_macro_body && !lexer->m_macro_body->m_sequence.empty());
            if (m_macro && (term->getTermID() == TermID::MACRO || (term->getTermID() == TermID::NAME && bare_marker_ok))) {
                const TermID marker = m_macro->MarkerToken(term->getText());
                if (marker != TermID::END) {
                    TermPtr out;
                    bool emitted = false;
                    if (marker == TermID::MACRO_LEXEME) {
                        emitted = lexer->macroSeqAction(out);
                    } else if (marker == TermID::MACRO_STR_LEXEME) {
                        emitted = lexer->macroStrAction(out);
                    } else if (marker == TermID::MACRO_DEL_LEXEME) {
                        emitted = lexer->macroDelAction(out);
                    }
                    if (emitted && out) {
                        term = std::move(out);
                        // Важно: тип токена тоже меняется (MACRO -> MACRO_SEQ/MACRO_DEL),
                        // иначе read-цикл не попадёт в ветки обработки маркеров и просто
                        // положит открывающий токен в буфер.
                        type = term->m_lexer_type;
                    } else {
                        continue;
                    }
                }
            }

            // Раскрытие предопределённых макросов внутри C++-вставки {% ... %} (наравне с
            // переменными): содержимое вставки - единый EMBED-токен, поэтому `@_..._` внутри
            // него не проходит обычный поток токенов. Раскрываем прямо в тексте вставки.
            if (term->getTermID() == TermID::EMBED) {
                std::string embedText(term->getText());
                m_predef.expandEmbedPredefMacros(embedText, term->m_mapperRange);
                term->setTextOwned(std::move(embedText));
            }

            if (type == parser::token_type::END) {
                m_is_lexer_complete = true;
            } else if (lexer->m_macro_body) {
                // Внутри определения макроса (открыто через `@@`).
                if (lexer->m_macro_body->m_right) {
                    // Фаза seq-тела: собираем тело.
                    if (type == parser::token_type::MACRO_DEL) {
                        // Универсальный терминатор `@@@@` - финализируем макрос.
                        lexer->m_macro_body->m_right->m_mapperRange.end = term->m_mapperRange.begin;
                        term.swap(lexer->m_macro_body);
                        lexer->m_macro_body = nullptr;
                    } else {
                        lexer->m_macro_body->m_right->m_sequence.push_back(term);
                        continue;
                    }
                } else {
                    // Фаза имени: собираем сигнатуру (последовательность термов).
                    if (type == parser::token_type::MACRO_SEQ) {
                        // Закрытие имени -> открытие seq-тела.
                        lexer->m_macro_body->m_right = Term::Create(TermID::MACRO_SEQ, "@@", term->m_mapperRange);
                        // Совместимость: имя также в m_left (MACRO_SEQ со сигнатурой в m_sequence).
                        lexer->m_macro_body->m_left = Term::Create(TermID::MACRO_SEQ, "@@", term->m_mapperRange);
                        lexer->m_macro_body->m_left->m_sequence = lexer->m_macro_body->m_sequence;
                        continue;
                    } else if (type == parser::token_type::MACRO_STR) {
                        // Текстовое тело готово: m_right = MACRO_STR, финализируем макрос.
                        lexer->m_macro_body->m_right = term;
                        // Совместимость: имя также в m_left (MACRO_SEQ со сигнатурой в m_sequence).
                        lexer->m_macro_body->m_left = Term::Create(TermID::MACRO_SEQ, "@@", term->m_mapperRange);
                        lexer->m_macro_body->m_left->m_sequence = lexer->m_macro_body->m_sequence;
                        term.swap(lexer->m_macro_body);
                        lexer->m_macro_body = nullptr;
                    } else if (type == parser::token_type::MACRO_DEL) {
                        // Удаление макроса: `@@ имя @@@@`. Оформляем собранное имя в MACRO_DEL-терм.
                        if (lexer->m_macro_body->m_sequence.empty()) {
                            m_ctx.diag().reportError(trust::syntax::ErrorId::EmptyMacro, term->m_mapperRange);
                            lexer->m_macro_body = nullptr;
                            continue;
                        }
                        term->m_sequence.swap(lexer->m_macro_body->m_sequence);
                        term->m_mapperRange.begin = lexer->m_macro_body->m_mapperRange.begin;
                        lexer->m_macro_body = nullptr;
                        // term (MACRO_DEL с именем в m_sequence) уходит в буфер -> RemoveMacro.
                    } else {
                        lexer->m_macro_body->m_sequence.push_back(term);
                        continue;
                    }
                }
            } else if (type == parser::token_type::MACRO_SEQ) {
                // Открывающий @@ - начало определения макроса.
                lexer->m_macro_body = term;
                continue;
            }

            m_macro_analisys_buff.push_back(term);
            if (term->getTermID() == TermID::SEMICOLON) {
                lexer_complete = true;
                break;
            }
        }

        if (lexer->m_macro_del || lexer->m_macro_body || lexer->m_macro_count) {
            lexer->m_macro_del = 0;
            lexer->m_macro_count = 0;
            lexer->m_inMacroSeq = false;
            reportIncompleteMacro(term);
            lexer->m_macro_body = nullptr;
        }
    }

    TermPtr pragma;
    while (lexer->m_macro_count == 0 && !m_macro_analisys_buff.empty()) {

        // Внутри скобок атрибута `@[ ... @]` макро-имена НЕ раскрываются: содержимое атрибута
        // (имя + параметры-литералы) - это не код, макросы в нём запрещены. Имя встроенного
        // атрибута может совпадать с именем keyword-макроса (напр. func_const) - раскрытие такого
        // имени дало бы бесконечную рекурсию. Явный `@`-макрос внутри атрибута - ошибка.
        if (m_in_attr) {
            if (m_macro_analisys_buff[0]->getTermID() == TermID::MACRO) {
                const auto& t = m_macro_analisys_buff[0];
                m_ctx.diag().reportError(trust::syntax::ErrorId::MacroInAttribute, t->m_mapperRange, t->getText());
            }
            break;
        }

        if (m_enable_pragma) {

            // @_CHECK_AREA_(...) - встроенный контекст-макрос-маркер ограничения области:
            // захватываем аргументы ДО раскрытия/прагм (иначе expandPredefMacro заштамповал бы
            // его как контекст-макрос, а прагма-ветка съела бы как «unknown pragma»).
            if (m_pragma.evalCheckArea(m_macro_analisys_buff)) {
                continue;
            }

            // @_DEBUG_/@_DEBUG_SCOPE_(...) - встроенные системные макросы отладочного вывода:
            // захватываем аргументы ДО раскрытия (иначе expandPredefMacro заштамповал бы их как
            // контекст-макросы). В release-сборке компилятора вызов стирается + предупреждение.
            if (m_pragma.evalDebug(m_macro_analisys_buff)) {
                continue;
            }

            m_predef.expandPredefMacro(m_macro_analisys_buff[0]);

            // Обработка команд парсера @_PRAGMA ... _
            if (m_pragma.pragmaCheck(m_macro_analisys_buff[0])) {

                // @_OPTION_TRUE_/@_OPTION_FALSE_: «сырое» содержимое без пре-парсинга.
                if (m_pragma.evalOptionTrueFalseRaw(m_macro_analisys_buff)) {
                    continue;
                }
                // @_OPTION_SWITCH_: N-арный выбор по значению (ветки могут быть ``...``).
                if (m_pragma.evalOptionSwitchRaw(m_macro_analisys_buff)) {
                    continue;
                }
                // @_OPTION_IIF_ с ветками-последовательностями ``...`` (иначе - штатный путь).
                if (m_pragma.evalOptionIIfRaw(m_macro_analisys_buff)) {
                    continue;
                }

                size_t size;
                size = Parser::ParseTerm(pragma, m_macro_analisys_buff, m_ctx, 0, false);

                DEBUG_ASSERT(size);
                DEBUG_ASSERT(pragma);

                m_macro_analisys_buff.erase(m_macro_analisys_buff.begin(), m_macro_analisys_buff.begin() + size);

                m_pragma.pragmaEval(pragma, m_macro_analisys_buff);
                // @_PRAGMA_TRY_CLOSE_: финальная '}' try-блока станет закрывающим (TRY_*_END).
                // Открытие вложенного try: просто пушим новый кадр (стек LIFO). Глубину внешних
                // кадров увеличивает сам '{'/'{|' try-begin (см. обработку ниже).
                if (m_pragma.tryClose() != parser::token_type::END) {
                    m_pendingTryClose.push_back({m_pragma.tryClose(), 0});
                    m_pragma.clearTryClose();
                }
                continue;
            }
        }

        // Обработка команды проверки следующего токена @_PRAGMA_EXPECTED_: следующий токен
        // должен быть одним из перечисленных строковых представлений. Одноразовая проверка -
        // после первой (совпадение или нет) список очищается, чтобы не дублировать диагностику.
        if (!m_pragma.expected().empty()) {
            const std::string_view found = m_macro_analisys_buff[0]->getText();
            const auto& expected = m_pragma.expected();
            bool matched = false;
            for (const auto& exp : expected) {
                if (exp == found) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                std::string exp_str;
                for (size_t i = 0; i < expected.size(); ++i) {
                    if (i) {
                        exp_str += ", ";
                    }
                    exp_str += "'" + expected[i] + "'";
                }
                m_ctx.diag().reportError(trust::syntax::ErrorId::UnexpectedToken, m_macro_analisys_buff[0]->m_mapperRange, exp_str, found);
            }
            m_pragma.clearExpected();
        }

        if (m_no_macro) {
            m_no_macro = false;
            break;
        }

        switch (ExpandTermMacro(*this)) {
        case ExpandMacroResult::Continue:;
            continue;
        case ExpandMacroResult::Goto:;
            goto go_parse_string;
        default:
            break;
        };

        break;
    }

    if (!m_macro_analisys_buff.empty()) {

        TermPtr current = m_macro_analisys_buff.at(0);

        // @_PRAGMA_TRY_CLOSE_: финальная '}' try-блока (глубина вложенности 0) → TRY_*_END.
        // Вложенные '{'/'{|' открывают вложенный блок (увеличивают глубину ВСЕХ
        // активных кадров), соответствующие '}' её уменьшают; финальная '}' верхнего кадра
        // (depth==0) конвертируется в его endToken и снимает кадр, попутно закрывая try-begin
        // ({|) во внешних кадрах (компенсируя им -1).
        applyTryCloseConversion(current);

        result = current->m_lexer_type;
        m_recent.set(current->m_mapperRange);

        // Начало нового выражения после границы (`;`/`{`/`}`/`(`/`,`/`=`/`:=`): нужно для fix-it
        // составного битового присваивания (`a |= b` → `a = a .|. b`, текст LHS из источника).
        if (isExprBoundary(m_prev_emitted)) {
            m_expr_begin = current->m_mapperRange.begin;
        }

        emitPostLex(current);

        // Отслеживаем вход/выход из атрибута `@[ ... @]` (равнозначно `@[ ... ]`), чтобы не
        // раскрывать макросы внутри. Лексер отдаёт закрытие ОБОИХ вариантов как ATTR_COMPLETE
        // (см. lexer.l: `@]` и `]` при нулевой глубине скобок внутри атрибута).
        if (current->getTermID() == TermID::ATTRIBUTE) {
            m_in_attr = true;
        } else if (current->getTermID() == TermID::ATTR_COMPLETE) {
            m_in_attr = false;
        }

        m_prev_prev_emitted = m_prev_emitted;
        m_prev_emitted = current->getTermID();
        if (m_native_name_protected && m_prev_emitted != TermID::NAME && m_prev_emitted != TermID::NAMESPACE) {
            m_native_name_protected = false; // цепочка `%a::b` завершена
        }

        *yylval = std::move(current);
        m_macro_analisys_buff.erase(m_macro_analisys_buff.begin());
        return result;
    }

    m_recent.setEndOfLast();

    *yylval = nullptr;

    return parser::token_type::END;
}

} // namespace trust
