#include "semantic/core/macro_expander.hpp"

#include "ast/ident_name.hpp"
#include "ast/token.hpp"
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
        // Метка (не переменная) - раскрываем @__FUNCTION__/@::/@__FUNCDNAME__.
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

    // @__FUNCSIG__ - всегда строковый литерал (сигнатура).
    if (text == "@__FUNCSIG__") {
        if (m_actx.namespaces().requireFunction(cm, "@__FUNCSIG__")) {
            self = std::make_shared<Literal>(ParserToken::Kind::StrChar, m_actx.namespaces().currentFunc()->signature(m_actx.namespaces().namespacePath()));
        }
        return;
    }

    // Один и тот же набор предопределённых контекст-макросов независимо от стрингификации:
    // вычисляем значение имени ОДИН раз, затем оборачиваем в Literal (стрингификация) или IdentName.
    std::string value;
    bool resolved = true;
    if (text == "@__NAMESPACE__" || text == "@::") {
        // Стрингификация - полная область (::ns::name::), имя-аналог - путь (ns::name).
        value = stringified ? std::string(m_actx.namespaces().namespaceFull()) : std::string(m_actx.namespaces().namespacePath());
    } else if (text == "@__FUNCTION__") {
        resolved = m_actx.namespaces().requireFunction(cm, "@__FUNCTION__");
        if (resolved) {
            value = m_actx.namespaces().funcShortName();
        }
    } else if (text == "@__CLASS__") {
        if (const ClassDecl* c = m_actx.namespaces().currentClass()) {
            value = std::string(requiredText(*c));
        }
    } else if (text == "@__FUNCDNAME__") {
        resolved = m_actx.namespaces().requireFunction(cm, "@__FUNCDNAME__");
        if (resolved) {
            value = cppCurrentFuncName();
        }
    } else {
        // Прочие MACRO_CONTEXT ($::, @$$ и т.п.) - не раскрываем, оставляем как имя.
        value = text;
    }
    if (!resolved) {
        return; // @__FUNCTION__/@__FUNCDNAME__ вне функции - уже выдана диагностика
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
    return utils::qualifiedCppName(m_actx.namespaces().qualifiedFuncName());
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
    if (t == "@__FUNCTION__") {
        if (!m_actx.namespaces().requireFunction(*self, "@__FUNCTION__")) {
            return;
        }
        expanded = m_actx.namespaces().funcShortName();
    } else if (t == "@__NAMESPACE__" || t == "@::") {
        expanded = m_actx.namespaces().namespacePath();
    } else if (t == "@__FUNCDNAME__") {
        if (!m_actx.namespaces().requireFunction(*self, "@__FUNCDNAME__")) {
            return;
        }
        // C++-имя - ЕДИНАЯ проекция (qualifiedCppName): квалифицированные функции получают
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
