#include "transpiler/emit/contract_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "target/runtime_symbols.hpp"
#include "target/cpp_standard.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <format>
#include <memory>
#include <optional>

namespace trust {

void ContractEmitter::emitRuntimeAssertCheck(const CallExpr& call) {
    // Аргументы интринсика intrinsic_assert(<cond>[, <message>[, <fmt>, <args>...]]):
    //   [0] cond    - проверяемое условие;
    //   [1] message - сообщение по умолчанию (строкифицированное условие, задаёт @assert/@verify:
    //                 `@# @$cond`, т.к. range макро-раскрытия покрывает весь вызов макроса);
    //   [2] fmt     - форматная строка std::format (узкий строковый литерал), ПЕРЕКРЫВАЕТ message;
    //   [3..]       - значения для форматной строки.
    const std::optional<std::vector<AstNodePtr>>& args = call.m_args;
    const AstNodeBase* cond = (args && !args->empty()) ? (*args)[0].get() : nullptr;
    if (!cond) {
        FAULT("assert/verify requires a condition argument");
        return;
    }
    std::string_view message;
    if (args->size() >= 2) {
        if (const AstNodeBase* msg = (*args)[1].get();
            msg && (msg->kind() == ParserToken::Kind::StrChar || msg->kind() == ParserToken::Kind::StrWChar || msg->kind() == ParserToken::Kind::StrChar8 ||
                    msg->kind() == ParserToken::Kind::StrChar16 || msg->kind() == ParserToken::Kind::StrChar32)) {
            // Текст сообщения уходит в std::string_view: допустимы только байтовая/широкая строка.
            if (msg->kind() != ParserToken::Kind::StrChar && msg->kind() != ParserToken::Kind::StrWChar) {
                FAULT("assert/verify message must be a narrow (std::string) or wide (std::wstring) string literal");
                return;
            }
            message = requiredText(*msg);
        }
    }
    // Форматная строка (если задана) обязана быть узким строковым литералом: результат std::format
    // передаётся в _abort_ (std::string_view), поэтому широкий литерал L"…" недопустим.
    const std::vector<AstNodePtr>* fmtArgs = nullptr;
    if (args->size() >= 3) {
        const AstNodeBase* fmt = (*args)[2].get();
        if (!fmt || fmt->kind() != ParserToken::Kind::StrChar) {
            FAULT("assert/verify format message must be a double-quoted string literal");
            return;
        }
        fmtArgs = &*args;
    }
    emitRuntimeAssert(cond, call.range(), message, fmtArgs, 2);
}

void ContractEmitter::emitRuntimeAssert(const AstNodeBase* cond, MapperRange range, std::string_view message, const std::vector<AstNodePtr>* fmtArgs,
                                        size_t fmtOffset) {
    if (!cond) {
        return;
    }
    m_driver.m_includes.recordRequiredInclude("@trust/assert.hpp");
    // Имя файла и строку берём из ИСХОДНОГО .src (единый источник sourceLocation).
    const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), range);
    const bool backtrace = m_ectx.m_behavioral.backtrace;
    m_ectx.append(m_ectx.m_output.indentPrefix());
    m_ectx.append("if (!(");
    m_driver.emitExpr(cond);
    m_ectx.append(")) trust::_abort_(\"");
    m_ectx.append(utils::escapeCppString(loc.file));
    m_ectx.append("\", " + std::to_string(loc.line) + ", ");
    if (fmtArgs && fmtArgs->size() > fmtOffset) {
        // Форматная строка + значения → std::format(...); под C++11..17 std::format отсутствует —
        // та же точка связывается с trust-реализацией trust::format (companion-заголовок).
        const std::optional<CppStandard> targetStd = m_ectx.m_services.target().cppStandardLevel();
        const bool stdFormatAvailable = targetStd.has_value() && cppStandardAtLeast(*targetStd, CppStandard::Cpp20);
        if (stdFormatAvailable) {
            m_driver.m_includes.recordRequiredInclude("#include <format>");
            m_ectx.append("std::format(");
        } else {
            m_driver.m_includes.recordRequiredInclude("#include \"stdlib/builtin/format.hpp\"");
            m_ectx.append("trust::format(");
        }
        m_driver.emitExpr((*fmtArgs)[fmtOffset].get());
        for (size_t i = fmtOffset + 1; i < fmtArgs->size(); ++i) {
            m_ectx.append(", ");
            // Значения понижаются единым входом печати (языковой тип → toString, нативный — std::formatter).
            m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
            m_ectx.append("trust::printArg(");
            m_driver.emitExpr((*fmtArgs)[i].get());
            m_ectx.append(")");
        }
        m_ectx.append(")");
    } else {
        // Текст сообщения - явный (строкифицированное условие) либо из исходника условия.
        std::string condText;
        if (!message.empty()) {
            condText = std::string(message);
        } else {
            const MapperRange crange = cond->range();
            if (!crange.isInvalid()) {
                condText = std::string(m_ectx.m_services.source().textOf(crange));
            } else {
                condText = std::string(requiredText(*cond));
            }
        }
        m_ectx.append("\"");
        m_ectx.append(utils::escapeCppString(condText));
        m_ectx.append("\"");
    }
    m_ectx.append(", " + std::to_string(backtrace ? 1 : 0) + ");\n");
}

void ContractEmitter::emitTrustCheck(const TrustContract& tc) {
    // Проверки генерируются только в assert-режиме (--solver-mode=assert); в прочих - no-op
    // (presence-warning -Wsolver и export/calculate обрабатывает семантика/pipeline).
    if (!analysis::solverAssertEnabled(m_ectx.m_behavioral)) {
        return;
    }
    // Trust-контракт - тот же интринсик intrinsic_assert (единый источник с @assert/@verify).
    emitRuntimeAssert(tc.m_expr.get(), tc.range());
}

void ContractEmitter::emitTrustChecks(const std::vector<AstNodePtr>& trust) {
    // Проверки генерируются только в assert-режиме (--solver-mode=assert).
    if (!analysis::solverAssertEnabled(m_ectx.m_behavioral)) {
        return;
    }
    for (const auto& t : trust) {
        if (t && t->is<TrustContract>()) {
            emitTrustCheck(*t->as<TrustContract>());
        }
    }
}

void ContractEmitter::emitTypeTrustChecks(const std::vector<AstNodePtr>& conds, std::string_view trustName, std::string_view varCpp) {
    // Проверки генерируются только в assert-режиме (--solver-mode=assert).
    if (!analysis::solverAssertEnabled(m_ectx.m_behavioral)) {
        return;
    }
    if (conds.empty()) {
        return;
    }
    // Единственный механизм подстановки «имя типа в условии → значение» — ResultGuard (RAII восстанавливает
    // внешнюю привязку при любом выходе).
    ResultGuard guard(m_ectx, std::string(trustName), std::string(varCpp));
    m_ectx.append("\n"); // проверка - на отдельной строке после ';'
    emitTrustChecks(conds);
}

void ContractEmitter::emitTypeChecksAfterAssignment(const AstNodeBase* expr) {
    // Проверки генерируются только в assert-режиме (--solver-mode=assert).
    if (!analysis::solverAssertEnabled(m_ectx.m_behavioral)) {
        return;
    }
    if (!expr || expr->kind() != ParserToken::Kind::AssignOp) {
        return;
    }
    const auto& assign = static_cast<const Binary&>(*expr);
    const AstNodeBase* left = assign.m_left.get();
    if (!left || left->kind() != ParserToken::Kind::Ident) {
        return; // присваивание не в простую переменную (элемент/поле) - отложено
    }
    // Тип цели присваивания - УЖЕ на узле (AssignOp::lhsType); trust-условия типа - из узла
    // декларации типа (Binary::m_typeDecl, ставит семантика на AssignOp). Никакого трекинга.
    const TypeId typeId = getUnqualifiedType(assign.lhsType.getTypeId());
    if (!assign.m_typeDecl || assign.m_typeDecl->m_trust.empty()) {
        return; // цель не доверенного типа (или тип без trust-условий)
    }
    const std::string_view typeName = m_ectx.m_services.readTypes().store().nameOf(typeId);
    if (typeName.empty()) {
        return;
    }
    // Значение переменной изменилось - проверяем тип-утверждение заново (имя типа → переменная).
    emitTypeTrustChecks(assign.m_typeDecl->m_trust, typeName, m_ectx.cppName(requiredText(*left), CppEntityKind::kValue));
}

// Автономные trust-узлы в последовательности (`@{ [kind:] expr @};` - контракт в теле).
// Привязанные к объявлению пред/пост-условия эмитятся отдельно (см. generateFuncDeclToFile /
// m_trust); здесь - только автономный узел, обрабатываемый visit_TrustContract. В assert-режиме
// эмитятся assert/инвариант; pre/post - проверяются на границах функции, здесь no-op.
void ContractEmitter::visit_TrustContract(const TrustContract& n) {
    // assert (и инвариант) эмитятся как runtime-проверка; pre/post - нет (границы функции).
    if (n.kind == PropertyKind::Assert || n.kind == PropertyKind::Invariant || n.kind == PropertyKind::kUnknown) {
        emitTrustCheck(n);
    }
}

// Элемент контрактного программирования - обрабатывается внутри TrustContract::m_expr
// (old в assert-режиме, forall/exists - только verify-time). Автономно не эмитится. no-op.
void ContractEmitter::visit_TrustElem(const TrustElem& node) {
    (void)node;
}
} // namespace trust
