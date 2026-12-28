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
#include <cctype>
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

TermPtr Parser::makeBinaryTerm(TermPtr op, TermPtr left, TermPtr right) {
    EXPECT(op && left && right && "makeBinaryTerm: null operand");
    op->AppendLeft(std::move(left));
    op->AppendRight(std::move(right));
    return op;
}

TermPtr Parser::withAttrs(TermPtr term, const TermPtr& attr) {
    EXPECT(term && attr && "withAttrs: null term/attr");
    mergeAttrs(term, attr);
    return term;
}

TermPtr Parser::applyOptional(TermPtr name, const TermPtr& marker, const TermPtr& type) {
    EXPECT(name && marker && "applyOptional: null name/marker");
    appendOptionalMarker(name, marker);
    if (type) {
        name->m_type = type;
        if (!type->m_mapperRange.end.isInvalid()) {
            name->m_mapperRange.end = type->m_mapperRange.end;
        }
    } else if (!marker->m_mapperRange.end.isInvalid()) {
        name->m_mapperRange.end = marker->m_mapperRange.end;
    }
    return name;
}

TermPtr Parser::joinQualified(TermPtr prefix, TermPtr ns, TermPtr part) {
    EXPECT(prefix && ns && part && "joinQualified: null component");
    part->AppendLeft(ns);
    ns->AppendLeft(prefix);
    return part;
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
    // элемент списка: позиционная связка запрещена [fact.no-ordinal-coupling]).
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

TermPtr Parser::appendTypeSetMemberSet(TermPtr set, const TermPtr& memberSet) {
    EXPECT(memberSet && memberSet->getTermID() == TermID::TYPE_SET && !memberSet->m_sequence.empty() && "appendTypeSetMemberSet: expected a one-member set");
    TermPtr member = memberSet->m_sequence.front();
    EXPECT(member && member->getTermID() == TermID::ARGUMENT && "appendTypeSetMemberSet: expected an ARGUMENT member");
    TermPtr result = set;
    if (!result || result->getTermID() != TermID::TYPE_SET) {
        result = createTypeSet(nullptr, set);
    }
    result->m_sequence.push_back(member);
    if (!member->m_mapperRange.isInvalid()) {
        result->m_mapperRange.end = member->m_mapperRange.end;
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
    m_braceIsClassBody.clear();
    m_pendingClassBody = false;
    m_suppressErrorLine = 0;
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

void RecentTokens::set(const TermPtr& t) noexcept {
    prev = cur;
    prevTerm = curTerm;
    cur = t ? t->m_mapperRange : trust::MapperRange{};
    curTerm = t;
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
    } else if (!prev.end.isInvalid()) {
        // Синтетический lookahead (например, MACRO_CONTEXT/раскрытый макрос) не имеет позиции,
        // но предыдущий токен есть: показываем точку сразу после него ([diag.expansion-provenance]/[diag.single-model]).
        r = trust::MapperRange(prev.end, prev.end);
    } else if (!prev.begin.isInvalid()) {
        r = trust::MapperRange(prev.begin, prev.begin);
    }
    return r;
}

namespace {

/// Символ исходника в позиции `loc` (1-based offset; 0 — нет символа).
char sourceCharAt(const trust::ParserServices& ctx, trust::MapperLocation loc) {
    if (loc.isInvalid()) {
        return '\0';
    }
    const std::string_view text = ctx.source().source(loc);
    const size_t idx = static_cast<size_t>(loc.offset()) - 1;
    return idx < text.size() ? text[idx] : '\0';
}

/// Индекс (0-based) из MapperLocation, если локация валидна в файле.
size_t sourceIndex(trust::MapperLocation loc) {
    return loc.isInvalid() ? static_cast<size_t>(-1) : static_cast<size_t>(loc.offset()) - 1;
}

} // namespace

void Parser::error(const std::string& m) {
    // Путь error(syntax_error): прямой generic-отчёт. Синтаксические ошибки bison идут через
    // reportSyntaxError (parse.error custom) — там выбор диагностики идёт по ТОКЕНАМ, не по тексту.
    const auto r = m_recent.syntaxErrorRange(m_ctx);
    m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, r, m);
}

void trust::parser::report_syntax_error(const context& yyctx) const {
    driver.reportSyntaxError(yyctx);
}

// Ожидаемые токены состояния bison: запрос размера (nullptr) + заполнение (без молчаливого обрезания).
static std::vector<trust::parser::symbol_kind_type> collectExpectedTokens(const trust::parser::context& yyctx) {
    std::vector<trust::parser::symbol_kind_type> out;
    const int count = yyctx.expected_tokens(nullptr, 0);
    if (count <= 0) {
        return out;
    }
    out.resize(static_cast<size_t>(count));
    const int filled = yyctx.expected_tokens(out.data(), count);
    if (filled <= 0) {
        out.clear();
    } else if (filled < count) {
        out.resize(static_cast<size_t>(filled));
    }
    return out;
}

std::string Parser::buildSyntaxErrorMessage(const trust::parser::context& yyctx) const {
    if (yyctx.token() == trust::parser::symbol_kind::S_YYEMPTY) {
        return "syntax error";
    }
    std::string msg = "syntax error, unexpected ";
    msg += trust::parser::symbol_name(yyctx.token());
    const auto expected = collectExpectedTokens(yyctx);
    if (!expected.empty()) {
        msg += ", expecting ";
        for (std::size_t i = 0; i < expected.size(); ++i) {
            if (i != 0) {
                msg += " or ";
            }
            msg += trust::parser::symbol_name(expected[i]);
        }
    }
    return msg;
}

bool Parser::expectedContains(const std::vector<trust::parser::symbol_kind_type>& expected, trust::parser::symbol_kind_type want) {
    return std::find(expected.begin(), expected.end(), want) != expected.end();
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

void Parser::reportSyntaxErrorWithFixit(trust::syntax::ErrorId id, const MapperRange& range, const MapperRange& fixRange, const std::string& replacement) {
    DiagnosticEntry* entry = m_ctx.diag().reportError(id, range);
    if (entry != nullptr && !fixRange.isInvalid() && !replacement.empty()) {
        m_ctx.diag().fixit(entry, fixRange, replacement);
    }
}

bool Parser::acceptSyntaxErrorRange(const MapperRange& r) {
    // Каскад в одной точке (Bison может вызвать report_syntax_error несколько раз до восстановления) -
    // не дублируем диагностику с тем же диапазоном подряд.
    if (m_lastSyntaxErrorRange && *m_lastSyntaxErrorRange == r) {
        return false;
    }
    // Предыдущая отложенная (иной диапазон) ошибка выводится: её специфического заменителя не будет.
    flushPendingSyntaxError();
    m_lastSyntaxErrorRange = r;
    return true;
}

bool Parser::reportMacroIdentifierSyntaxError(const trust::parser::context& yyctx, const MapperRange&) {
    using SymbolKind = trust::parser::symbol_kind;
    const trust::parser::symbol_kind_type tok = yyctx.token();
    const trust::TermPtr& lookahead = yyctx.lookahead().value;
    // Синтетический токен раскрытия макроса в начале оператора (`~~` из `has`) может не иметь
    // диапазона, тогда провенанс-цепочка по нему недоступна: читаем имя макроса из исходника
    // сразу после предыдущего токена (граница оператора) и проверяем, что это имя макроса.
    if ((!lookahead || lookahead->m_mapperRange.begin.isInvalid()) && tok == SymbolKind::S_OPERATOR_DUCK && m_macro != nullptr &&
        !m_recent.prev.end.isInvalid()) {
        const std::string_view src = m_ctx.source().source(m_recent.prev.end);
        const size_t from = sourceIndex(m_recent.prev.end);
        size_t p = from;
        while (p < src.size() && (src[p] == ' ' || src[p] == '\t' || src[p] == '\r' || src[p] == '\n')) {
            ++p;
        }
        const size_t wordStart = p;
        while (p < src.size() && (std::isalnum(static_cast<unsigned char>(src[p])) != 0 || src[p] == '_')) {
            ++p;
        }
        if (p > wordStart) {
            const std::string_view word = src.substr(wordStart, p - wordStart);
            std::string macroName(word);
            if (m_macro->FindMacroList(macroName) == nullptr) {
                macroName = "@" + macroName;
            }
            if (m_macro->FindMacroList(macroName) != nullptr) {
                const MapperLocation begin = m_recent.prev.end.inc(wordStart - from);
                const MapperRange range{begin, begin.inc(word.size())};
                const std::string_view bare = utils::stripMacroSigil(macroName);
                reportMacroNameAsIdentifier(range, macroName, bare);
                return true;
            }
        }
    }
    if (lookahead == nullptr || lookahead->m_mapperRange.begin.isInvalid()) {
        return false;
    }
    // Имя макроса (DSL-ключевого или пользовательского), использованное как идентификатор:
    // макро-раскрытие произошло до грамматики и дало неожиданный токен в позиции имени.
    // Провенанс раскрытия (`expansionChain`) даёт исходное слово-имя и его диапазон; это
    // работает для ЛЮБОГО макроса, а не только для списка DSL-keywords (dot-сигил `.name`
    // защищён на лексическом уровне и сюда не попадает).
    if ((expectedContains(collectExpectedTokens(yyctx), SymbolKind::S_SEMICOLON) && tok != SymbolKind::S_OPERATOR_DUCK) || tok == SymbolKind::S_NAME ||
        tok == SymbolKind::S_DOTNAME || tok == SymbolKind::S_SYSTEM_NAME) {
        return false;
    }
    const std::vector<trust::ExpansionFrame> frames = m_ctx.source().macroExpansionChain(lookahead->m_mapperRange);
    if (frames.empty()) {
        return false;
    }
    const std::string_view bare = utils::stripMacroSigil(frames.back().name);
    reportMacroNameAsIdentifier(lookahead->m_mapperRange, frames.back().name, bare);
    return true;
}

void Parser::reportMacroNameAsIdentifier(const MapperRange& range, std::string_view macroName, std::string_view bare) {
    const bool dslKeyword = !bare.empty() && m_macro != nullptr && m_macro->isBaseScopeGroup(bare);
    const bool classMember = inClassMemberList();
    const std::string context = classMember ? " or use the dot-sigil form ('." + std::string(bare) + "') for a member/field" : std::string();
    DiagnosticEntry* entry = dslKeyword ? m_ctx.diag().reportError(trust::syntax::ErrorId::DslKeywordUsedAsIdentifier, range, bare, context)
                                        : m_ctx.diag().reportError(trust::syntax::ErrorId::MacroNameUsedAsIdentifier, range, macroName, bare);
    if (dslKeyword && entry != nullptr) {
        if (classMember) {
            m_ctx.diag().reportNote(range,
                                    "macro '{}' belongs to the base DSL scope (@stdlib/dsl); use the dot-sigil form '.{}' for a member/field "
                                    "or rename the declaration",
                                    bare, bare);
        } else {
            m_ctx.diag().reportNote(range,
                                    "macro '{}' belongs to the base DSL scope (@stdlib/dsl); rename the declaration (e.g. add a prefix/suffix; for a local "
                                    "variable the '$' sigil such as '${}' is also available)",
                                    bare, bare);
        }
    }
    if (entry != nullptr && !bare.empty() && classMember) {
        m_ctx.diag().fixit(entry, range, "." + std::string(bare));
    }
    // Корневая причина диагностирована: каскадные синтаксические ошибки на той же строке исходника
    // (например, на `}` тела ошибочно объявленного метода) подавляем.
    m_suppressErrorLine = m_ctx.source().lineColumn(range.begin).line;
}

bool Parser::inClassMemberList() const noexcept {
    return !m_braceIsClassBody.empty() && m_braceIsClassBody.back();
}

bool Parser::reportUnsupportedConstructSyntaxError(const trust::parser::context& yyctx, const MapperRange& r) {
    // Неподдерживаемые/переформулированные конструкции: специализированная диагностика вместо
    // голого syntax error. `for`/`case`/`default` разбираются как имена, поэтому ошибка приходит
    // на следующем токене - слово берём из токена (RecentTokens), а не из текста исходника.
    const std::string_view prevWord = m_recent.prevTerm ? std::string_view(m_recent.prevTerm->getText()) : std::string_view{};
    const std::string_view la = yyctx.lookahead().value ? std::string_view(yyctx.lookahead().value->getText()) : std::string_view{};
    if (prevWord == "for" || la == "for") {
        m_ctx.diag().reportError(trust::syntax::ErrorId::UnsupportedForLoop, r);
        return true;
    }
    // `case`/`default` в braced-неверной форме уже диагностированы макропроцессором
    // (`SwitchBranchSyntax`); не дублируем каскадом парсера.
    if (prevWord == "case" || prevWord == "default") {
        return true;
    }
    return false;
}

void Parser::reportSyntaxError(const trust::parser::context& yyctx) {
    // Позиция ошибки - из токенов, реально потреблённых bison (RecentTokens), а не из flex-курсора,
    // который при упреждающей буферизации «убегает» вперёд. Невалидный диапазон не отбрасывает
    // диагностику: она выводится без локации.
    const auto r = m_recent.syntaxErrorRange(m_ctx);
    if (m_suppressErrorLine != 0) {
        const std::size_t line = !r.begin.isInvalid() ? m_ctx.source().lineColumn(r.begin).line
                                                      : (!m_recent.cur.begin.isInvalid() ? m_ctx.source().lineColumn(m_recent.cur.begin).line : 0);
        // Корневая ошибка `macro-as-identifier` ломает раскрытие объявления: каскадный generic
        // syntax error приходит на следующей строке тела (`return ...;`/`}`); подавляем окно
        // из двух строк, не скрывая последующие самостоятельные ошибки.
        if (line >= m_suppressErrorLine && line <= m_suppressErrorLine + 1) {
            return;
        }
        m_suppressErrorLine = 0;
    }
    if (!acceptSyntaxErrorRange(r)) {
        return;
    }
    const auto expected = collectExpectedTokens(yyctx);
    if (reportMacroIdentifierSyntaxError(yyctx, r) || reportUnsupportedConstructSyntaxError(yyctx, r) || reportTokenShapeSyntaxError(yyctx, r, expected)) {
        return;
    }
    // Дефер: generic выводится только если специфическое recovery-правило (digits -> TypedLiteralParen)
    // его не заменит (см. reportTypedLiteralCompareNeedsParens). Сообщение собирается из структурного
    // контекста токенов (lookahead + ожидаемые), а не разбором строки bison.
    m_pendingSyntaxError = PendingSyntaxError{r, buildSyntaxErrorMessage(yyctx)};
}

bool Parser::reportTokenShapeSyntaxError(const trust::parser::context& yyctx, const MapperRange& r,
                                         const std::vector<trust::parser::symbol_kind_type>& expected) {
    using SymbolKind = trust::parser::symbol_kind;
    const trust::parser::symbol_kind_type tok = yyctx.token();
    // C++-привычка `// comment`: в TrustLang `//` — целочисленное деление (не комментарий).
    // Адресная диагностика вместо каскада «unexpected OPERATOR_DIV» на следующем токене.
    if (tok == SymbolKind::S_OPERATOR_DIV) {
        const MapperRange fixRange = !m_recent.cur.begin.isInvalid() ? m_recent.cur : r;
        reportSyntaxErrorWithFixit(trust::syntax::ErrorId::CppLineComment, r, fixRange, "#");
        return true;
    }
    // Вложенный тип в теле класса объявляется с ведущим `:` (`:Type ::= ...;`).
    if (tok == SymbolKind::S_CREATE_TYPE && (expectedContains(expected, SymbolKind::S_TRUST_BEGIN) || expectedContains(expected, SymbolKind::S_CREATE_NAME) ||
                                             expectedContains(expected, SymbolKind::S_APPEND))) {
        const MapperRange hintRange = !m_recent.prev.begin.isInvalid() ? MapperRange(m_recent.prev.begin, m_recent.prev.end) : r;
        const MapperRange fixRange = !m_recent.prev.begin.isInvalid() ? MapperRange(m_recent.prev.begin, m_recent.prev.begin) : MapperRange{};
        reportSyntaxErrorWithFixit(trust::syntax::ErrorId::NestedTypeNeedsColon, hintRange, fixRange, ":");
        return true;
    }
    // `?` вне допустимой позиции. Если парсер ждёт НЕ начало объявления/типа (CREATE_TYPE/CREATE_NAME/
    // TRUST_BEGIN/APPEND), а продолжение выражения, то это C++-тернарник `cond ? a : b` — специализированная
    // подсказка про `if/else`. В позиции ТИПА (возврат/алиас/cast) — опечатка optional-маркера.
    if (tok == SymbolKind::S_OPTIONAL) {
        const bool declarationExpected = expectedContains(expected, SymbolKind::S_CREATE_TYPE) || expectedContains(expected, SymbolKind::S_CREATE_NAME) ||
                                         expectedContains(expected, SymbolKind::S_TRUST_BEGIN) || expectedContains(expected, SymbolKind::S_APPEND);
        if (!declarationExpected) {
            // Точная позиция `?` — из семантического значения lookahead (TermPtr). Для токена,
            // синтезированного макросом (напр. `return cond ? a : b`), диапазон невалиден — тогда
            // диагностика выводится без локации (ограничение макро-раскрытия).
            const trust::TermPtr& lookahead = yyctx.lookahead().value;
            const MapperRange where = (lookahead != nullptr && !lookahead->m_mapperRange.isInvalid()) ? lookahead->m_mapperRange
                                      : (!r.isInvalid())                                              ? r
                                      : (!m_recent.prev.end.isInvalid())                              ? MapperRange::point(m_recent.prev.end)
                                                                                                      : r;
            m_ctx.diag().reportError(trust::syntax::ErrorId::TernaryConditionalUnsupported, where);
            return true;
        }
        m_ctx.diag().reportError(trust::syntax::ErrorId::OptionalInTypePosition, r);
        return true;
    }
    // Токен MACRO_CONTEXT на месте оператора означает пропущенный `;` после DSL-конструкции
    // (if/else, while, match, try). Точное сообщение + fixit вставки `;` в конец предыдущего токена.
    if (tok == SymbolKind::S_MACRO_CONTEXT) {
        const MapperRange fixRange = !m_recent.prev.end.isInvalid() ? MapperRange(m_recent.prev.end, m_recent.prev.end) : MapperRange{};
        reportSyntaxErrorWithFixit(trust::syntax::ErrorId::SemicolonAfterDsl, r, fixRange, ";");
        return true;
    }
    // `[] =` (пробел между `[]` и `=`): оператор наращивания — единый токен `[]=`.
    // Диагностика + fix-it замены диапазона `[ ... ] ... =` на `[]=`.
    if (tok == SymbolKind::S_RBRACKET && sourceCharAt(m_ctx, m_recent.prev.begin) == '[') {
        const std::string_view text = m_ctx.source().source(m_recent.prev.begin);
        const size_t from = sourceIndex(m_recent.prev.begin);
        size_t p = from;
        while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
            ++p;
        }
        if (p < text.size() && text[p] == '[') {
            ++p;
            while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
                ++p;
            }
            if (p < text.size() && text[p] == ']') {
                ++p;
                while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
                    ++p;
                }
                if (p < text.size() && text[p] == '=' && from != static_cast<size_t>(-1)) {
                    reportSyntaxErrorWithFixit(trust::syntax::ErrorId::AppendOperatorSpacing, r,
                                               trust::MapperRange(m_recent.prev.begin, m_recent.prev.begin.inc(static_cast<uint32_t>(p - from + 1))), "[]=");
                    return true;
                }
            }
        }
    }

    // Натуральные сдвиги C++ (`<<`, `>>`) и опечатка `.<<.`.
    // `1 << 2`: первое `<` разобрано как сравнение, второе приходит как unexpected LT.
    if (tok == SymbolKind::S_LT && sourceCharAt(m_ctx, m_recent.prev.begin) == '<') {
        DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseShift, r, "<<", "'.<.'");
        if (entry != nullptr && !m_recent.cur.begin.isInvalid()) {
            m_ctx.diag().fixit(entry, trust::MapperRange(m_recent.prev.begin, m_recent.cur.begin.inc(1)), ".<.");
        }
        return true;
    }
    if (tok == SymbolKind::S_GT && sourceCharAt(m_ctx, m_recent.prev.begin) == '>') {
        m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseShift, r, ">>", "'.>>.' (arithmetic) or '.>.' (logical)");
        return true;
    }
    if (tok == SymbolKind::S_DOT && !m_recent.cur.begin.isInvalid()) {
        const std::string_view text = m_ctx.source().source(m_recent.cur.begin);
        const size_t idx = sourceIndex(m_recent.cur.begin);
        if (idx != static_cast<size_t>(-1) && idx + 3 <= text.size() && text.substr(idx, 3) == ".<<") {
            const size_t len = (idx + 3 < text.size() && text[idx + 3] == '.') ? 4 : 3;
            DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseShiftForm, r, std::string_view(text.substr(idx, len)));
            if (entry != nullptr) {
                m_ctx.diag().fixit(entry, trust::MapperRange(m_recent.cur.begin, m_recent.cur.begin.inc(static_cast<uint32_t>(len))), ".<.");
            }
            return true;
        }
    }
    // Пропущенная `;` после блока (`if`/`while`/`try`/`match`/тела/`Ns:: { ... }`): парсер ждёт
    // разделитель оператора, а предыдущий токен — закрывающая `}`. Одна адресная диагностика +
    // fix-it вставки `;` после `}` (fail-closed, без каскада в следующей строке).
    if (tok != SymbolKind::S_SEMICOLON && expectedContains(expected, SymbolKind::S_SEMICOLON) && !m_recent.prev.end.isInvalid()) {
        const std::string_view text = m_ctx.source().source(m_recent.prev.end);
        const size_t endIdx = m_recent.prev.end.offset() >= 2 ? static_cast<size_t>(m_recent.prev.end.offset()) - 1 : 0;
        const char before = (m_recent.prev.end.offset() >= 2 && endIdx - 1 < text.size()) ? text[endIdx - 1] : '\0';
        if (before == '}') {
            reportSyntaxErrorWithFixit(trust::syntax::ErrorId::StatementSemicolon, r, trust::MapperRange(m_recent.prev.end, m_recent.prev.end), ";");
            return true;
        }
    }
    // `[]`/`[x]` в позиции ЗНАЧЕНИЯ: bison ждёт `(…)` (список захватов лямбды). Типичная причина —
    // литерал массива БЕЗ завершающей запятой (§4.5). Точная диагностика вместо «expecting LPAREN»:
    // предыдущий токен — закрывающая `]`.
    const bool afterBracket = m_recent.prevTerm && m_recent.prevTerm->getTermID() == TermID::RBRACKET;
    if (afterBracket && (tok == SymbolKind::S_SEMICOLON || tok == SymbolKind::S_RBRACE) && expectedContains(expected, SymbolKind::S_LPAREN)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::ArrayLiteralNeedsComma, r);
        return true;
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
                return true;
            }
            DiagnosticEntry* entry = m_ctx.diag().reportError(trust::syntax::ErrorId::NaturalBitwiseForm, r, glyph, dotted);
            if (!m_recent.cur.begin.isInvalid()) {
                m_ctx.diag().fixit(entry, m_recent.cur, dotted);
            }
            return true;
        }
    }
    // Унарный `~` в позиции начала операнда — не битовое НЕ: пунктирная форма `.~.` (keyword
    // `bit_not`) ставится ПЕРЕД операндом; одиночный `~` — оператор номинальной проверки типа (`x ~ :T`).
    if (tok == SymbolKind::S_TILDE) {
        reportSyntaxErrorWithFixit(trust::syntax::ErrorId::NaturalBitwiseNot, r, m_recent.cur, ".~.");
        return true;
    }
    // Незавершённый член :Struct/:Class: состояние ждёт начало члена (CREATE_NAME/APPEND/TRUST_BEGIN),
    // а встречена `;` — участник объявлен как `name: Type := _;`, инициализатор `:= _` пропущен.
    // Fix-it вставляет `:= _` сразу после последнего корректного токена (конец типа).
    if (tok == SymbolKind::S_SEMICOLON && expectedContains(expected, SymbolKind::S_CREATE_NAME)) {
        const MapperRange fixRange = !m_recent.prev.end.isInvalid() ? MapperRange(m_recent.prev.end, m_recent.prev.end) : MapperRange{};
        reportSyntaxErrorWithFixit(trust::syntax::ErrorId::IncompleteMemberInitializer, r, fixRange, " := _");
        return true;
    }
    // Лишний модульный путь: состояние в конце оператора (ждёт END/SEMICOLON/DOCUMENT_INLINE), а встречен
    // MODULE. Частая причина — двойной разделитель в модульном пути: `\\group\\name()` вместо `\\group\name()`.
    if (tok == SymbolKind::S_MODULE && expectedContains(expected, SymbolKind::S_YYEOF)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::ModuleExtraPath, r);
        return true;
    }
    return false;
}

void Parser::flushPendingSyntaxError() {
    if (!m_pendingSyntaxError.has_value()) {
        return;
    }
    const PendingSyntaxError pending = std::move(*m_pendingSyntaxError);
    m_pendingSyntaxError.reset();
    m_ctx.diag().reportError(trust::syntax::ErrorId::ParserError, pending.range, pending.message);
}

void Parser::reportMoveDiscardOnly(const TermPtr& rhsName) {
    EXPECT(rhsName && "reportMoveDiscardOnly: null rhs name");
    m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxOnly, rhsName->m_mapperRange);
}

void Parser::reportTypeArgNoSigil(const TermPtr& name) {
    EXPECT(name && "reportTypeArgNoSigil: null type argument");
    const std::string text(name->getText());
    DiagnosticEntry* entry = m_ctx.diag().report(Severity::Warning, name->m_mapperRange, syntax::DiagId::TypeArgNoSigil,
                                                 "type argument '{}' without type sigil ':' - use ':{}'", text, text);
    if (entry != nullptr && !name->m_mapperRange.isInvalid()) {
        m_ctx.diag().fixit(entry, name->m_mapperRange, ":" + text);
    }
}

void Parser::reportBitwisePrefixOperator(const TermPtr& op) {
    EXPECT(op && "reportBitwisePrefixOperator: null operator");
    if (op->getText() == spell::kBitNot) {
        return;
    }
    m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxBitwise, op->m_mapperRange, op->getText());
}

void Parser::reportDivisionByOne(const TermPtr& lhs, const TermPtr& op, const TermPtr& rhs) {
    // Единая точка проверки «целое, делённое на литерал 1» (оба варианта правила `logical SLASH logical`).
    EXPECT(lhs && op && rhs && "reportDivisionByOne: null operand");
    if (lhs->getTermID() == TermID::INTEGER && rhs->getText() == "1") {
        m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxDo, op->m_mapperRange);
    }
}

void Parser::reportImplicitCapture(const TermPtr& marker) {
    EXPECT(marker && "reportImplicitCapture: null marker");
    m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxImplicit, marker->m_mapperRange);
}

void Parser::reportReferenceCapture(const TermPtr& marker) {
    EXPECT(marker && "reportReferenceCapture: null marker");
    m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxReference, marker->m_mapperRange);
}

void Parser::reportDirectLambdaCall(const TermPtr& lambda) {
    EXPECT(lambda && "reportDirectLambdaCall: null lambda");
    m_ctx.diag().reportError(trust::syntax::ErrorId::SyntaxDirectly, lambda->m_mapperRange);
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
    const std::string wrapped = "(" + std::string(literal->getText()) + std::string(type->getText()) + ")";
    reportSyntaxErrorWithFixit(trust::syntax::ErrorId::TypedLiteralParen, range, range, wrapped);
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
    if (!parsedPath.has_value() || (!parsedPath->isAnchored() && parsedPath->kind != ModulePath::Kind::File && !isValidModuleLogicalName(term->getText()))) {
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

                // ParseTerm пере-разбирает текст прагмы в синтетическом источнике «parselexem», поэтому
                // диапазон терма указывает туда, а не в исходник. Восстанавливаем РЕАЛЬНУЮ локацию вызова
                // по исходным токенам буфера: она нужна позиционным source-прагмам (@_OPTION_* — таблица
                // переходов ключуется локацией диагностики) и точности диагностик прагм.
                {
                    const MapperRange& firstRange = m_macro_analisys_buff[0]->m_mapperRange;
                    const MapperRange& lastRange = m_macro_analisys_buff[size - 1]->m_mapperRange;
                    if (!firstRange.begin.isInvalid() && !lastRange.end.isInvalid() && firstRange.begin.fileIdx() == lastRange.end.fileIdx()) {
                        pragma->m_mapperRange = MapperRange{firstRange.begin, lastRange.end};
                    } else if (!firstRange.begin.isInvalid()) {
                        pragma->m_mapperRange = firstRange;
                    }
                }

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

        const TermID current_id = current->getTermID();
        if (current_id == TermID::LBRACE) {
            m_braceIsClassBody.push_back(m_pendingClassBody);
            m_pendingClassBody = false;
        } else if (current_id == TermID::RBRACE) {
            if (!m_braceIsClassBody.empty()) {
                m_braceIsClassBody.pop_back();
            }
            m_pendingClassBody = false;
        } else if (current_id == TermID::SEMICOLON) {
            m_pendingClassBody = false;
        } else if (current_id == TermID::TYPE) {
            const std::string_view typeText = current->getText();
            if (typeText == ":Class" || typeText == ":Struct" || typeText == "Class" || typeText == "Struct") {
                m_pendingClassBody = true;
            }
        } else if (current_id == TermID::NAME) {
            const std::string_view nameText = current->getText();
            if ((nameText == "Class" || nameText == "Struct") && m_prev_emitted == TermID::COLON) {
                m_pendingClassBody = true;
            }
        } else if (current_id == TermID::NATIVE) {
            m_pendingClassBody = true;
        }

        result = current->m_lexer_type;
        m_recent.set(current);

        // Начало нового выражения после границы (`;`/`{`/`}`/`(`/`,`/`=`/`:=`): нужно для fix-it
        // составного битового присваивания (`a |= b` → `a = a .|. b`, текст LHS из источника).
        if (isExprBoundary(m_prev_emitted)) {
            m_expr_begin = current->m_mapperRange.begin;
        }

        emitPostLex(current);

        // Отслеживаем вход/выход из атрибута `@[ ... @]` (равнозначно `@[ ... @]`), чтобы не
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
