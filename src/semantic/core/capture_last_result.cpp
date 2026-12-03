#include "semantic/core/capture_last_result.hpp"

#include "ast/binary_op.hpp"
#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "session/context.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

namespace {

void captureNode(AstNodePtr& node, CaptureLastResultContext& ctx); // forward

bool captureIsLastResultLeaf(const AstNodePtr& node) noexcept {
    return node && node->kind() == ParserToken::Kind::Ident && requiredText(*node) == "$^";
}

/// Оператор завершает поток управления: путь до конца ветви не доходит (значение не требуется).
bool captureIsTerminating(const AstNodePtr& node) noexcept {
    return node && isTerminatingKind(node->kind());
}

bool captureSubtreeHasLastResult(const AstNodePtr& node) {
    if (!node) {
        return false;
    }
    if (captureIsLastResultLeaf(node)) {
        return true;
    }
    if (isScopeFormingKind(node->kind())) {
        return false; // вложенные тела - отдельным вызовом
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    for (auto* child : slots) {
        if (child && *child && captureSubtreeHasLastResult(*child)) {
            return true;
        }
    }
    return false;
}

void captureReplaceLastResult(AstNodePtr node, const std::string& name) {
    if (!node) {
        return;
    }
    if (node->kind() == ParserToken::Kind::Ident && node->as_text() && node->as_text()->text() == "$^") {
        node->as<IdentName>()->setTextInterned(name);
        return;
    }
    if (isScopeFormingKind(node->kind())) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    for (auto* child : slots) {
        if (child && *child) {
            captureReplaceLastResult(*child, name);
        }
    }
}
// Категория неподдержанного `$^` (сообщение выводится В МОМЕНТ выявления).
enum class CaptureDiagKind { NoSource, CompositePath, CompositeNoValue, NoValue };

// Сообщает точечную ошибку (по первому листу `$^`) и заменяет ВСЕ листы `$^` в поддереве простого
// sink-оператора (не пересекая вложенные тела-скоупы) на ErrorExpr-заглушки-владельцы.
void reportInitCondition(const AstNodePtr& node, CaptureLastResultContext& ctx) {
    if (ctx.ctx) {
        ctx.ctx->diag().report(Severity::Error, node->range(),
                               "pseudo-variable '$^' (result of the last operation) cannot be used in an "
                               "init-condition or its condition: store the value in a separate variable first "
                               "and use that variable in the condition");
    }
}

void captureReportAndWrap(AstNodePtr node, CaptureDiagKind kind, CaptureLastResultContext& ctx) {
    if (!node) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    bool reported = false;
    for (auto* childSlot : slots) {
        if (!childSlot || !*childSlot) {
            continue;
        }
        AstNodePtr& child = *childSlot;
        if (child->kind() == ParserToken::Kind::Ident && requiredText(*child) == "$^") {
            if (!reported && ctx.ctx) {
                switch (kind) {
                case CaptureDiagKind::NoSource:
                    ctx.ctx->diag().report(Severity::Error, child->range(),
                                           "pseudo-variable '$^' (result of the last operation) has no preceding statement to "
                                           "capture; it must follow a value-producing statement");
                    break;
                case CaptureDiagKind::CompositePath:
                    ctx.ctx->diag().report(Severity::Error, child->range(),
                                           "pseudo-variable '$^' (result of the last operation): every path of the preceding composite "
                                           "statement must end with a value expression (a terminating statement also counts) - "
                                           "'if' requires 'else', 'match' requires a default branch, and a loop requires an 'else' "
                                           "branch for the zero-iteration path");
                    break;
                case CaptureDiagKind::CompositeNoValue:
                    ctx.ctx->diag().report(Severity::Error, child->range(),
                                           "pseudo-variable '$^' (result of the last operation): the preceding composite statement does "
                                           "not produce a value to capture");
                    break;
                case CaptureDiagKind::NoValue:
                    ctx.ctx->diag().report(Severity::Error, child->range(),
                                           "pseudo-variable '$^' (result of the last operation): the "
                                           "preceding statement produces no value to capture");
                    break;
                }
                reported = true;
            }
            child = std::make_shared<ErrorExpr>(std::move(child)); // заглушка-владелец заменённого узла
            continue;
        }
        if (!isScopeFormingKind(child->kind())) {
            captureReportAndWrap(child, kind, ctx); // рекурсия внутрь выражения
        }
    }
}

// Итог привязки значения составного оператора к временной.
enum class BindOutcome { Assigned, Terminates, MissingPath, Unsupported };

AstNodePtr captureTempAssignment(std::string_view tempName, AstNodePtr value) {
    auto lhs = std::make_shared<IdentName>(std::string(tempName));
    auto assign = std::make_shared<Binary>(ParserToken::Kind::AssignOp, std::move(lhs), std::move(value));
    assign->m_op = BinaryOp::PlainAssign; // тот же оператор, что у разобранного `=`
    return assign;
}

/// Синтезированная ветвь catch для `try` без явных `catch`: связывает перехваченный исход и
/// пишет его во временную `$^` (иначе неявный пустой `catch {}` молча глотал бы исход, оставляя
/// путь без значения). Тип связки НЕ задан - кодоген берёт дефолтный тип перехвата по `TryKind`.
AstNodePtr captureSynthCatch(const std::string& tempName) {
    const std::string excName = tempName + "_exc";
    auto catchBlock = std::make_shared<CatchBlock>(ParserToken::Kind::CatchBlock);
    auto binding = std::make_shared<VarDecl>(excName); // тип не задан (см. stmt_emit: дефолт по TryKind)
    binding->m_isCatchBinding = true;
    catchBlock->m_binding = binding;
    catchBlock->m_body.push_back(captureTempAssignment(tempName, std::make_shared<IdentName>(excName)));
    return catchBlock;
}

BindOutcome captureBindBody(std::vector<AstNodePtr>& body, const std::string& tempName, bool commit);
BindOutcome captureBindComposite(AstNodePtr& node, const std::string& tempName, bool commit);

/// commit = false — только ПРОБА (ничего не меняет): успешность проверяется до сильной мутации AST,
/// чтобы неудачная привязка не оставляла присваиваний необъявленной временной.
BindOutcome captureBindBranch(AstNodePtr& branch, const std::string& tempName, bool commit) {
    if (!branch) {
        return BindOutcome::MissingPath;
    }
    if (is_block_kind(branch->kind()) || branch->kind() == ParserToken::Kind::CatchBlock) {
        return captureBindBody(branch->as_sequence()->m_body, tempName, commit);
    }
    if (isExprStatement(branch->kind())) {
        if (commit) {
            branch = captureTempAssignment(tempName, std::move(branch));
        }
        return BindOutcome::Assigned;
    }
    return BindOutcome::MissingPath;
}

/// Объединяет исходы ветвей: любая ветвь без значения делает весь оператор источником без значения;
/// если все ветви завершают поток - значения нет ни на одном пути.
BindOutcome captureJoin(const std::vector<BindOutcome>& outcomes) {
    bool anyAssigned = false;
    for (const BindOutcome outcome : outcomes) {
        if (outcome == BindOutcome::MissingPath || outcome == BindOutcome::Unsupported) {
            return outcome;
        }
        if (outcome == BindOutcome::Assigned) {
            anyAssigned = true;
        }
    }
    return anyAssigned ? BindOutcome::Assigned : BindOutcome::Terminates;
}

/// Значение списка операторов = значение последнего оператора:
/// выражение заменяется присваиванием временной (значение сохраняется), декларация даёт свою
/// переменную, составной оператор разрешается рекурсивно.
BindOutcome captureBindBody(std::vector<AstNodePtr>& body, const std::string& tempName, bool commit) {
    if (body.empty()) {
        return BindOutcome::MissingPath;
    }
    AstNodePtr& tail = body.back();
    if (!tail) {
        return BindOutcome::MissingPath;
    }
    if (captureIsTerminating(tail)) {
        return BindOutcome::Terminates;
    }
    if (isExprStatement(tail->kind())) {
        if (commit) {
            tail = captureTempAssignment(tempName, std::move(tail));
        }
        return BindOutcome::Assigned;
    }
    if (tail->kind() == ParserToken::Kind::VarDecl) {
        const std::string held(requiredText(*tail));
        if (held.empty() || held == "_" || held == "$_") {
            return BindOutcome::MissingPath;
        }
        if (commit) {
            body.push_back(captureTempAssignment(tempName, std::make_shared<IdentName>(held)));
        }
        return BindOutcome::Assigned;
    }
    if (isValueScopeKind(tail->kind())) {
        return captureBindComposite(tail, tempName, commit);
    }
    return BindOutcome::MissingPath;
}

BindOutcome captureBindComposite(AstNodePtr& node, const std::string& tempName, bool commit) {
    EXPECT(node != nullptr && "captureBindComposite: composite node must exist");
    TRUST_PARTIAL_ENUM_SWITCH_BEGIN
    switch (node->kind()) {
    case ParserToken::Kind::ScopeBlock:
    case ParserToken::Kind::sequence:
        return captureBindBody(node->as_sequence()->m_body, tempName, commit);
    case ParserToken::Kind::IfStmt: {
        auto& stmt = static_cast<IfStmt&>(*node);
        if (!stmt.m_else) {
            return BindOutcome::MissingPath; // путь «условие ложно» обязан дать значение
        }
        std::vector<BindOutcome> outcomes;
        outcomes.push_back(captureBindBranch(stmt.m_body, tempName, commit));
        // m_else — хвостовой блок ИЛИ вложенный IfStmt (else-if): рекурсия покрывает всю цепочку.
        outcomes.push_back(captureBindBranch(stmt.m_else, tempName, commit));
        return captureJoin(outcomes);
    }
    case ParserToken::Kind::MatchingStmt: {
        auto& stmt = static_cast<MatchStmt&>(*node);
        if (!stmt.m_default) {
            return BindOutcome::MissingPath; // неохваченный шаблонами путь обязан дать значение
        }
        std::vector<BindOutcome> outcomes;
        for (auto& matchCase : stmt.m_cases) {
            outcomes.push_back(captureBindBranch(matchCase.body, tempName, commit));
        }
        outcomes.push_back(captureBindBranch(stmt.m_default, tempName, commit));
        return captureJoin(outcomes);
    }
    case ParserToken::Kind::TryCatchStmt: {
        auto& stmt = static_cast<TryCatchStmt&>(*node);
        std::vector<BindOutcome> outcomes;
        // else выполняется на успешном пути (исхода не было) - его хвост и есть значение try;
        // без else значение даёт хвост тела try.
        if (stmt.m_else) {
            outcomes.push_back(captureBindBranch(stmt.m_else, tempName, commit));
        } else {
            outcomes.push_back(captureBindBody(stmt.m_body, tempName, commit));
        }
        if (stmt.m_catches.empty()) {
            // `try` без явных catch значения не теряет: синтезируем ветвь, которая пишет во временную
            // перехваченный исход (значение `$^` на пути исхода).
            if (commit) {
                stmt.m_catches.push_back(captureSynthCatch(tempName));
            }
            outcomes.push_back(BindOutcome::Assigned);
        } else {
            for (auto& catchBlock : stmt.m_catches) {
                outcomes.push_back(captureBindBranch(catchBlock, tempName, commit));
            }
        }
        return captureJoin(outcomes);
    }
    case ParserToken::Kind::WhileStmt: {
        auto& stmt = static_cast<WhileStmt&>(*node);
        if (!stmt.m_else) {
            return BindOutcome::MissingPath; // цикл может не выполниться ни разу
        }
        return captureJoin({captureBindBranch(stmt.m_body, tempName, commit), captureBindBranch(stmt.m_else, tempName, commit)});
    }
    case ParserToken::Kind::DoWhileStmt: {
        auto& stmt = static_cast<DoWhileStmt&>(*node);
        return captureBindBranch(stmt.m_body, tempName, commit); // тело выполняется хотя бы раз
    }
    case ParserToken::Kind::WithStmt:
        return BindOutcome::Unsupported; // RAII-оператор не производит значения
    default:
        return BindOutcome::Unsupported;
    }
    TRUST_PARTIAL_ENUM_SWITCH_END
}

/// `$^` в init/условии запрещён: значение нужно сохранить в отдельную переменную и использовать её.
/// Диагностирует и заменяет листы `$^` на ErrorExpr (fail-closed), не заходя во вложенные скоупы.
void captureRejectInitCond(AstNodePtr& node, CaptureLastResultContext& ctx) {
    if (!node) {
        return;
    }
    if (captureIsLastResultLeaf(node)) {
        reportInitCondition(node, ctx);
        node = std::make_shared<ErrorExpr>(std::move(node));
        return;
    }
    if (isScopeFormingKind(node->kind())) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    node->collectChildren(slots);
    for (AstNodePtr* child : slots) {
        if (child && *child) {
            captureRejectInitCond(*child, ctx);
        }
    }
}
} // namespace
/// Walrus `(name := expr)` в позиции ПОДВЫРАЖЕНИЯ: объявление `name := <expr>` поднимается в начало
/// блока (перед содержащим оператором), узел-выражение заменяется ссылкой на имя. НЕ заходит в
/// вложенные скоупы (их списки операторов обрабатываются рекурсией).
void hoistWalrusInSubexpression(AstNodePtr& node, std::vector<AstNodePtr>& hoisted) {
    if (!node) {
        return;
    }
    if (node->kind() == ParserToken::Kind::WalrusExpr) {
        auto& walrus = static_cast<Binary&>(*node);
        const std::string name(requiredText(*walrus.m_left));
        hoisted.push_back(std::make_shared<VarDecl>(name, nullptr, std::move(walrus.m_right)));
        node = std::make_shared<IdentName>(name);
        return;
    }
    if (is_block_kind(node->kind()) || isScopeFormingKind(node->kind())) {
        return; // вложенный скоуп - обрабатывается рекурсией по спискам операторов
    }
    std::vector<AstNodePtr*> children;
    node->collectChildren(children);
    for (AstNodePtr* child : children) {
        if (child && *child) {
            hoistWalrusInSubexpression(*child, hoisted);
        }
    }
}

void captureLastResult(std::vector<AstNodePtr>& body, CaptureLastResultContext& ctx) {
    // 0) `x := <try>` — try как ВЫРАЖЕНИЕ (RHS присваивания): значение ветвей пишется в `x`.
    //    Пара разворачивается в `x := _;` + тот же try-оператор, ветви которого привязывают
    //    `x = <хвост>` (тот же механизм, что для `$^`-источника). Тип `x` выводится из присваиваний.
    for (size_t i = 0; i < body.size(); ++i) {
        AstNodePtr& statement = body[i];
        if (!statement || statement->kind() != ParserToken::Kind::VarDecl) {
            continue;
        }
        auto& var = static_cast<VarDecl&>(*statement);
        if (!var.m_initializer || var.m_initializer->kind() != ParserToken::Kind::TryCatchStmt) {
            continue;
        }
        const std::string name(requiredText(var));
        if (name.empty() || name == "_" || name == "$_") {
            continue;
        }
        AstNodePtr composite = std::move(var.m_initializer);
        var.m_initializer = std::make_shared<IdentName>("_");
        if (captureBindComposite(composite, name, /*commit=*/false) != BindOutcome::Assigned) {
            var.m_initializer = std::move(composite); // не источник значения - оставить как есть
            continue;
        }
        captureBindComposite(composite, name, /*commit=*/true);
        body.insert(body.begin() + static_cast<std::ptrdiff_t>(i + 1), std::move(composite));
        ++i;
    }
    // 0b) Walrus `(name := expr)`: объявление поднимается в начало блока (перед содержащим
    //     оператором), узел-выражение заменяется ссылкой на имя. Вложенные тела - рекурсией ниже.
    for (size_t i = 0; i < body.size(); ++i) {
        AstNodePtr& statement = body[i];
        if (!statement || is_block_kind(statement->kind()) || statement->is<FuncDecl>() || statement->is<RecordDecl>() || statement->is<ClassDecl>() ||
            isScopeFormingKind(statement->kind())) {
            continue;
        }
        std::vector<AstNodePtr> hoisted;
        hoistWalrusInSubexpression(statement, hoisted);
        if (!hoisted.empty()) {
            body.insert(body.begin() + static_cast<std::ptrdiff_t>(i), hoisted.begin(), hoisted.end());
            i += hoisted.size();
        }
    }
    // 1) Переписывание соседних пар в ЭТОМ списке операторов.
    for (size_t i = 1; i < body.size(); ++i) {
        AstNodePtr& cur = body[i];
        if (!cur) {
            continue;
        }
        if (isScopeFormingKind(cur->kind())) { // sink - простой оператор (вложенные тела рекурсией)
            continue;
        }
        if (!captureSubtreeHasLastResult(cur)) {
            continue;
        }
        // Источник - ближайший предшествующий содержательный оператор; CheckAreaStmt (маркер DSL-макроса
        // `@return`) прозрачен и не разрывает пару источник→потребитель.
        size_t srcIdx = i;
        while (srcIdx > 0 && body[srcIdx - 1] && body[srcIdx - 1]->kind() == ParserToken::Kind::CheckAreaStmt) {
            --srcIdx;
        }
        if (srcIdx == 0) {
            continue; // нет предшествующего оператора - точечную ошибку выдаст фаза 1b
        }
        AstNodePtr& prev = body[srcIdx - 1];
        if (!prev) {
            continue;
        }
        const bool prevExpr = isExprStatement(prev->kind()); // голое выражение-оператор
        const bool prevComposite = isValueScopeKind(prev->kind());
        if (!prevExpr && prev->kind() != ParserToken::Kind::VarDecl && !prevComposite) {
            continue; // не источник значения (управление без значения)
        }
        if (prev->kind() == ParserToken::Kind::VarDecl) {
            // Источник = декларация `x := E`: результат - значение `x`, временная НЕ нужна.
            const std::string held = std::string(requiredText(*prev));
            if (held.empty() || held == "_" || held == "$_") {
                continue;
            }
            captureReplaceLastResult(cur, held);
            continue;
        }
        const std::string tmpName = "trust_last_" + std::to_string(++ctx.lastResultCounter);
        if (prevExpr) {
            // Источник = голое выражение-оператор E; - синтетическая временная.
            auto temp = std::make_shared<VarDecl>(tmpName, nullptr, std::move(prev));
            temp->m_lastResultTemp = true;
            prev = std::move(temp);
            captureReplaceLastResult(cur, tmpName);
            continue;
        }
        // Источник = составной оператор: значение ветвей пишется во временную с ОТЛОЖЕННЫМ типом
        // (`trust_last_N := _;`), тип выводится из первого присваивания в ветви. Сначала ПРОБА
        // (AST не меняется), чтобы неудачная привязка не оставила присваиваний без объявления.
        const BindOutcome probe = captureBindComposite(prev, tmpName, /*commit=*/false);
        if (probe != BindOutcome::Assigned) {
            captureReportAndWrap(cur, probe == BindOutcome::Unsupported ? CaptureDiagKind::CompositeNoValue : CaptureDiagKind::CompositePath, ctx);
            continue;
        }
        // `try` без явных catch кладёт в общую временную и хвост тела, и перехваченный исход -
        // совместимы только как `Any`; прочие составные источники типизируются выводом (`x := _`).
        const bool needsAny = prev->kind() == ParserToken::Kind::TryCatchStmt && static_cast<TryCatchStmt&>(*prev).m_catches.empty();
        captureBindComposite(prev, tmpName, /*commit=*/true);
        AstNodePtr tempType = needsAny ? std::make_shared<IdentType>("Any") : nullptr;
        auto temp = std::make_shared<VarDecl>(tmpName, std::move(tempType), std::make_shared<IdentName>("_"));
        temp->m_lastResultTemp = true;
        body.insert(body.begin() + static_cast<std::ptrdiff_t>(srcIdx - 1), std::move(temp));
        captureReplaceLastResult(body[i + 1], tmpName); // cur сместился на i + 1
        ++i;
    }
    // 1b) НЕподдержанные обращения `$^` в ЭТОМ списке: точечная ошибка + ErrorExpr-заглушка.
    for (size_t i = 0; i < body.size(); ++i) {
        AstNodePtr& stmt = body[i];
        if (!stmt) {
            continue;
        }
        if (isScopeFormingKind(stmt->kind())) {
            continue;
        }
        if (!captureSubtreeHasLastResult(stmt)) {
            continue;
        }
        size_t p = i;
        while (p > 0 && body[p - 1] && body[p - 1]->kind() == ParserToken::Kind::CheckAreaStmt) {
            --p;
        }
        CaptureDiagKind kind = CaptureDiagKind::NoSource;
        if (p != 0 && body[p - 1]) {
            kind = isScopeFormingKind(body[p - 1]->kind()) ? CaptureDiagKind::CompositeNoValue : CaptureDiagKind::NoValue;
        }
        captureReportAndWrap(stmt, kind, ctx);
    }
    // 2) Рекурсивно вниз по вложенным телам-скоупам.
    for (auto& child : body) {
        if (child) {
            captureNode(child, ctx);
        }
    }
}

namespace {

void captureNode(AstNodePtr& node, CaptureLastResultContext& ctx) {
    if (!node) {
        return;
    }
    const ParserToken::Kind kind = node->kind();
    if (is_block_kind(kind)) { // блок: m_body - список операторов
        captureLastResult(node->as_sequence()->m_body, ctx);
        return;
    }
    TRUST_PARTIAL_ENUM_SWITCH_BEGIN
    switch (kind) {
    case ParserToken::Kind::FuncDecl: {
        auto& f = static_cast<FuncDecl&>(*node);
        if (auto* fb = f.body()) {
            captureLastResult(*fb, ctx);
        }
        return;
    }
    case ParserToken::Kind::IfStmt: {
        auto& s = static_cast<IfStmt&>(*node);
        for (auto& init : s.m_init) {
            captureRejectInitCond(init, ctx);
        }
        captureRejectInitCond(s.m_cond, ctx);
        if (s.m_body) {
            captureNode(s.m_body, ctx);
        }
        if (s.m_else) {
            captureNode(s.m_else, ctx); // вложенный else-if — отдельный IfStmt
        }
        return;
    }
    case ParserToken::Kind::WhileStmt: {
        auto& s = static_cast<WhileStmt&>(*node);
        for (auto& init : s.m_init) {
            captureRejectInitCond(init, ctx);
        }
        captureRejectInitCond(s.m_cond, ctx);
        if (s.m_body) {
            captureNode(s.m_body, ctx);
        }
        if (s.m_else) {
            captureNode(s.m_else, ctx);
        }
        return;
    }
    case ParserToken::Kind::DoWhileStmt: {
        auto& cf = static_cast<ControlFlowStmt&>(*node);
        if (cf.m_body) {
            captureNode(cf.m_body, ctx);
        }
        if (cf.m_else) {
            captureNode(cf.m_else, ctx);
        }
        return;
    }
    case ParserToken::Kind::MatchingStmt: {
        auto& m = static_cast<MatchStmt&>(*node);
        for (auto& init : m.m_init) {
            captureRejectInitCond(init, ctx);
        }
        captureRejectInitCond(m.m_value, ctx);
        for (auto& c : m.m_cases) {
            if (c.body) {
                captureNode(c.body, ctx);
            }
        }
        if (m.m_default) {
            captureNode(m.m_default, ctx);
        }
        return;
    }
    case ParserToken::Kind::WithStmt: {
        auto& w = static_cast<WithStmt&>(*node);
        if (w.m_body) {
            captureNode(w.m_body, ctx);
        }
        if (w.m_else) {
            captureNode(w.m_else, ctx);
        }
        if (w.m_finally) {
            captureNode(w.m_finally, ctx);
        }
        return;
    }
    case ParserToken::Kind::TryCatchStmt: {
        auto& t = static_cast<TryCatchStmt&>(*node);
        captureLastResult(t.m_body, ctx); // тело try
        for (auto& cb : t.m_catches) {
            captureNode(cb, ctx);
        }
        if (t.m_else) {
            captureNode(t.m_else, ctx);
        }
        return;
    }
    default: {
        // Прочие узлы (выражения/объявления): спускаемся в поисках вложенных лямбд (FuncDecl) - их
        // тело есть самостоятельный блок, где `$^` привязывается к операторам самого лямбда-тела.
        std::vector<AstNodePtr*> slots;
        node->collectChildren(slots);
        for (auto* childSlot : slots) {
            if (childSlot && *childSlot) {
                captureNode(*childSlot, ctx);
            }
        }
        return;
    }
    }
    TRUST_PARTIAL_ENUM_SWITCH_END
}

} // namespace

} // namespace trust