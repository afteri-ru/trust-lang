#include "semantic/core/macro_expander.hpp"

#include "ast/ident_name.hpp"
#include "ast/token.hpp"
#include "target/cpp_name_codec.hpp"
#include "types/call.hpp"
#include "target/target.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

namespace trust {

ContextMacroExpander::ContextMacroExpander(AnalysisContext& actx)
: m_actx(actx) {
}

bool ContextMacroExpander::onNode(AstNodePtr& node) {
    if (!node) {
        return false;
    }
    if (node->is<ContextMacro>()) {
        expandContextMacro(node);
        return true; // узел заменён (Literal/IdentName) - ядро его не резолвит как имя
    }
    if (node->kind() == ParserToken::Kind::Ident) {
        // Квалификатор @:: foo уже свёрнут в текст идентификатора ("@::foo") - раскрываем
        // текстовой заменой на текущую область имён; затем имя резолвит ядро.
        expandQualifierName(node);
        return false;
    }
    if (node->is<VarDecl>() || node->is<FuncDecl>()) {
        // Раскрытие @:: в имени объявления до регистрации (имя объявления - в text()).
        expandDeclName(node);
        return false;
    }
    if (node->kind() == ParserToken::Kind::TypeDecl) {
        auto& left = node->as<Binary>()->m_left;
        if (left && left->kind() == ParserToken::Kind::Ident) {
            expandQualifierName(left);
        }
        return false;
    }
    if (node->is<JumpStmt>()) {
        // Метка (не переменная) - раскрываем @_FUNCTION_/@::/@_FUNCDNAME_.
        expandLabel(node->as<JumpStmt>()->m_label);
        return false;
    }
    return false;
}

void ContextMacroExpander::expandContextMacro(AstNodePtr& self) {
    auto& cm = static_cast<ContextMacro&>(*self);
    std::string text(cm.text());

    // Снять ведущие маркеры стрингификации (@#/@#'/@#"), их может быть несколько.
    bool stringified = false;
    while (text.rfind("@#", 0) == 0) {
        if (text.size() >= 3 && text[2] == '\'') {
            text.erase(0, 3);
        } else if (text.size() >= 3 && text[2] == '"') {
            text.erase(0, 3);
        } else {
            text.erase(0, 2);
        }
        stringified = true;
    }

    // @_FUNCSIG_ - всегда строковый литерал (сигнатура).
    if (text == "@_FUNCSIG_") {
        if (m_actx.namespaces().requireFunction(cm, "@_FUNCSIG_")) {
            self = std::make_shared<Literal>(ParserToken::Kind::StrChar, m_actx.namespaces().currentFunc()->signature(m_actx.namespaces().namespacePath()));
        }
        return;
    }

    // Один и тот же набор предопределённых контекст-макросов независимо от стрингификации:
    // вычисляем значение имени ОДИН раз, затем оборачиваем в Literal (стрингификация) или IdentName.
    std::string value;
    bool resolved = true;
    if (text == "@_NAMESPACE_" || text == "@::") {
        // Стрингификация - полная область (::ns::name::), имя-аналог - путь (ns::name).
        value = stringified ? std::string(m_actx.namespaces().namespaceFull()) : std::string(m_actx.namespaces().namespacePath());
    } else if (text == "@_FUNCTION_") {
        resolved = m_actx.namespaces().requireFunction(cm, "@_FUNCTION_");
        if (resolved) {
            value = m_actx.namespaces().funcShortName();
        }
    } else if (text == "@_CLASS_") {
        if (const ClassDecl* c = m_actx.namespaces().currentClass()) {
            value = std::string(requiredText(*c));
        }
    } else if (text == "@_FUNCDNAME_") {
        resolved = m_actx.namespaces().requireFunction(cm, "@_FUNCDNAME_");
        if (resolved) {
            value = cppCurrentFuncName();
        }
    } else {
        // Прочие MACRO_CONTEXT ($::, @$$ и т.п.) - не раскрываем, оставляем как имя.
        value = text;
    }
    if (!resolved) {
        return; // @_FUNCTION_/@_FUNCDNAME_ вне функции - уже выдана диагностика
    }
    if (stringified) {
        self = std::make_shared<Literal>(ParserToken::Kind::StrChar, value);
    } else {
        self = std::make_shared<IdentName>(value);
    }
}

std::string ContextMacroExpander::cppCurrentFuncName() const {
    const FuncDecl* fn = m_actx.namespaces().currentFunc();
    if (fn != nullptr && fn->m_isOperator) {
        const std::string_view symbol = op::symbolOfFunction(m_actx.namespaces().funcShortName());
        EXPECT(!symbol.empty() && "cppCurrentFuncName: the current operator function is not registered in the operator registry");
        return m_actx.ctx().target().cppOperatorName(symbol);
    }
    const std::string qualified = m_actx.namespaces().qualifiedFuncName();
    const std::string_view ns = utils::namespacePathOf(qualified);
    const std::string_view shortName = utils::shortNameOf(qualified);
    const std::string cppNs =
        cppNamespacePath(ns, [this](std::string_view prefix, std::string_view segment) { return m_actx.registry().read().hasCppTypeInScope(prefix, segment); });
    if (cppNs.empty()) {
        return utils::cppIdent(shortName);
    }
    return cppNs + "::" + utils::cppIdent(shortName);
}

void ContextMacroExpander::expandQualifierName(AstNodePtr& self) {
    if (!self || self->kind() != ParserToken::Kind::Ident) {
        return;
    }
    static_cast<IdentName&>(*self).expandQualified(m_actx.namespaces().namespacePath());
}

void ContextMacroExpander::expandDeclName(AstNodePtr& self) {
    if (!self) {
        return;
    }
    // VarDecl/FuncDecl - потомки IdentName (имя в text()).
    if (self->kind() == ParserToken::Kind::VarDecl || self->kind() == ParserToken::Kind::FuncDecl) {
        static_cast<IdentName&>(*self).expandQualified(m_actx.namespaces().namespacePath());
    }
}

void ContextMacroExpander::expandLabel(AstNodePtr& self) {
    if (!self) {
        return;
    }
    std::string t(requiredText(*self));
    // Квалифицированная метка вида `func::` (завершающий "::").
    bool qualified = false;
    if (t.size() >= 2 && t.compare(t.size() - 2, 2, "::") == 0) {
        qualified = true;
        t = t.substr(0, t.size() - 2);
    }
    // Снять маркеры стрингификации (для единообразия; метки обычно без них).
    while (t.rfind("@#", 0) == 0) {
        if (t.size() >= 3 && (t[2] == '\'' || t[2] == '"')) {
            t.erase(0, 3);
        } else {
            t.erase(0, 2);
        }
    }

    std::string expanded;
    if (t == "@_FUNCTION_") {
        if (!m_actx.namespaces().requireFunction(*self, "@_FUNCTION_")) {
            return;
        }
        expanded = m_actx.namespaces().funcShortName();
    } else if (t == "@_NAMESPACE_" || t == "@::") {
        expanded = m_actx.namespaces().namespacePath();
    } else if (t == "@_FUNCDNAME_") {
        if (!m_actx.namespaces().requireFunction(*self, "@_FUNCDNAME_")) {
            return;
        }
        // C++-имя - ЕДИНАЯ проекция (целевой кодек scope-пути): квалифицированные функции получают
        // namespace-путь, операторы - operator<sym>; `nameToCpp` по всему имени запрещён.
        expanded = cppCurrentFuncName();
    } else {
        return; // не контекст-макрос - оставляем как есть
    }

    if (qualified) {
        expanded += "::";
    }
    self = std::make_shared<IdentName>(expanded);
}

} // namespace trust
