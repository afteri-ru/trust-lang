#include "semantic/diag.hpp"

// Реализация NativeRefHook — диагностики нативных (сырых) C++-ссылок NR1–NR4
// (см. include/semantic/nativeref.hpp).

#include "semantic/ref/nativeref.hpp"
#include "semantic/core/local_name.hpp"

#include "ast/binary_op.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/nodes/expr_nodes.hpp"
#include "attrs/attr_pool.hpp"
#include "ir/place_root.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"

#include <map>
#include <utility>

namespace trust {

NativeRefHook::NativeRefHook(AnalysisContext& actx)
: m_actx(actx) {
    m_frames.emplace_back(); // глобальный скоуп (depth >= 1)
}

void NativeRefHook::enterScope() {
    m_frames.emplace_back();
}

void NativeRefHook::exitScope() {
    if (m_frames.size() > 1) {
        m_frames.pop_back();
    }
}

std::optional<RefType> NativeRefHook::nativeKindOfTypeNode(const AstNodeBase* typeNode) {
    if (!typeNode) {
        return std::nullopt;
    }
    const auto k = refKindOfTypeNode(typeNode);
    if (k.has_value() && isViewRefKind(*k)) {
        return *k;
    }
    return std::nullopt;
}

std::optional<RefType> NativeRefHook::nativeKindOfTypeSpec(const AstNodeBase* typeNode, const AttrPool& attrs) {
    if (!typeNode) {
        return std::nullopt;
    }
    const auto k = refKindOfTypeSpec(typeNode, attrs);
    if (k.has_value() && isViewRefKind(*k)) {
        return *k;
    }
    return std::nullopt;
}

static std::optional<RefType> nativeKindOfTypeId(TypeId tid) {
    if (tid == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const std::optional<RefType> rt = typeRefOf(tid);
    return (rt.has_value() && isViewRefKind(*rt)) ? rt : std::nullopt;
}

void NativeRefHook::registerNativeVar(const Symbol& sym, RefType kind) {
    if (!sym.decl || sym.decl->kind() != ParserToken::Kind::VarDecl) {
        return;
    }
    const std::string bare = bareLocalName(requiredText(*sym.decl));
    if (bare.empty() || bare == "_") {
        return;
    }
    // NR2: нативная ссылка в статической/глобальной/TLS-переменной - утечка времени жизни.
    // ИСКЛЮЧЕНИЕ: pointee строкового литерала живёт статически (на всё время программы), поэтому
    // `const char* p = "..."` не утекает по времени жизни. Не-литеральный инициализатор (число,
    // локальный адрес и т.п.) исключения не получает — fail-closed.
    if (sym.storage == Storage::Static || sym.storage == Storage::Global || sym.storage == Storage::ThreadLocal) {
        const auto& vd = static_cast<const VarDecl&>(*sym.decl);
        const AstNodeBase* init = vd.m_initializer.get();
        if (init == nullptr || !is_string_literal_kind(init->kind())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeReferenceCannot, sym.decl->range(), bare);
            return;
        }
    }
    const size_t depth = m_frames.size();
    m_frames.back().nativeVars[bare] = {depth, kind};
}

void NativeRefHook::onDeclare(const Symbol& sym) {
    if (!sym.decl || sym.decl->kind() != ParserToken::Kind::VarDecl) {
        return;
    }
    std::optional<RefType> nativeKind = nativeKindOfTypeId(sym.type.getTypeId());
    if (!nativeKind.has_value()) {
        const auto& vd = static_cast<const VarDecl&>(*sym.decl);
        nativeKind = nativeKindOfTypeNode(vd.m_type.get());
    }
    if (nativeKind.has_value()) {
        registerNativeVar(sym, *nativeKind);
    }
}

void NativeRefHook::checkFuncSignature(const FuncDecl& fn) {
    if (!fn.hasBody()) {
        return;
    }
    // NR1a: нативные символьные маркеры в параметрах запрещены (атрибут-указатели разрешены).
    if (fn.m_params) {
        for (const auto& p : *fn.m_params) {
            if (p && p->is<Parameter>()) {
                const auto& pd = static_cast<const Parameter&>(*p);
                const std::optional<RefType> pk = pd.m_type ? nativeKindOfTypeNode(pd.m_type.get()) : std::nullopt;
                if (pk.has_value()) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeReferenceIs, pd.m_type->range());
                }
            }
        }
    }
}

void NativeRefHook::checkReturnEscape(const FuncDecl& fn) const {
    if (fn.m_type == nullptr || !fn.hasBody() || fn.body() == nullptr) {
        return;
    }
    const std::optional<RefType> returnKind = nativeKindOfTypeSpec(fn.m_type.get(), m_actx.ctx().attrs());
    if (!returnKind.has_value() || !isViewRefKind(*returnKind)) {
        return;
    }
    // Строковый литерал живёт статически; значение параметра/глобала и результат вызова
    // локального адреса не содержат. Опасны локальное значение/адрес и локальный нативный
    // указатель, инициализированный адресом локального источника.
    std::map<const AstNodeBase*, const VarDecl*> locals;
    const auto collectLocals = [&](const auto& self, const AstNodeBase& node) -> void {
        if (&node != &fn && node.is<FuncDecl>()) {
            return;
        }
        if (node.kind() == ParserToken::Kind::VarDecl) {
            if (const auto* vd = node.as<VarDecl>(); vd != nullptr) {
                locals.emplace(vd, vd);
            }
        }
        for (const auto& child : node.children()) {
            if (child) {
                self(self, *child);
            }
        }
    };
    for (const AstNodePtr& stmt : *fn.body()) {
        if (stmt) {
            collectLocals(collectLocals, *stmt);
        }
    }
    const auto escapesLocal = [&](const auto& self, const AstNodeBase* e, int depth) -> bool {
        if (e == nullptr || depth > 16 || is_string_literal_kind(e->kind())) {
            return false;
        }
        const AstNodeBase* root = flow::placeRoot(e);
        if (root == nullptr) {
            return false;
        }
        const auto it = locals.find(root);
        if (it == locals.end()) {
            return false; // параметр/глобал/внешний владелец
        }
        const VarDecl* vd = it->second;
        const std::optional<RefType> inferredKind = nativeKindOfTypeId(vd->inferredType.getTypeId());
        const std::optional<RefType> annotatedKind = nativeKindOfTypeSpec(vd->m_type.get(), m_actx.ctx().attrs());
        if ((inferredKind.has_value() || annotatedKind.has_value()) && vd->m_initializer) {
            return self(self, vd->m_initializer.get(), depth + 1);
        }
        return true; // адрес/ссылка на локальное значение
    };
    const AstNodeBase* escapeSite = nullptr;
    const auto checkReturns = [&](const auto& self, const AstNodeBase& node) -> void {
        if (escapeSite != nullptr) {
            return;
        }
        if (&node != &fn && node.is<FuncDecl>()) {
            return;
        }
        if (node.is<JumpStmt>() && node.kind() == ParserToken::Kind::ReturnStmt) {
            if (escapesLocal(escapesLocal, node.as<JumpStmt>()->m_value.get(), 0)) {
                escapeSite = node.as<JumpStmt>()->m_value.get();
            }
            return;
        }
        for (const auto& child : node.children()) {
            if (child) {
                self(self, *child);
            }
        }
    };
    for (const AstNodePtr& stmt : *fn.body()) {
        if (stmt) {
            checkReturns(checkReturns, *stmt);
        }
    }
    if (escapeSite != nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeReference, escapeSite->range());
    }
}

void NativeRefHook::finalize() {
    for (const FuncDecl* fn : m_returnFunctions) {
        checkReturnEscape(*fn);
    }
}

const std::pair<size_t, RefType>* NativeRefHook::findNativeVar(const std::string& bare) const {
    for (auto it = m_frames.rbegin(); it != m_frames.rend(); ++it) {
        auto found = it->nativeVars.find(bare);
        if (found != it->nativeVars.end()) {
            return &found->second;
        }
    }
    return nullptr;
}

bool NativeRefHook::exprProducesNativeRef(const AstNodeBase* e) const {
    if (!e) {
        return false;
    }
    if (e->kind() == ParserToken::Kind::Ident) {
        const std::string n = bareLocalName(requiredText(*e));
        return !n.empty() && n != "_" && findNativeVar(n) != nullptr;
    }
    if (e->kind() == ParserToken::Kind::CallExpr) {
        // Вызов функции, возвращающей нативную ссылку (нативная C++-функция или forward-объявление
        // `%foo() : %& Type;`): результат - нативная ссылка. Возврат нативных из ОПРЕДЕЛЕНИЙ
        // запрещён (NR1), но вызов уже существующих нативных функций с нативным возвратом допустим.
        const auto& call = static_cast<const CallExpr&>(*e);
        if (!call.m_callee) {
            return false;
        }
        const Symbol* sym = m_actx.symbols().resolve(requiredText(*call.m_callee));
        if (sym && sym->type.getTypeId() != INVALID_TYPE_ID) {
            const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(sym->type.getTypeId());
            if (fd && nativeKindOfTypeId(fd->returnType).has_value()) {
                return true;
            }
        }
        return false;
    }
    return false;
}

void NativeRefHook::checkAssignIntoOuterNative(const Binary& b) {
    // NR3: сохранение нативной ссылки в переменную, объявленную во ВНЕШНЕМ (более высоком) скоупе.
    if (!b.m_left || b.m_left->kind() != ParserToken::Kind::Ident) {
        return;
    }
    const std::string lhs = bareLocalName(requiredText(*b.m_left));
    if (lhs.empty() || lhs == "_") {
        return;
    }
    const auto* info = findNativeVar(lhs);
    if (!info) {
        return; // LHS - не нативная переменная
    }
    if (!exprProducesNativeRef(b.m_right.get())) {
        return; // присваивается не нативная ссылка
    }
    if (info->first < m_frames.size()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotStore, b.range(), lhs);
    }
}

void NativeRefHook::checkSwapNativeAcrossScopes(const Binary& b) {
    // NR4: swap нативных ссылок, определённых на разных уровнях скоупов - запрещено.
    if (!b.m_left || b.m_left->kind() != ParserToken::Kind::Ident || !b.m_right || b.m_right->kind() != ParserToken::Kind::Ident) {
        return;
    }
    const std::string l = bareLocalName(requiredText(*b.m_left));
    const std::string r = bareLocalName(requiredText(*b.m_right));
    if (l.empty() || r.empty() || l == "_" || r == "_") {
        return;
    }
    const auto* li = findNativeVar(l);
    const auto* ri = findNativeVar(r);
    if (!li || !ri) {
        return; // оба операнда должны быть нативными
    }
    if (li->first != ri->first) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotSwapNative, b.range(), l, r);
    }
}

bool NativeRefHook::onNode(AstNodePtr& node) {
    if (!node) {
        return false;
    }
    const auto kind = node->kind();

    // NR1a: нативные маркеры в параметрах; NR1-возврат проверяется в finalize() (после имён).
    if (kind == ParserToken::Kind::FuncDecl) {
        const auto& fn = static_cast<const FuncDecl&>(*node);
        checkFuncSignature(fn);
        if (fn.hasBody()) {
            m_returnFunctions.push_back(&fn);
        }
        return false;
    }

    // NR3/NR4: сохранение нативной ссылки во внешний скоуп и swap на разных уровнях.
    if (kind == ParserToken::Kind::AssignOp) {
        const auto& b = static_cast<const Binary&>(*node);
        if (isSwapOp(b.m_op)) {
            checkSwapNativeAcrossScopes(b);
        } else if (isPlainAssignOp(b.m_op)) {
            checkAssignIntoOuterNative(b);
        }
        return false;
    }

    return false;
}

} // namespace trust
