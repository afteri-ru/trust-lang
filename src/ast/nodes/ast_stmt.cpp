#include "ast/nodes/diag.hpp"

// Операторы AST: JumpStmt, ControlFlowStmt/IfStmt/WhileStmt/DoWhileStmt, MatchStmt,
// WithStmt, try/catch, синтетические узлы lowering и ErrorExpr, LabelRef, SemicolonStmt.
#include "ast/ast_nodes.hpp"
#include "ast/nodes/ast_helpers.hpp"
#include "ast/term_to_ast.hpp"
#include "ast/convert/term_to_ast_internal.hpp"
#include "ast/token_type.hpp"
#include "syntax/term/term.h"
#include "utils/error.hpp"
#include <optional>
#include <string>
#include <vector>
namespace trust {

namespace {
bool hasControlTransfer(const AstNodePtr& node) {
    if (!node) {
        return false;
    }
    switch (node->kind()) {
    case ParserToken::Kind::ReturnStmt:
    case ParserToken::Kind::ThrowStmt:
    case ParserToken::Kind::BreakStmt:
    case ParserToken::Kind::ContinueStmt:
        return true;
    case ParserToken::Kind::FuncDecl:
        return false;
    default:
        break;
    }
    for (const auto& child : node->children()) {
        if (hasControlTransfer(child)) {
            return true;
        }
    }
    return false;
}

/// Init-условие Term→AST: `INIT_COND` хранит объявления в `m_sequence`, условие — в `m_left`.
/// Объявления обязаны конвертироваться в `VarDecl` (грамматика допускает только `:=`-переменные).
struct InitCondParts {
    std::vector<AstNodePtr> init;
    AstNodePtr cond;
};

InitCondParts convertInitCond(const TermPtr& term, ConvertServices& ctx) {
    InitCondParts parts;
    if (!term) {
        return parts;
    }
    const bool wrapped = term->getTermID() == trust::TermID::INIT_COND;
    const TermPtr& condTerm = wrapped ? term->m_left : term;
    if (wrapped) {
        parts.init.reserve(term->m_sequence.size());
        for (const TermPtr& decl : term->m_sequence) {
            if (!decl) {
                continue;
            }
            AstNodePtr node = convertChild(ctx, decl);
            if (!node) {
                continue; // ошибка уже диагностирована конвертером
            }
            EXPECT(node->is<VarDecl>() && "init-condition declaration must convert to VarDecl");
            parts.init.push_back(std::move(node));
        }
    }
    if (condTerm) {
        parts.cond = convertChild(ctx, condTerm);
    }
    return parts;
}

/// Ветвь else-if (`follow`-терм: m_left = init_cond/cond, m_right = тело) → вложенный IfStmt.
/// Диапазон оператора вычисляется БЕЗ m_init: init-объявления маппятся собственными диапазонами.
AstNodePtr buildBranchIf(const TermPtr& branch, ConvertServices& ctx, AstNodePtr elseNode) {
    EXPECT(branch && "else-if branch term is null");
    auto nested = std::make_shared<IfStmt>(ParserToken::Kind::IfStmt, branch);
    // Атрибуты ветви (например @[unlikely@] перед -->) принадлежат ВЛОЖЕННОМУ IfStmt:
    // ступенчатая цепочка else-if строится здесь, поэтому перенос атрибутов — тоже здесь.
    AstNodePtr nested_node = nested;
    detail::convertAttrsToNode(branch, nested_node, ctx);
    InitCondParts parts = convertInitCond(branch->m_left, ctx);
    nested->m_init = std::move(parts.init);
    nested->m_cond = std::move(parts.cond);
    if (branch->m_right) {
        nested->m_body = convertChild(ctx, branch->m_right);
    }
    nested->m_else = std::move(elseNode);
    if (auto r = rangeOfNodes({nested->m_cond, nested->m_body, nested->m_else})) {
        nested->setRange(*r);
    }
    return nested_node;
}

// Диапазон statement-конструкции: дети задают границы тела/условия, а term-диапазон
// (keyword-макрос `if`/`while`/`do`) добавляет ведущее ключевое слово, иначе клик по нему
// не находит source-map mapping.
MapperRange withTermRange(MapperRange range, const TermPtr& term) {
    if (!term || term->m_mapperRange.isInvalid()) {
        return range;
    }
    if (range.isInvalid()) {
        return term->m_mapperRange;
    }
    MapperRange out = range;
    if (term->m_mapperRange.begin.fileIdx() == out.begin.fileIdx() && term->m_mapperRange.begin.offset() < out.begin.offset()) {
        out.begin = term->m_mapperRange.begin;
    }
    if (term->m_mapperRange.end.fileIdx() == out.end.fileIdx() && term->m_mapperRange.end.offset() > out.end.offset()) {
        out.end = term->m_mapperRange.end;
    }
    return out;
}

void dumpInitList(std::string& out, size_t indent, const std::vector<AstNodePtr>& init) {
    for (size_t i = 0; i < init.size(); ++i) {
        dumpLabeled(out, indent, "init" + std::to_string(i), init[i]);
    }
}
} // namespace

JumpStmt::JumpStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: AstNodeAttr(k, term) {
    EXPECT(term && "JumpStmt term-constructor requires a source Term");

    // Дети нужны для роли (break vs return) и значения.
    std::vector<AstNodePtr> body;
    if (ctx) {
        convertChildren(*ctx, term, body);
    }

    const auto id = term->getTermID();
    // Роль задаётся терминалом-маркером (после унификации передач управления):
    //   TRANSFER (`%| value |%`)  → с меткой return, без метки throw
    //   TRANSFER_RETHROW (`%|%`)  → повторный бросок текущего исключения (C++ `throw;`)
    //   TRANSFER_BREAK (|>|)      → break
    //   TRANSFER_CONTINUE (|<|)   → continue
    if (id == trust::TermID::TRANSFER || id == trust::TermID::TRANSFER_RETHROW || id == trust::TermID::TRANSFER_BREAK ||
        id == trust::TermID::TRANSFER_CONTINUE) {
        // Метка/namespace берётся из текста терма; собственного текста у JumpStmt нет.
        std::string_view ns = term->getText();
        const char* op = jumpMarkerGlyph(id);
        if (!ns.empty() && ns != op) {
            auto labelTerm = Term::Create(trust::TermID::NAME, std::string(ns));
            // Метка — ИДЕНТИФИКАТОР: класс обязан соответствовать kind→классу из PARSER_TOKEN_KINDS
            // (Ident → IdentName). Иначе `is<IdentName>()`/`as<IdentName>()` дают UB на объекте
            // AstNodeAttr (нарушение инварианта «kind→класс — канонический реестр»).
            m_label = std::make_shared<IdentName>(std::move(labelTerm));
        }
        if (id == trust::TermID::TRANSFER_RETHROW) {
            setKind(ParserToken::Kind::ThrowStmt);
            m_rethrow = true;
        } else if (id == trust::TermID::TRANSFER_BREAK) {
            setKind(ParserToken::Kind::BreakStmt);
        } else if (id == trust::TermID::TRANSFER_CONTINUE) {
            setKind(ParserToken::Kind::ContinueStmt);
        } else { // TRANSFER: наличие метки различает return и throw
            setKind(m_label ? ParserToken::Kind::ReturnStmt : ParserToken::Kind::ThrowStmt);
        }
    }

    if (!body.empty() && m_kind != ParserToken::Kind::BreakStmt && m_kind != ParserToken::Kind::ContinueStmt) {
        // `_` сохраняется как none-маркер (значение/возврат): его допустимость зависит от целевого
        // типа и проверяется семантикой (`Optional`/`shared`/`weak`/`unique` — пустое значение,
        // `Void` — пустой возврат; прочие — ошибка). Ранняя потеря `_` давала `return;` в кодогене C++.
        m_value = std::move(body[0]);
    }
}

IfStmt::IfStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: ControlFlowStmt(k, term) {
    EXPECT(term && "IfStmt term-constructor requires a source Term");
    if (!ctx) {
        return;
    }
    // Раскладка: m_left=init_cond первой ветви; m_sequence=[тело then, branch2, ...];
    // m_right=хвостовой else. Каждая branch_i — `follow`-терм (m_left=init_cond/cond,
    // m_right=тело) и становится ВЛОЖЕННЫМ IfStmt в m_else (как в C++/Clang/Go/Rust).
    InitCondParts first = convertInitCond(term->m_left, *ctx);
    m_init = std::move(first.init);
    m_cond = std::move(first.cond);
    if (!term->m_sequence.empty() && term->m_sequence[0]) {
        m_body = convertChild(*ctx, term->m_sequence[0]);
    }
    AstNodePtr tail = term->m_right ? convertChild(*ctx, term->m_right) : nullptr;
    for (size_t i = term->m_sequence.size(); i-- > 1;) {
        if (term->m_sequence[i]) {
            tail = buildBranchIf(term->m_sequence[i], *ctx, std::move(tail));
        }
    }
    m_else = std::move(tail);
    // Диапазон оператора НЕ включает m_init: init-объявления маппятся своими диапазонами.
    // Keyword-макрос `if(...)` даёт term-диапазон на вызове макроса — включаем его, чтобы
    // клик по `if` имел mapping в C++.
    if (auto r = rangeOfNodes({m_cond, m_body, m_else})) {
        setRange(withTermRange(*r, term));
    } else if (!term->m_mapperRange.isInvalid()) {
        setRange(term->m_mapperRange);
    }
}

WhileStmt::WhileStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: ControlFlowStmt(k, term) {
    EXPECT(term && "WhileStmt term-constructor requires a source Term");
    if (!ctx) {
        return;
    }
    // m_left=init_cond, m_sequence=[body], m_right=else. Init виден в условии, теле и else.
    InitCondParts parts = convertInitCond(term->m_left, *ctx);
    m_init = std::move(parts.init);
    m_cond = std::move(parts.cond);
    if (!term->m_sequence.empty() && term->m_sequence[0]) {
        m_body = convertChild(*ctx, term->m_sequence[0]);
    }
    if (term->m_right) {
        m_else = convertChild(*ctx, term->m_right);
    }
    if (auto r = rangeOfNodes({m_cond, m_body, m_else})) {
        setRange(withTermRange(*r, term));
    } else if (!term->m_mapperRange.isInvalid()) {
        setRange(term->m_mapperRange);
    }
}

DoWhileStmt::DoWhileStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: ControlFlowStmt(k, term) {
    EXPECT(term && "DoWhileStmt term-constructor requires a source Term");
    if (!ctx) {
        return;
    }
    // do-while: m_left=cond, m_sequence=[body].
    if (!term->m_sequence.empty() && term->m_sequence[0]) {
        m_body = convertChild(*ctx, term->m_sequence[0]);
    }
    if (term->m_left) {
        m_cond = convertChild(*ctx, term->m_left);
    }
    if (auto r = rangeOfNodes({m_cond, m_body})) {
        setRange(withTermRange(*r, term));
    } else if (!term->m_mapperRange.isInvalid()) {
        setRange(term->m_mapperRange);
    }
}

WithStmt::WithStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: AstNodeAttr(k, term) {
    EXPECT(term && "WithStmt term-constructor requires a source Term");
    if (!ctx) {
        return;
    }
    // Раскладка WITH-терма (parser.y `with`):
    //   m_args = биндинги (name=value, ARGUMENT-термы)
    //   m_right = тело (BLOCK), m_sequence[0] = else (BLOCK).
    // Форма `WITH lval` (блокировка ссылки: m_right - не BLOCK) вне скоупа этой итерации (RAII
    // захват значений) - диагностируем «not implemented».
    if (term->m_right && term->m_right->getTermID() != trust::TermID::BLOCK) {
        ctx->diag().reportError(trust::ast::ErrorId::AstReference, term->m_mapperRange);
        return;
    }
    if (term->m_right) {
        m_body = convertChild(*ctx, term->m_right);
    }
    if (!term->m_sequence.empty() && term->m_sequence[0]) {
        // else-ветка `, [...] --> { ... }`: else_body возвращает тело ветки напрямую.
        m_else = convertChild(*ctx, term->m_sequence[0]);
    }
    if (term->m_left) {
        // finally-ветка `--> { ... }`: finally_part возвращает тело ветки напрямую.
        m_finally = convertChild(*ctx, term->m_left);
    }
    // Биндинги → ЕДИНЫЙ список пар (lock, binding) в m_locks:
    //   * `lock`   = RefTakeExpr (источник захвата, из `*ref`/`*^ref`) или nullptr (обычное значение);
    //   * `binding`= VarDecl (имя из m_left, тип/инициализатор) или nullptr (голый `*ref` без имени).
    // Locker-темп и авторазыменование создаёт ПОЗЖЕ LOWERING (инвариант «временные - анализатор»).
    if (term->m_args) {
        for (const auto& entry : *term->m_args) {
            const auto& argTerm = entry.second;
            if (!argTerm) {
                continue;
            }
            if (const Term* marker = optionalMarkerTerm(argTerm)) {
                ctx->diag().reportError(trust::ast::ErrorId::AstOptionalMarkerIsNotAllowedOnWith, marker->m_mapperRange);
            }
            AstNodePtr lock;    // RefTakeExpr (источник захвата) или nullptr
            AstNodePtr binding; // VarDecl (значение) или nullptr
            if (argTerm->getTermID() == trust::TermID::TAKE) {
                // Голый `*ref` / `*^ref` (без имени): лок без биндинга - временный (снимается сразу).
                lock = convertChild(*ctx, argTerm);
            } else {
                // ARGUMENT-терм `name=value` (м.б. `name = *ref` - захват со значением).
                AstNodePtr type;
                if (argTerm->m_type) {
                    type = convertChild(*ctx, argTerm->m_type);
                } else if (argTerm->m_right && argTerm->m_right->m_type) {
                    type = convertChild(*ctx, argTerm->m_right->m_type);
                }
                AstNodePtr value = argTerm->m_right ? convertChild(*ctx, argTerm->m_right) : nullptr;
                if (value && value->kind() == ParserToken::Kind::RefTakeExpr) {
                    // Захват ссылки со значением: lock = источник захвата, binding = переменная,
                    // удерживающая значение до конца тела. Инициализатор binding - отдельная копия
                    // RefTakeExpr (для типизации семантикой); lock - источник для Locker-темпа.
                    lock = std::move(value);
                    AstNodePtr bindingInit = argTerm->m_right ? convertChild(*ctx, argTerm->m_right) : nullptr;
                    binding = std::make_shared<VarDecl>(argTerm, std::move(type), std::move(bindingInit));
                } else {
                    // Обычный value-биндинг (без захвата).
                    binding = std::make_shared<VarDecl>(argTerm, std::move(type), std::move(value));
                }
                if (binding) {
                    auto& bindingDecl = static_cast<VarDecl&>(*binding);
                    bindingDecl.m_inWith = true;
                    if (!bindingDecl.text().empty() && bindingDecl.text().front() == '%') {
                        ctx->diag().reportError(trust::ast::ErrorId::AstWith, bindingDecl.range(), bindingDecl.text());
                    }
                }
            }
            m_locks.push_back({std::move(lock), std::move(binding)});
        }
    }
    std::vector<AstNodePtr> all;
    for (const auto& [lock, binding] : m_locks) {
        if (lock) {
            all.push_back(lock);
        }
        if (binding) {
            all.push_back(binding);
        }
    }
    all.push_back(m_body);
    all.push_back(m_else);
    if (auto r = rangeOfNodes(all)) {
        setRange(*r);
    }
}

MatchStmt::MatchStmt(ParserToken::Kind k, TermPtr term)
: AstNodeAttr(k, term) {
    EXPECT(term && "MatchStmt term-constructor requires a source Term");
    // Оператор сопоставления (enum из текста MATCHING-терма) - валидируется всегда.
    m_op = matchOpFromSpelling(term->getText());
}

MatchStmt::MatchStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: MatchStmt(k, term) {
    if (!ctx) {
        return;
    }
    // Раскладка MATCHING-терма: m_left=init_cond/значение, m_right=match_body (BLOCK);
    // m_right->m_sequence = [item1, ..., elseItem]; item: m_left=шаблоны (m_sequence=list),
    // m_right=тело; else: m_left=ELLIPSIS.
    InitCondParts parts = convertInitCond(term->m_left, *ctx);
    m_init = std::move(parts.init);
    m_value = std::move(parts.cond);
    if (term->m_right) {
        for (const auto& item : term->m_right->m_sequence) {
            if (!item) {
                continue;
            }
            if (item->m_left && item->m_left->getTermID() == trust::TermID::ELLIPSIS) {
                // else: [...] --> body
                m_default = item->m_right ? convertChild(*ctx, item->m_right) : nullptr;
            } else {
                MatchCase c;
                if (item->m_left) {
                    // matches: первый шаблон - сам терм, остальные - в его m_sequence.
                    // Биндинг-форма `x:Derived` приходит как NAME-терм с m_type (грамматика
                    // `match_pattern: name types`): строим паттерн-тип И биндинг-узел VarDecl
                    // (имя+тип); значение биндинга даёт проверенное сужение (семантика/кодоген).
                    const auto convertPattern = [&](const TermPtr& p) -> MatchCasePattern {
                        MatchCasePattern out;
                        if (p && p->m_type && (p->getTermID() == trust::TermID::NAME || p->getTermID() == trust::TermID::STATIC)) {
                            out.node = convertChild(*ctx, p->m_type);
                            auto binding = std::make_shared<VarDecl>(std::string(p->getText()), convertChild(*ctx, p->m_type));
                            binding->m_isMatchBinding = true;
                            if (!p->m_mapperRange.isInvalid()) {
                                binding->setRange(p->m_mapperRange);
                            }
                            out.binding = std::move(binding);
                        } else {
                            out.node = convertChild(*ctx, p);
                        }
                        return out;
                    };
                    c.patterns.push_back(convertPattern(item->m_left));
                    for (const auto& p : item->m_left->m_sequence) {
                        c.patterns.push_back(convertPattern(p));
                    }
                }
                c.body = item->m_right ? convertChild(*ctx, item->m_right) : nullptr;
                m_cases.push_back(std::move(c));
            }
        }
    }
    std::vector<AstNodePtr> all{m_value};
    for (const auto& c : m_cases) {
        for (const auto& pattern : c.patterns) {
            all.push_back(pattern.node);
            all.push_back(pattern.binding);
        }
        all.push_back(c.body);
    }
    all.push_back(m_default);
    if (auto r = rangeOfNodes(all)) {
        setRange(*r);
    }
}

TryCatchStmt::TryCatchStmt(ParserToken::Kind k, TermPtr term)
: Sequence(k, term) {
    EXPECT(term && "TryCatchStmt term-constructor requires a source Term");
}

TryCatchStmt::TryCatchStmt(ParserToken::Kind k, TermPtr term, ConvertServices* ctx)
: TryCatchStmt(k, term) {
    if (!ctx) {
        return;
    }
    // BLOCK_TRY-терм: m_sequence[0] = тело try; m_sequence[1..] = ветки catch
    // (терм-«след» FOLLOW: m_left = catch_arg, m_right = тело); m_right = else_body.
    // Тело конвертируем как ОДИН ребёнок; блок-тело расплющивается (его m_body вливается в try).
    if (!term->m_sequence.empty() && term->m_sequence[0]) {
        auto bodyNode = convertChild(*ctx, term->m_sequence[0]);
        if (bodyNode) {
            if (const auto* seq = bodyNode->as_sequence()) {
                m_body = seq->m_body;
            } else {
                m_body.push_back(std::move(bodyNode));
            }
        }
    }
    for (size_t i = 1; i < term->m_sequence.size(); ++i) {
        const auto& br = term->m_sequence[i];
        if (!br) {
            continue;
        }
        auto cb = std::make_shared<CatchBlock>(ParserToken::Kind::CatchBlock);
        const auto& arg = br->m_left;
        if (arg) {
            if (const Term* marker = optionalMarkerTerm(arg)) {
                ctx->diag().reportError(trust::ast::ErrorId::AstOptional, marker->m_mapperRange);
            }
            if (arg->getTermID() == trust::TermID::ELLIPSIS) {
                cb->m_binding = nullptr; // catch(...) → catch-any
            } else if (arg->getTermID() == trust::TermID::NONE) {
                cb->m_binding = nullptr; // catch(_) / catch(none) → catch-any; «_» — лексема NONE, распознана парсером
            } else if (arg->m_type) {
                // catch(e:Type) → единый узел VarDecl(e, Type): имя+тип «в одном блоке».
                // Значение задаёт конструкция, поэтому это Bound, а не Forward (см. initKind).
                auto binding = std::make_shared<VarDecl>(std::string(arg->getText()), convertChild(*ctx, arg->m_type));
                if (!binding->text().empty() && binding->text().front() == '%') {
                    ctx->diag().reportError(trust::ast::ErrorId::AstCatch, binding->range(), binding->text());
                }
                binding->m_isCatchBinding = true;
                cb->m_binding = std::move(binding);
            } else {
                cb->m_binding = convertChild(*ctx, arg); // catch(:Type) → IdentType(T)
            }
        }
        if (br->m_right) {
            convertChildren(*ctx, br->m_right, cb->m_body);
        }
        m_catches.push_back(std::move(cb));
    }
    if (term->m_right) {
        if (term->m_right->getTermID() == trust::TermID::FOLLOW && term->m_right->m_right) {
            m_else = convertChild(*ctx, term->m_right->m_right);
        } else {
            m_else = convertChild(*ctx, term->m_right);
        }
    }
    if (term->m_left) {
        // finally: блок из finally_part (маркер --> после try/catch/else-блока).
        m_finally = convertChild(*ctx, term->m_left);
        if (m_finally && hasControlTransfer(m_finally)) {
            ctx->diag().reportError(trust::ast::ErrorId::AstControl, m_finally->range());
        }
    }
}

std::string JumpStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    if (m_label) {
        result += " label:";
        result += requiredText(*m_label);
    }
    if (m_value) {
        result += "\n";
        result += std::string(indent, ' ');
        result += "value: ";
        result += m_value->dump(indent + 2);
    } else {
        result += " void";
    }
    return result;
}

std::string IfStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpInitList(result, indent, m_init);
    dumpLabeled(result, indent, "cond", m_cond);
    dumpLabeled(result, indent, "then", m_body);
    dumpLabeled(result, indent, "else", m_else);
    return result;
}

std::string WhileStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpInitList(result, indent, m_init);
    dumpLabeled(result, indent, "cond", m_cond);
    dumpLabeled(result, indent, "body", m_body);
    dumpLabeled(result, indent, "else", m_else);
    return result;
}

std::string DoWhileStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpLabeled(result, indent, "body", m_body);
    dumpLabeled(result, indent, "cond", m_cond);
    return result;
}

std::string MatchStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpInitList(result, indent, m_init);
    dumpLabeled(result, indent, "value", m_value);
    for (size_t i = 0; i < m_cases.size(); ++i) {
        result += "\n" + std::string(indent, ' ') + "case" + std::to_string(i) + ":";
        for (size_t j = 0; j < m_cases[i].patterns.size(); ++j) {
            const MatchCasePattern& patron = m_cases[i].patterns[j];
            const AstNodePtr& pattern = patron.node;
            result += "\n" + std::string(indent + 2, ' ') + "pat" + std::to_string(j) + ": " + (pattern ? pattern->dump(indent + 4) : std::string("<null>"));
            if (patron.binding) {
                result += "\n" + std::string(indent + 4, ' ') + "binding: " + patron.binding->dump(indent + 6);
            }
        }
        if (m_cases[i].body) {
            result += "\n" + std::string(indent + 2, ' ') + "body: " + m_cases[i].body->dump(indent + 4);
        }
    }
    dumpLabeled(result, indent, "default", m_default);
    return result;
}

std::string WithStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    for (size_t i = 0; i < m_locks.size(); ++i) {
        result += "\n" + std::string(indent, ' ') + "capture" + std::to_string(i) + ":";
        if (m_locks[i].first) {
            result += "\n" + std::string(indent + 2, ' ') + "lock: " + m_locks[i].first->dump(indent + 4);
        }
        if (m_locks[i].second) {
            result += "\n" + std::string(indent + 2, ' ') + "binding: " + m_locks[i].second->dump(indent + 4);
        }
    }
    dumpLabeled(result, indent, "body", m_body);
    dumpLabeled(result, indent, "else", m_else);
    dumpLabeled(result, indent, "finally", m_finally);
    return result;
}

std::string LabelRef::dump(size_t indent) const {
    return detail::dumpQuotedName(kind(), text(), indent);
}

std::string SemicolonStmt::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpLabeled(result, indent, "expr", m_expr);
    return result;
}

std::string ErrorExpr::dump(size_t indent) const {
    std::string result = AstNodeAttr::dump(indent);
    dumpLabeled(result, indent, "error", m_original); // владеемое ошибочное под-дерево (не удаляется)
    return result;
}

} // namespace trust
