#include "semantic/verify/naming.hpp"

#include "ast/ast_nodes.hpp"
#include "diag/options.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "session/context.hpp"

#include <cctype>
#include <string>
#include <string_view>

namespace trust {

namespace {

bool isUpper(char c) {
    return std::isupper(static_cast<unsigned char>(c)) != 0;
}

bool isLower(char c) {
    return std::islower(static_cast<unsigned char>(c)) != 0;
}

bool isAlpha(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

bool isDigitOrUnderscore(char c) {
    return std::isdigit(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// Имя без служебного сигила локальности ('$x' → 'x') для читаемых сообщений/правил.
std::string_view bareName(std::string_view name) {
    return (!name.empty() && name.front() == '$') ? name.substr(1) : name;
}

// PascalCase: первая буква заглавная, без '_'.
bool isPascalCase(std::string_view name) {
    if (name.empty() || !isAlpha(name.front()) || !isUpper(name.front())) {
        return false;
    }
    for (const char c : name) {
        if (c == '_') {
            return false;
        }
    }
    return true;
}

// camelCase: первая буква строчная, без '_'.
bool isCamelCase(std::string_view name) {
    if (name.empty() || !isAlpha(name.front()) || !isLower(name.front())) {
        return false;
    }
    for (const char c : name) {
        if (c == '_') {
            return false;
        }
    }
    return true;
}

// snake_case: строчные буквы, цифры и '_'; обязательно есть буква.
bool isSnakeCase(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    bool hasLetter = false;
    for (const char c : name) {
        if (isUpper(c)) {
            return false;
        }
        if (isAlpha(c)) {
            hasLetter = true;
        } else if (!isDigitOrUnderscore(c)) {
            return false;
        }
    }
    return hasLetter;
}

// Шаблон-определение: префикс 'T' + заглавная ('TBigInteger', 'TRational').
bool hasTemplatePrefix(std::string_view name) {
    return name.size() >= 2 && name.front() == 'T' && isUpper(name[1]);
}

// Dunder-имя системного оператора ('_eq_', '_add_'): правило camelCase к нему не применяется
// (рекомендация «объявлять оператор бэктик-литералом» фиксируется в документации, а не здесь —
// на уровне AST символ и dunder-имя уже нормализованы и неразличимы).
bool isSystemName(std::string_view name) {
    return name.size() >= 3 && name.front() == '_' && name.back() == '_';
}

// Библиотечные файлы (stdlib/builtin) — вне области рекомендаций пользовательского кода.
bool isLibraryFile(std::string_view path) {
    return path.find("/stdlib/") != std::string_view::npos || path.find("\\stdlib\\") != std::string_view::npos ||
           path.find("/builtin/") != std::string_view::npos || path.find("\\builtin\\") != std::string_view::npos;
}

} // namespace

NamingHook::NamingHook(AnalysisContext& actx)
: m_actx(actx) {
}

bool NamingHook::isEnabled() const {
    return m_actx.ctx().opts().isEnabled(semantic::FlagKind::Naming);
}

void NamingHook::onDeclare(const Symbol& sym) {
    const AstNodeBase* decl = sym.decl;
    if (decl == nullptr) {
        return;
    }
    const MapperRange range = decl->range();
    if (range.isInvalid()) {
        return;
    }
    // Имя, порождённое макро-раскрытием (напр. entry-функция из `@main`), пользователь не писал —
    // рекомендации к нему не применяются.
    if (!m_actx.ctx().expansionChain(range).empty()) {
        return;
    }
    if (isLibraryFile(m_actx.ctx().fileName(range.begin))) {
        return;
    }
    const std::string_view name = bareName(sym.name);

    switch (decl->kind()) {
    case ParserToken::Kind::TypeDecl: {
        // Объявление типа через `::=`: узел — `Binary` (kind TypeDecl; LHS — trust-имя, RHS — форма),
        // а НЕ сам RecordDecl/ClassDecl (см. completeForwardTypeName). Категория/шаблонность — по RHS.
        const auto& typeCreate = *decl->as<Binary>();
        bool isTemplate = false;
        if (const AstNodeBase* rhs = typeCreate.m_right.get()) {
            if (rhs->kind() == ParserToken::Kind::StructDecl) {
                isTemplate = static_cast<const RecordDecl&>(*rhs).m_templateParams.has_value();
            } else if (rhs->kind() == ParserToken::Kind::ClassDecl) {
                isTemplate = static_cast<const ClassDecl&>(*rhs).m_templateParams.has_value();
            }
        }
        checkTypeLike(name, isTemplate, range);
        break;
    }
    case ParserToken::Kind::ClassDecl: {
        const auto& classDecl = static_cast<const ClassDecl&>(*decl);
        checkTypeLike(name, classDecl.m_templateParams.has_value(), range);
        break;
    }
    case ParserToken::Kind::StructDecl: {
        const auto& recordDecl = static_cast<const RecordDecl&>(*decl);
        checkTypeLike(name, recordDecl.m_templateParams.has_value(), range);
        break;
    }
    case ParserToken::Kind::FuncDecl: {
        const auto& funcDecl = static_cast<const FuncDecl&>(*decl);
        if (funcDecl.m_templateParams.has_value()) {
            checkTemplateType(name, range);
            break;
        }
        if (!isSystemName(name)) {
            checkFunction(name, range);
        }
        break;
    }
    case ParserToken::Kind::VarDecl: {
        if (!sym.name.empty() && sym.name.front() == '$') {
            checkLocal(name, range);
        }
        break;
    }
    default:
        break;
    }
}

void NamingHook::checkTypeLike(std::string_view name, bool isTemplate, MapperRange range) {
    if (isTemplate) {
        checkTemplateType(name, range);
        return;
    }
    if (!isPascalCase(name)) {
        m_actx.ctx().report(range, semantic::DiagId::NamingClass, "type/class name '{}' should be PascalCase (recommendation; -Wnaming)", name);
    }
}

void NamingHook::checkTemplateType(std::string_view name, MapperRange range) {
    if (!hasTemplatePrefix(name)) {
        m_actx.ctx().report(range, semantic::DiagId::NamingTemplate, "template name '{}' should have a 'T' prefix (recommendation; -Wnaming)", name);
    }
}

void NamingHook::checkFunction(std::string_view name, MapperRange range) {
    if (!isCamelCase(name)) {
        m_actx.ctx().report(range, semantic::DiagId::NamingFunction, "function/method name '{}' should be camelCase (recommendation; -Wnaming)", name);
    }
}

void NamingHook::checkLocal(std::string_view name, MapperRange range) {
    if (!isSnakeCase(name)) {
        m_actx.ctx().report(range, semantic::DiagId::NamingLocal, "local variable name '{}' should be snake_case (recommendation; -Wnaming)", name);
    }
}

} // namespace trust