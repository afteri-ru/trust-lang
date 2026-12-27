#include "semantic/diag.hpp"

// Текущая позиция в скоуп-стеке: namespace-путь (с кэшем), функция/класс, признаки скоупа.
#include "semantic/core/namespace_scope.hpp"

#include "symbols/scope_path.hpp"
#include "session/context.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "target/cpp_include.hpp"
#include "diag/diag.hpp"
#include "utils/strings.hpp"

#include <utility>

namespace trust {

namespace {

/// Аргументы атрибута `attr_name` со ВСЕХ объемлющих namespace-областей (внутренняя→внешняя).
/// Единственный обход факта области; аксессоры применяют свою проекцию (include-директива/имя lib).
std::vector<std::string> collectScopeAttributeArgs(const SymbolTable& symbols, const AttrPool& pool, std::string_view attr_name) {
    std::vector<std::string> result;
    const auto id = pool.lookup(attr_name);
    if (!id.has_value()) {
        return result;
    }
    symbols.forEachScope([&](const Scope& s) {
        if (!s.creator || s.creator->kind() != ParserToken::Kind::ScopeBlock) {
            return;
        }
        const auto& sb = static_cast<const ScopeBlock&>(*s.creator);
        if (!sb.isNamespaceScope()) {
            return;
        }
        const std::vector<std::string>* args = sb.attr_args(*id);
        if (args == nullptr) {
            return;
        }
        for (const std::string& arg : *args) {
            if (!arg.empty()) {
                result.push_back(arg);
            }
        }
    });
    return result;
}

} // namespace

NamespaceScope::NamespaceScope(Context& ctx, const SymbolTable& symbols)
: m_ctx(ctx)
, m_symbols(symbols) {
}

std::string NamespaceScope::namespacePath() const {
    // Конфигурация стека однозначно задаётся (depth, creator): узел-создатель скоупа
    // посещается в обходе ОДИН раз, поэтому повторный вход с теми же координатами = тот же путь.
    const std::size_t depth = m_symbols.depth();
    const AstNodeBase* creator = m_symbols.currentCreator();
    if (m_pathDepth == depth && m_pathCreator == creator) {
        return m_path;
    }
    // Сегменты каждой области имён собираются по скоупам (внутри наружу), затем
    // последовательность скоупов разворачивается: путь - от внешней к внутренней.
    struct ScopeGroup {
        std::vector<std::string> names;
        TypeScopeRole role = TypeScopeRole::kNamespace;
    };
    std::vector<ScopeGroup> scopeSegs;
    m_symbols.forEachScope([&](const Scope& s) {
        // Класс/record (скоуп с creator=ClassDecl/StructDecl): имя типа — сегмент области имён,
        // чтобы `@::`/`@_NAMESPACE_` внутри тела раскрывались в `ns::Type`, а статический член
        // `@::field` → `ns::Type::field` (регистрируется как статическая переменная). Record —
        // та же класс-скоуп, что и нативный ClassDecl.
        if (s.creator && s.creator->kind() == ParserToken::Kind::ClassDecl) {
            scopeSegs.push_back({{std::string(static_cast<const ClassDecl*>(s.creator)->text())}, TypeScopeRole::kTypeScope});
            return;
        }
        if (s.creator && s.creator->kind() == ParserToken::Kind::StructDecl) {
            scopeSegs.push_back({{std::string(static_cast<const RecordDecl*>(s.creator)->text())}, TypeScopeRole::kTypeScope});
            return;
        }
        if (!s.creator || s.creator->kind() != ParserToken::Kind::ScopeBlock) {
            return;
        }
        const auto& sb = static_cast<const ScopeBlock&>(*s.creator);
        const std::string_view text = sb.text();
        const bool isCodeBlock = text.empty() || text == "{";
        const bool isGlobalNs = text == "::";
        const bool isLabel = !isCodeBlock && !sb.is_hidden() && !isGlobalNs && text.find("::") == std::string_view::npos;
        if (isCodeBlock || isLabel || sb.is_hidden() || isGlobalNs) {
            return;
        }
        // Область имён: "ns::name::" / "::ns::name". Разбор сегментов — единая точка
        // `symbols/scope_path.hpp` (та же, что у экспорт-поверхности модуля).
        ScopeGroup group;
        for (const std::string_view seg : namespaceSegmentsOf(text)) {
            group.names.emplace_back(seg);
        }
        scopeSegs.push_back(std::move(group));
    });

    std::string result;
    std::vector<TypeScopeRole> roles;
    for (auto it = scopeSegs.rbegin(); it != scopeSegs.rend(); ++it) { // от внешней к внутренней
        for (const auto& seg : it->names) {
            if (!result.empty()) {
                result += "::";
            }
            result += seg;
            roles.push_back(it->role);
        }
    }
    m_path = std::move(result);
    m_pathRoles = std::move(roles);
    m_pathDepth = depth;
    m_pathCreator = creator;
    return m_path;
}

const std::vector<TypeScopeRole>& NamespaceScope::namespaceRoles() const {
    (void)namespacePath(); // обновляет кэш пути и ролей для текущих (depth, creator)
    return m_pathRoles;
}

std::string NamespaceScope::namespaceFull() const {
    // Глобальная область — ровно "::" (без удвоения разделителя).
    const std::string path = namespacePath();
    if (path.empty()) {
        return "::";
    }
    return "::" + path + "::";
}

std::vector<std::string> NamespaceScope::scopeIncludeDirectives() const {
    // Окно целевого стандарта применяется PER-SCOPE: у каждой области свой `@[include@]` со своим окном.
    std::vector<std::string> result;
    const auto id = m_ctx.attrs().lookup(attr::Include);
    if (!id.has_value()) {
        return result;
    }
    const std::optional<CppStandard> target = m_ctx.target().cppStandardLevel();
    m_symbols.forEachScope([&](const Scope& s) {
        if (!s.creator || s.creator->kind() != ParserToken::Kind::ScopeBlock) {
            return;
        }
        const auto& sb = static_cast<const ScopeBlock&>(*s.creator);
        if (!sb.isNamespaceScope()) {
            return;
        }
        const std::vector<std::string>* args = sb.attr_args(*id);
        if (args == nullptr) {
            return;
        }
        for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
            if (cppIncludeActiveAt(entry, target)) {
                result.push_back(includeDirective(entry.header));
            }
        }
    });
    return result;
}

std::vector<std::string> NamespaceScope::scopeLinkLibs() const {
    return collectScopeAttributeArgs(m_symbols, m_ctx.attrs(), attr::Link);
}

const FuncDecl* NamespaceScope::currentFunc() const {
    const FuncDecl* result = nullptr;
    // forEachScope идёт от внутреннего скоупа к глобальному - первый FuncDecl и есть текущий.
    m_symbols.forEachScope([&](const Scope& s) {
        if (!result && s.creator && s.creator->kind() == ParserToken::Kind::FuncDecl) {
            result = static_cast<const FuncDecl*>(s.creator);
        }
    });
    return result;
}

const ClassDecl* NamespaceScope::currentClass() const {
    const ClassDecl* result = nullptr;
    // forEachScope идёт от внутреннего скоупа к глобальному - первый ClassDecl и есть текущий.
    m_symbols.forEachScope([&](const Scope& s) {
        if (!result && s.creator && s.creator->kind() == ParserToken::Kind::ClassDecl) {
            result = static_cast<const ClassDecl*>(s.creator);
        }
    });
    return result;
}

bool NamespaceScope::insideTypeBody() const {
    bool result = false;
    // forEachScope идёт от внутреннего скоупа к глобальному: достаточно одного творца-типа.
    m_symbols.forEachScope([&](const Scope& s) {
        if (!result && s.creator && (s.creator->kind() == ParserToken::Kind::StructDecl || s.creator->kind() == ParserToken::Kind::ClassDecl)) {
            result = true;
        }
    });
    return result;
}

bool NamespaceScope::hasImplicitReceiver() const {
    if (currentTypeBodyId() == INVALID_TYPE_ID) {
        return false;
    }
    const FuncDecl* fn = currentFunc();
    if (fn == nullptr || fn->isLambda()) {
        return false;
    }
    return !utils::isStaticName(fn->text());
}

TypeId NamespaceScope::currentTypeBodyId() const {
    TypeId result = INVALID_TYPE_ID;
    // forEachScope идёт от внутреннего скоупа к глобальному: первый творец-тип и есть текущий.
    m_symbols.forEachScope([&](const Scope& s) {
        if (result == INVALID_TYPE_ID && s.creator != nullptr &&
            (s.creator->kind() == ParserToken::Kind::StructDecl || s.creator->kind() == ParserToken::Kind::ClassDecl)) {
            // RecordDecl/ClassDecl - Decl (IdentName): идентичность типа материализована семантикой.
            result = static_cast<const IdentName*>(s.creator)->resolvedTypeId;
        }
    });
    return result;
}

std::string NamespaceScope::funcShortName() const {
    const FuncDecl* f = currentFunc();
    if (!f) {
        return {};
    }
    // Имя функции — trust-идентификатор объявления (нативное имя — отдельный факт).
    return std::string(requiredText(*f));
}

std::string NamespaceScope::qualifiedFuncName() const {
    std::string ns = namespacePath();
    std::string name = funcShortName();
    if (name.empty()) {
        return ns;
    }
    return utils::qualifyTrustName(ns, name);
}

bool NamespaceScope::requireFunction(const AstNodeBase& node, const char* macro) const {
    if (currentFunc()) {
        return true;
    }
    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticMacro, node.range(), macro);
    return false;
}

bool NamespaceScope::isInLocalScope() const {
    bool isLocal = false;
    m_symbols.forEachScope([&](const Scope& s) {
        if (s.creator && s.creator->kind() == ParserToken::Kind::FuncDecl) {
            isLocal = true;
        }
    });
    return isLocal;
}

bool NamespaceScope::isInLoop() const {
    bool inLoop = false;
    m_symbols.forEachScope([&](const Scope& s) {
        if (s.creator && (s.creator->kind() == ParserToken::Kind::WhileStmt || s.creator->kind() == ParserToken::Kind::DoWhileStmt)) {
            inLoop = true;
        }
    });
    return inLoop;
}

PropertyKind NamespaceScope::currentTrustKind() const {
    PropertyKind result = PropertyKind::kUnknown;
    m_symbols.forEachScope([&](const Scope& s) {
        if (result == PropertyKind::kUnknown && s.creator && s.creator->kind() == ParserToken::Kind::TrustContract) {
            result = static_cast<const TrustContract&>(*s.creator).kind;
        }
    });
    return result;
}

} // namespace trust
