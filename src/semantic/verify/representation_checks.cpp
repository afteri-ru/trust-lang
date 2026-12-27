// Контекстная валидность и представимость конструкций ([diag.layer-matches-check]/[codegen.not-validator]): пользовательски-выразимые
// условия проверяются на успешной типизированной AST до HIR/кодогена; кодоген генерирует
// валидный C++ и проверяет только внутренний контракт (ICE).
#include "semantic/verify/representation_checks.hpp"
#include "semantic/diag.hpp"

#include "session/context.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/token_base.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "analysis/builtin_class.hpp"
#include "analysis/builtin_catalog.hpp"
#include "symbols/scope_path.hpp"
#include "target/cpp_name_parts.hpp"
#include "target/cpp_features.hpp"
#include "target/cpp_include.hpp"
#include "target/cpp_standard.hpp"
#include "types/call/operator_registry.hpp"
#include "types/group.hpp"
#include "types/names.hpp"
#include "types/registry/reference_contract_of.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/intrinsics.hpp"
#include "types/type_data.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

namespace {

/// Предикат «C++-имя типа требует C++-linkage» (зеркало `requiresCppLinkage` по рендеру
/// C++-имени): true, если имя содержит `::` или `<` (namespace-путь / шаблон / std::function).
[[nodiscard]] bool typeRequiresCppLinkage(Context& ctx, TypeId id) {
    if (id == INVALID_TYPE_ID) {
        return true; // отсутствие типа = Any (C++-имя `trust::Any`)
    }
    const TypeReadModel& reg = ctx.readTypes();
    const TypeStore& store = reg.store();
    const TypeId canon = store.desugaredTypeId(id);
    if (canon == INVALID_TYPE_ID) {
        return true;
    }
    if (typeGroupOf(canon) == Group::kVoid) {
        return false;
    }
    if (const std::optional<ReferenceContract> contract = resolveReferenceContract(canon, reg, ctx.types().annotations());
        contract.has_value() && contract->isReference()) {
        if (contract->has(kCapView)) {
            const TypeId pointee = reg.store().getPointeeType(canon);
            return pointee == INVALID_TYPE_ID || typeRequiresCppLinkage(ctx, pointee);
        }
        return true;
    }
    if (store.getTypeDataAs<FunctionTypeData>(canon) != nullptr || store.isTensorType(canon) || store.isSparseTensorType(canon) ||
        store.getTypeDataAs<TupleTypeData>(canon) != nullptr || store.getTypeDataAs<TypeSetTypeData>(canon) != nullptr) {
        return true;
    }
    if (store.isNativeTemplateType(canon)) {
        return !store.nativeTemplateArgs(canon).empty();
    }
    if (const auto* enumData = store.getTypeDataAs<EnumTypeData>(canon)) {
        if (enumData->cppName.empty()) {
            return !store.namespacePath(canon).empty() || store.instanceOf(canon).has_value();
        }
        return requiresCppLinkage(enumData->cppName);
    }
    if (store.isRecordType(canon) || store.getTypeDataAs<VariantTypeData>(canon) != nullptr) {
        return !store.namespacePath(canon).empty() || store.instanceOf(canon).has_value();
    }
    if (store.isNativeClassType(canon)) {
        const std::string_view cpp = ctx.target().typeCppFacts().cppNameOf(store.cppFactsKeyOf(canon));
        return cpp.empty() || requiresCppLinkage(cpp);
    }
    if (const auto* refData = store.getTypeDataAs<RefTypeData>(canon)) {
        return refData->pointeeType == INVALID_TYPE_ID || typeRequiresCppLinkage(ctx, refData->pointeeType);
    }
    if (store.getTypeDataAs<TemplateParamTypeData>(canon) != nullptr || store.getTypeDataAs<TemplateValueTypeData>(canon) != nullptr) {
        return true;
    }
    const std::string_view cpp = ctx.target().typeCppFacts().cppNameOf(store.cppFactsKeyOf(canon));
    return !cpp.empty() && requiresCppLinkage(cpp);
}

class RepresentationChecker {
  public:
    explicit RepresentationChecker(Context& ctx)
    : m_ctx(ctx) {}

    void run(const std::vector<AstNodePtr>& roots) {
        for (const AstNodePtr& root : roots) {
            if (!root) {
                continue;
            }
            const bool saved = m_state.executable;
            if (!root->is<ModuleNode>()) {
                const bool namespaceScope = root->is<ScopeBlock>() && [](const ScopeBlock& sb) {
                    const std::string_view text = sb.text();
                    return text == "::" || text.find("::") != std::string_view::npos || sb.is_hidden();
                }(static_cast<const ScopeBlock&>(*root));
                if (!namespaceScope) {
                    m_state.executable = true; // прямой список операторов (синтетические/скрипт-последовательности)
                }
            }
            visitNode(root);
            m_state.executable = saved;
        }
    }

  private:
    struct State {
        bool inFunction = false;
        bool inMemberFunction = false;
        bool inTypeBody = false;
        int catchDepth = 0;
        bool executable = false;
        bool allowedStructuralSet = false;
        bool inTemplateBound = false;
        bool allowVoidType = false;
        bool inTemplateArgument = false;
        std::vector<std::string> namespaces;
    };

    void visitNode(const AstNodePtr& nodePtr) {
        if (!nodePtr) {
            return;
        }
        const AstNodeBase& node = *nodePtr;
        checkStdAttributes(node);
        if (node.is<ModuleNode>()) {
            visitModule(static_cast<const ModuleNode&>(node));
            return;
        }
        if (node.kind() == ParserToken::Kind::IfStmt) {
            checkIfStd(static_cast<const IfStmt&>(node));
        } else if (node.kind() == ParserToken::Kind::AwaitExpr) {
            requireFeature(node.range(), CppFeature::Coroutines, "co_await");
        } else if (node.kind() == ParserToken::Kind::WhenAll || node.kind() == ParserToken::Kind::WhenAny) {
            requireFeature(node.range(), CppFeature::Coroutines, "co_await");
        }
        if (node.is<ScopeBlock>()) {
            visitScopeBlock(static_cast<const ScopeBlock&>(node));
        } else if (node.is<FuncDecl>()) {
            visitFuncDecl(static_cast<const FuncDecl&>(node));
        } else if (node.is<VarDecl>()) {
            visitVarDecl(static_cast<const VarDecl&>(node));
        } else if (node.is<ClassDecl>()) {
            visitClassDecl(static_cast<const ClassDecl&>(node));
        } else if (node.is<RecordDecl>()) {
            visitRecordDecl(static_cast<const RecordDecl&>(node));
        } else if (node.kind() == ParserToken::Kind::TryCatchStmt) {
            visitTryCatch(static_cast<const TryCatchStmt&>(node));
        } else if (node.kind() == ParserToken::Kind::ThrowStmt) {
            visitThrow(static_cast<const JumpStmt&>(node));
        } else if (node.kind() == ParserToken::Kind::MemberAccess) {
            visitMemberAccess(static_cast<const Binary&>(node));
        } else if (node.kind() == ParserToken::Kind::TypeName) {
            visitTypeName(static_cast<const IdentType&>(node));
        } else if (node.is<Parameter>()) {
            visitParameter(static_cast<const Parameter&>(node));
        } else if (node.is<TemplateParam>()) {
            visitTemplateParam(static_cast<const TemplateParam&>(node));
        } else if (node.kind() == ParserToken::Kind::TypeDecl) {
            visitTypeDecl(static_cast<const Binary&>(node));
        } else if (node.kind() == ParserToken::Kind::CallExpr) {
            visitCallExpr(static_cast<const CallExpr&>(node));
        } else if (node.kind() == ParserToken::Kind::ArrayInit) {
            visitArrayInit(static_cast<const DictLiteralNode&>(node));
        } else if (node.is<Binary>()) {
            checkOperatorCallStd(node, ast::callSiteOf(static_cast<const Binary&>(node)));
            visitChildren(node);
        } else if (node.is<RefTakeExpr>()) {
            checkOperatorCallStd(node, ast::callSiteOf(static_cast<const RefTakeExpr&>(node)));
            visitChildren(node);
        } else {
            visitChildren(node);
        }
    }

    void visitChildren(const AstNodeBase& node) {
        for (const AstNodePtr& child : node.children()) {
            visitNode(child);
        }
    }

    [[nodiscard]] CppStdWindow declaredWindowOf(const AstNodeAttr& node) const {
        const AttrPool& pool = m_ctx.attrs();
        const std::optional<AttrId> cppStdId = pool.lookup(attr::CppStd);
        const std::optional<AttrId> includeId = pool.lookup(attr::Include);
        const std::vector<std::string>* cppStdArgs = (cppStdId.has_value() && node.has_attr(*cppStdId)) ? node.attr_args(*cppStdId) : nullptr;
        const std::vector<std::string>* includeArgs = (includeId.has_value() && node.has_attr(*includeId)) ? node.attr_args(*includeId) : nullptr;
        return effectiveDeclStdWindow(cppStdArgs, includeArgs);
    }

    void requireStandard(MapperRange range, std::string_view what, CppStandard required) const {
        checkDeclaredWindow(range, what, CppStdWindow{required, std::nullopt});
    }

    void requireFeature(MapperRange range, CppFeature feature, std::string_view what) const { requireStandard(range, what, cppFeatureMinStandard(feature)); }

    void checkDeclaredWindow(MapperRange range, std::string_view what, const CppStdWindow& window) const {
        if (window.min.has_value() && !m_ctx.target().supportsCppStandard(*window.min)) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticCppStandardTooLow, range, what, cppStandardSpelling(*window.min),
                                     m_ctx.target().targetInfo().cpp_standard);
            return;
        }
        if (window.removed.has_value()) {
            const std::optional<CppStandard> have = m_ctx.target().cppStandardLevel();
            if (have.has_value() && cppStandardAtLeast(*have, *window.removed)) {
                m_ctx.diag().reportError(semantic::ErrorId::SemanticCppStandardRemoved, range, what, cppStandardSpelling(*window.removed),
                                         m_ctx.target().targetInfo().cpp_standard);
            }
        }
    }

    /// Требование стандарта у ОПЕРАТОРА, выбранного в сайте вызова (`CallSelection`): операторные
    /// формы (`Binary`/`RefTakeExpr`/operator-form `CallExpr`) не идут через именованный путь
    /// `visitCallExpr`/`visitMemberAccess`; проверяем эффективное окно объявления оператора.
    void checkOperatorCallStd(const AstNodeBase& siteNode, const ast::CallSiteView& site) {
        if (!isOperatorCall(site.selection().axes())) {
            return;
        }
        const DeclId callee = site.selection().callee();
        if (!callee.isValid()) {
            return;
        }
        const AstNodeBase* declNode = m_ctx.declNodes().find(callee);
        if (declNode == nullptr || !declNode->is<FuncDecl>()) {
            return;
        }
        const FuncDecl& fn = *declNode->as<FuncDecl>();
        const CppStdWindow window = declaredWindowOf(fn);
        if (!window.empty()) {
            checkDeclaredWindow(siteNode.range(), requiredText(fn), window);
        }
    }

    void checkStdAttributes(const AstNodeBase& node) const {
        const AstNodeAttr* attrNode = node.as_attr();
        if (attrNode == nullptr) {
            return;
        }
        const AttrPool& pool = m_ctx.attrs();
        if (attrNode->has_attr(pool, attr::NoDiscard)) {
            requireFeature(node.range(), CppFeature::StdAttrNodiscard, "[[nodiscard]]");
        }
        if (attrNode->has_attr(pool, attr::Deprecated)) {
            requireFeature(node.range(), CppFeature::StdAttrDeprecated, "[[deprecated]]");
        }
        if (attrNode->has_attr(pool, attr::MaybeUnused)) {
            requireFeature(node.range(), CppFeature::StdAttrMaybeUnused, "[[maybe_unused]]");
        }
        if (attrNode->has_attr(pool, attr::NoUniqueAddress)) {
            requireFeature(node.range(), CppFeature::NoUniqueAddress, "[[no_unique_address]]");
        }
        if (attrNode->has_attr(pool, attr::Likely) || attrNode->has_attr(pool, attr::Unlikely)) {
            requireFeature(node.range(), CppFeature::BranchHintAttr, "[[likely]]/[[unlikely]]");
        }
    }

    std::size_t pushNamespaceSegments(const std::string_view text) {
        std::size_t count = 0;
        for (const std::string_view seg : namespaceSegmentsOf(text)) {
            m_state.namespaces.emplace_back(seg);
            ++count;
        }
        return count;
    }

    void visitModule(const ModuleNode& m) {
        for (const AstNodePtr& child : m.m_body) {
            if (!child) {
                continue;
            }
            const bool saved = m_state.executable;
            if (!isModuleDefinitionKind(child->kind())) {
                m_state.executable = true;
            }
            visitNode(child);
            m_state.executable = saved;
        }
    }

    void checkTensorAnnotation(MapperRange range, const AstNodeBase* typeNode) const {
        if (typeNode == nullptr || typeNode->kind() != ParserToken::Kind::TypeName) {
            return;
        }
        const auto* it = typeNode->as<IdentType>();
        if (it == nullptr) {
            return;
        }
        const TypeReadModel& reg = m_ctx.readTypes();
        const TypeId type =
            (it->resolvedState.isValid() && it->resolvedState.getTypeId() != INVALID_TYPE_ID) ? it->resolvedState.getTypeId() : it->resolvedTypeId;
        if (type == INVALID_TYPE_ID) {
            return;
        }
        const TypeId canon = reg.store().desugaredTypeId(type);
        if (canon == INVALID_TYPE_ID) {
            return;
        }
        if (canon == reg.getType(type::Tensor) || canon == reg.getType(type::SparseTensor) || reg.store().isTensorType(canon)) {
            const TypeId denseAbstract = reg.getType(type::Tensor);
            const TypeId factsKey = reg.store().cppFactsKeyOf(reg.store().desugaredTypeId(denseAbstract));
            const CppTypeFacts* implFacts = m_ctx.target().typeCppFacts().factsOf(factsKey);
            const bool implemented = m_ctx.target().typeCppFacts().hasUser(factsKey) || (implFacts != nullptr && !implFacts->cppName.empty());
            if (!implemented) {
                return; // provider-gate сообщит об отсутствующей реализации builtin-типа
            }
        }
        if (canon == reg.getType(type::Tensor) || canon == reg.getType(type::SparseTensor)) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticTensorElementUnknown, range);
            return;
        }
        if (reg.store().isTensorType(canon)) {
            const TypeId elem = reg.store().tensorElementType(canon);
            if (elem == INVALID_TYPE_ID || elem == reg.getType(type_generic::Auto)) {
                m_ctx.diag().reportError(semantic::ErrorId::SemanticTensorElementUnknown, range);
            }
        }
    }

    void visitParameter(const Parameter& p) {
        const bool saved = m_state.allowedStructuralSet;
        m_state.allowedStructuralSet = true;
        checkTensorAnnotation(p.m_type ? p.m_type->range() : p.range(), p.m_type.get());
        visitNode(p.m_type);
        m_state.allowedStructuralSet = saved;
        visitNode(p.m_value);
    }

    void visitTemplateParam(const TemplateParam& tp) {
        const bool saved = m_state.inTemplateBound;
        m_state.inTemplateBound = true;
        visitNode(tp.m_type);
        m_state.inTemplateBound = saved;
    }

    [[nodiscard]] bool hasCppTypeAttrs(const AstNodeBase& node) const {
        const AstNodeAttr* attrNode = node.as_attr();
        if (attrNode == nullptr) {
            return false;
        }
        const AttrPool& pool = m_ctx.attrs();
        return attrNode->has_attr(pool, attr::NoDiscard) || attrNode->has_attr(pool, attr::Deprecated) || attrNode->has_attr(pool, attr::MaybeUnused) ||
               attrNode->has_attr(pool, attr::Visibility) || attrNode->has_attr(pool, attr::Aligned) || attrNode->has_attr(pool, attr::Packed);
    }

    void checkIfStd(const IfStmt& node) const {
        if (!node.has_attr(m_ctx.attrs(), attr::Comptime)) {
            return;
        }
        if (isNoneMarker(node.m_cond.get())) {
            requireFeature(node.range(), CppFeature::IfConsteval, "if consteval");
        } else {
            requireFeature(node.range(), CppFeature::IfConstexpr, "if constexpr");
        }
    }

    void visitScopeBlock(const ScopeBlock& sb) {
        const std::string_view text = sb.text();
        if (sb.isModuleInterface()) {
            // Блок интерфейса файла (`\mod { ... };`) — модульный контейнер, не код-блок/метка;
            // его объявления живут на модульном уровне (как у главного модуля).
            const bool savedExecutable = m_state.executable;
            m_state.executable = false;
            for (const AstNodePtr& child : sb.m_body) {
                visitNode(child);
            }
            m_state.executable = savedExecutable;
            return;
        }
        const bool isCodeBlock = text.empty() || text == "{";
        const bool isGlobalNs = text == "::";
        const bool isLabel = !isCodeBlock && !sb.is_hidden() && !isGlobalNs && text.find("::") == std::string_view::npos;
        if (isCodeBlock || isLabel) {
            if (!m_state.inFunction && !m_state.executable) {
                if (isLabel) {
                    m_ctx.diag().reportError(semantic::ErrorId::SemanticNamedBlockOutsideFunction, sb.range(), std::string(sb.name()));
                } else {
                    m_ctx.diag().reportError(semantic::ErrorId::SemanticCodeBlockOutsideFunction, sb.range());
                }
            }
        } else if (!isGlobalNs && (m_state.inFunction || m_state.executable)) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticNamespaceBlockInFunction, sb.range());
        }
        const bool namespaceBlock = !isCodeBlock && !isLabel && !isGlobalNs && !sb.is_hidden();
        const std::size_t pushed = namespaceBlock ? pushNamespaceSegments(text) : 0;
        for (const AstNodePtr& child : sb.m_body) {
            visitNode(child);
        }
        if (pushed > 0) {
            m_state.namespaces.resize(m_state.namespaces.size() - pushed);
        }
    }

    void visitClassDecl(const ClassDecl& cl) {
        if (cl.m_templateParams) {
            for (const AstNodePtr& tp : *cl.m_templateParams) {
                visitNode(tp);
            }
        }
        const bool saved = m_state.inTypeBody;
        m_state.inTypeBody = true;
        for (const AstNodePtr& member : cl.m_body) {
            visitNode(member);
        }
        m_state.inTypeBody = saved;
    }

    void visitFuncDecl(const FuncDecl& f) {
        if (f.has_attr(m_ctx.attrs(), attr::Comptime)) {
            requireFeature(f.range(), CppFeature::Consteval, "consteval");
        }
        if (!f.isLambda()) {
            checkVariadicOperator(f);
        }
        if (!f.isLambda() && !m_state.inFunction && !m_state.inTypeBody) {
            checkExport(f);
        }
        checkTensorAnnotation(f.m_type ? f.m_type->range() : f.range(), f.m_type.get());
        {
            const bool savedAllowVoid = m_state.allowVoidType;
            m_state.allowVoidType = true;
            visitNode(f.m_type);
            m_state.allowVoidType = savedAllowVoid;
        }
        if (f.m_params) {
            for (const AstNodePtr& p : *f.m_params) {
                visitNode(p);
            }
        }
        if (f.m_captures) {
            for (const AstNodePtr& c : *f.m_captures) {
                visitNode(c);
            }
        }
        if (f.m_templateParams) {
            for (const AstNodePtr& tp : *f.m_templateParams) {
                visitNode(tp);
            }
        }
        if (f.m_definition.hasBody()) {
            const bool savedFunction = m_state.inFunction;
            const bool savedMember = m_state.inMemberFunction;
            const bool savedTypeBody = m_state.inTypeBody;
            const bool savedExecutable = m_state.executable;
            m_state.inFunction = true;
            m_state.executable = true;
            m_state.inMemberFunction = m_state.inMemberFunction || m_state.inTypeBody;
            m_state.inTypeBody = false;
            for (const AstNodePtr& stmt : *f.m_definition.body()) {
                visitNode(stmt);
            }
            m_state.executable = savedExecutable;
            m_state.inFunction = savedFunction;
            m_state.inMemberFunction = savedMember;
            m_state.inTypeBody = savedTypeBody;
        }
    }

    void visitVarDecl(const VarDecl& v) {
        if (!m_state.inFunction && !m_state.inTypeBody) {
            checkExport(v);
        }
        if (v.has_attr(m_ctx.attrs(), attr::Comptime) && !v.has_attr(m_ctx.attrs(), attr::Const) && !m_state.inFunction) {
            requireFeature(v.range(), CppFeature::Constinit, "constinit");
        }
        checkComptimeString(v);
        if (!v.m_initializer || isNoneMarker(v.m_initializer.get())) {
            checkTensorAnnotation(v.m_type ? v.m_type->range() : v.range(), v.m_type.get());
        }
        visitNode(v.m_type);
        if (!v.m_type && v.inferredType.isValid() && v.inferredType.getTypeId() != INVALID_TYPE_ID) {
            const TypeId canon = m_ctx.readTypes().store().desugaredTypeId(v.inferredType.getTypeId());
            if (canon != INVALID_TYPE_ID && typeGroupOf(canon) == Group::kVoid) {
                reportVoidValueType(v.nameRange(), canon);
            }
        }
        visitNode(v.m_initializer);
    }

    void visitRecordDecl(const RecordDecl& rec) {
        if (rec.m_definition.hasBody() && !rec.m_templateParams.has_value() && rec.resolvedTypeId != INVALID_TYPE_ID &&
            m_ctx.readTypes().groupOf(m_ctx.readTypes().store().desugaredTypeId(rec.resolvedTypeId)) == Group::kStructs) {
            requireFeature(rec.range(), CppFeature::TypeTraitsVariableTemplate, "std::is_trivial_v");
        }
        for (const TypeBase& base : rec.m_baseTypes) {
            visitNode(base.type);
        }
        if (rec.m_templateParams) {
            for (const AstNodePtr& tp : *rec.m_templateParams) {
                visitNode(tp);
            }
        }
        const bool saved = m_state.inTypeBody;
        m_state.inTypeBody = true;
        if (rec.m_definition.hasBody()) {
            for (const AstNodePtr& member : *rec.m_definition.body()) {
                visitNode(member);
            }
        }
        m_state.inTypeBody = saved;
    }

    void visitTryCatch(const TryCatchStmt& t) {
        for (const AstNodePtr& stmt : t.m_body) {
            visitNode(stmt);
        }
        for (const AstNodePtr& c : t.m_catches) {
            ++m_state.catchDepth;
            visitNode(c);
            --m_state.catchDepth;
        }
        visitNode(t.m_else);
        visitNode(t.m_finally);
    }

    void visitThrow(const JumpStmt& j) {
        if (j.m_rethrow && m_state.catchDepth == 0) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticRethrowOutsideCatch, j.range());
        }
        visitNode(j.m_value);
        visitNode(j.m_tempDecl);
    }

    void visitMemberAccess(const Binary& b) {
        if (b.m_right && b.m_right->kind() == ParserToken::Kind::CallExpr) {
            const auto& call = static_cast<const CallExpr&>(*b.m_right);
            if (call.m_callee) {
                const std::string mname(requiredText(*call.m_callee));
                const TypeReadModel& reg = m_ctx.readTypes();
                const TypeId objType = b.lhsType.getTypeId() != INVALID_TYPE_ID ? reg.store().desugaredTypeId(b.lhsType.getTypeId()) : INVALID_TYPE_ID;
                if (objType != INVALID_TYPE_ID) {
                    const auto mi = reg.methods().findMethodInfo(objType, mname);
                    if (mi.has_value() && !mi->entries.empty()) {
                        const AstNodeBase* declNode = m_ctx.declNodes().find(mi->entries.front().decl);
                        if (declNode != nullptr && declNode->is<FuncDecl>()) {
                            const CppStdWindow window = declaredWindowOf(*declNode->as<FuncDecl>());
                            if (!window.empty()) {
                                checkDeclaredWindow(b.range(), mname, window);
                            }
                        }
                    }
                }
            }
        }
        if (b.m_left && (b.m_left->kind() == ParserToken::Kind::Ident || b.m_left->kind() == ParserToken::Kind::TypeName)) {
            const auto* left = b.m_left->as<IdentName>();
            if (left != nullptr && left->isTypeName()) {
                const TypeId tid = left->resolvedTypeId;
                const TypeReadModel& reg = m_ctx.readTypes();
                const TypeId canon = tid != INVALID_TYPE_ID ? reg.store().desugaredTypeId(tid) : INVALID_TYPE_ID;
                if (canon != INVALID_TYPE_ID && reg.store().isRecordType(canon) && !m_state.inMemberFunction && b.m_right &&
                    b.m_right->kind() == ParserToken::Kind::Ident) {
                    const std::string memberName(requiredText(*b.m_right));
                    const bool staticMember = !reg.methods().findStaticMethod(canon, memberName).empty();
                    const bool instanceField = reg.store().findField(canon, memberName).isValid();
                    if (!staticMember && instanceField) {
                        m_ctx.diag().reportError(semantic::ErrorId::SemanticBaseQualifiedFieldOutsideMember, b.range(), memberName);
                    }
                }
            }
        }
        visitNode(b.m_left);
        visitNode(b.m_right);
    }

    void reportVoidValueType(MapperRange range, TypeId canonical) const {
        m_ctx.diag().reportError(semantic::ErrorId::SemanticVoidValueType, range, m_ctx.readTypes().printer().typeNameOf(canonical));
    }

    void visitTypeName(const IdentType& it) {
        const TypeId effectiveType =
            (it.resolvedState.isValid() && it.resolvedState.getTypeId() != INVALID_TYPE_ID) ? it.resolvedState.getTypeId() : it.resolvedTypeId;
        if (effectiveType != INVALID_TYPE_ID) {
            const TypeReadModel& reg = m_ctx.readTypes();
            const TypeId canon = reg.store().desugaredTypeId(effectiveType);
            if (canon != INVALID_TYPE_ID) {
                if (typeGroupOf(canon) == Group::kVoid && !m_state.allowVoidType && !m_state.inTemplateArgument) {
                    reportVoidValueType(it.range(), canon);
                }
                if (const CppTypeFacts* facts = m_ctx.target().typeCppFacts().factsOf(reg.store().cppFactsKeyOf(canon)); facts != nullptr) {
                    CppStdWindow window;
                    window.min = facts->minCppStandard;
                    window.removed = facts->removedCppStandard;
                    checkDeclaredWindow(it.range(), reg.printer().typeNameOf(canon), window);
                }
                // `atomic<shared<T>>` лоуэрится в `std::atomic<std::shared_ptr<T>>` (C++20);
                // `atomic<unique/weak/AccessShared>` невыразим в std::atomic — диагностика.
                if (reg.store().isNativeTemplateType(canon)) {
                    const TypeId tmpl = reg.store().nativeTemplateOwner(canon);
                    const CppTypeFacts* ownerFacts =
                        (tmpl != INVALID_TYPE_ID) ? m_ctx.target().typeCppFacts().factsOf(reg.store().cppFactsKeyOf(tmpl)) : nullptr;
                    if (ownerFacts != nullptr && ownerFacts->cppTemplate == "std::atomic") {
                        const std::vector<TypeId>& args = reg.store().nativeTemplateArgs(canon);
                        if (!args.empty()) {
                            const TypeId arg = reg.store().desugaredTypeId(args[0]);
                            const std::optional<ReferenceContract> contract = resolveReferenceContract(arg, reg, m_ctx.types().annotations());
                            const bool guarded = contract.has_value() && contract->access == RefAccessMode::kGuarded;
                            if (contract.has_value() && contract->ownership == RefOwnership::kShared && !guarded) {
                                checkDeclaredWindow(it.range(), "std::atomic<std::shared_ptr<T>>", CppStdWindow{CppStandard::Cpp20, std::nullopt});
                            } else if (contract.has_value() &&
                                       (contract->ownership == RefOwnership::kUnique || contract->ownership == RefOwnership::kWeak || guarded)) {
                                m_ctx.diag().reportError(semantic::ErrorId::SemanticAtomicPointeeUnsupported, it.range(), reg.printer().typeNameOf(arg));
                            }
                        }
                    }
                }
                if (reg.store().instanceOf(canon).has_value() && reg.groupOf(canon) == Group::kStructs) {
                    requireFeature(it.range(), CppFeature::TypeTraitsVariableTemplate, "std::is_trivial_v");
                }
                if (!m_state.inTemplateBound && !m_state.allowedStructuralSet) {
                    if (const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(canon)) {
                        bool structural = false;
                        for (const TypeSetBranchData& branch : set->branches) {
                            if (branch.relation != BoundRelation::kNominal) {
                                structural = true;
                                break;
                            }
                        }
                        if (structural) {
                            m_ctx.diag().reportError(semantic::ErrorId::SemanticTypeSetStructuralValue, it.range(), reg.printer().typeNameOf(canon));
                        }
                    }
                    if (reg.store().getTypeDataAs<RequirementTypeData>(canon) != nullptr) {
                        m_ctx.diag().reportError(semantic::ErrorId::SemanticMemberRequirementValue, it.range());
                    }
                    if (reg.store().getTypeDataAs<ClosureTypeData>(canon) != nullptr) {
                        m_ctx.diag().reportError(semantic::ErrorId::SemanticClosureInTypePosition, it.range());
                    }
                }
            }
            if (isMultiDimArray(canon, reg)) {
                m_ctx.diag().reportError(semantic::ErrorId::SemanticMultiDimArray, it.range());
            }
        }
        if (it.dims()) {
            for (const AstNodePtr& dim : *it.dims()) {
                visitNode(dim);
            }
        }
        if (it.params()) {
            for (const AstNodePtr& p : *it.params()) {
                visitNode(p);
            }
        }
        if (it.templateArgs()) {
            const bool savedTemplateArgument = m_state.inTemplateArgument;
            m_state.inTemplateArgument = true;
            for (const TemplateArg& arg : *it.templateArgs()) {
                visitNode(arg.node);
            }
            m_state.inTemplateArgument = savedTemplateArgument;
        }
    }

    void visitTypeDecl(const Binary& b) {
        if (m_state.inTypeBody && b.m_right) {
            const ParserToken::Kind rk = b.m_right->kind();
            if (rk == ParserToken::Kind::StructDecl) {
                const auto& rec = static_cast<const RecordDecl&>(*b.m_right);
                if (rec.m_templateParams.has_value()) {
                    m_ctx.diag().reportError(semantic::ErrorId::SemanticNestedTemplatedRecord, b.range());
                }
            } else if (rk != ParserToken::Kind::TypeName && rk != ParserToken::Kind::Ident && rk != ParserToken::Kind::DictLiteral) {
                m_ctx.diag().reportError(semantic::ErrorId::SemanticNestedTypeUnsupported, b.range());
            }
        }
        if (b.m_right && b.m_right->kind() == ParserToken::Kind::ClassDecl) {
            checkNativeClassAttrs(b, static_cast<const ClassDecl&>(*b.m_right));
        }
        visitNode(b.m_left);
        visitNode(b.m_right);
    }

    void checkNativeClassAttrs(const Binary& typeDecl, const ClassDecl& cls) {
        if (!hasCppTypeAttrs(cls) && !hasCppTypeAttrs(typeDecl) && (!typeDecl.m_left || !hasCppTypeAttrs(*typeDecl.m_left))) {
            return;
        }
        const TypeReadModel& reg = m_ctx.readTypes();
        const TypeId clsId = cls.resolvedTypeId;
        const bool builtinImpl = clsId != INVALID_TYPE_ID && reg.store().isBuiltinType(reg.store().desugaredTypeId(clsId));
        const bool generatedBuiltin = builtinImpl && analysis::builtinImplGeneratesCppClass(cls, m_ctx.attrs());
        if (generatedBuiltin) {
            return;
        }
        bool alias = builtinImpl;
        if (!builtinImpl && clsId != INVALID_TYPE_ID) {
            const std::string_view native = m_ctx.declCppFacts().cppNameOf(cls.declId());
            const TypeId key = reg.store().cppFactsKeyOf(reg.store().desugaredTypeId(clsId));
            const CppTypeFacts* facts = m_ctx.target().typeCppFacts().factsOf(key);
            const std::string_view declared = cls.m_templateParams.has_value() ? (facts != nullptr ? std::string_view(facts->cppTemplate) : std::string_view{})
                                                                               : (facts != nullptr ? std::string_view(facts->cppName) : std::string_view{});
            alias = !native.empty() && native == declared;
        }
        if (alias) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticCppAttrsOnNativeClass, cls.range(), std::string(cls.text()));
        }
    }

    void checkIntrinsicAssert(const CallExpr& call) {
        const std::optional<BuiltinCallableDescriptor> descriptor = builtinCallableOfDecl(ast::callSiteOf(call).callee());
        if (!descriptor.has_value() || descriptor->checker() != BuiltinCheckerKind::kIntrinsicAssert) {
            return;
        }
        const std::optional<std::vector<AstNodePtr>>& args = call.m_args;
        const AstNodeBase* cond = (args && !args->empty()) ? (*args)[0].get() : nullptr;
        if (cond == nullptr) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticAssertCondition, call.range());
            return;
        }
        if (!args || args->size() < 2) {
            return;
        }
        const AstNodeBase* msg = (*args)[1].get();
        if (msg != nullptr &&
            (msg->kind() == ParserToken::Kind::StrChar || msg->kind() == ParserToken::Kind::StrWChar || msg->kind() == ParserToken::Kind::StrChar8 ||
             msg->kind() == ParserToken::Kind::StrChar16 || msg->kind() == ParserToken::Kind::StrChar32) &&
            msg->kind() != ParserToken::Kind::StrChar && msg->kind() != ParserToken::Kind::StrWChar) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticAssertMessageLiteral, msg->range());
            return;
        }
        if (args->size() < 3) {
            return;
        }
        const AstNodeBase* fmt = (*args)[2].get();
        if (fmt == nullptr || fmt->kind() != ParserToken::Kind::StrChar) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticAssertFormatLiteral, fmt != nullptr ? fmt->range() : call.range());
        }
    }

    void visitCallExpr(const CallExpr& call) {
        checkIntrinsicAssert(call);
        checkOperatorCallStd(call, ast::callSiteOf(call));
        if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
            const BuiltinOp* printBuiltin = m_ctx.readTypes().callables().builtinOpOf(ast::callSiteOf(call).callee());
            if (printBuiltin != nullptr && printBuiltin->runtime().has_value() &&
                (*printBuiltin->runtime() == RuntimeSymbolId::kTrustPrint || *printBuiltin->runtime() == RuntimeSymbolId::kTrustPrintErr)) {
                requireFeature(call.range(), CppFeature::StdFormat, "@print");
            }
            const auto* ident = call.m_callee->as<IdentName>();
            if (ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>()) {
                const CppStdWindow window = declaredWindowOf(*ident->resolvedDecl->as<FuncDecl>());
                if (!window.empty()) {
                    checkDeclaredWindow(call.range(), requiredText(*call.m_callee), window);
                }
            }
            const TypeReadModel& reg = m_ctx.readTypes();
            const TypeId calleeType = (ident != nullptr) ? ident->resolvedTypeId : INVALID_TYPE_ID;
            const TypeId canon = (calleeType != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(calleeType) : INVALID_TYPE_ID;
            if (canon != INVALID_TYPE_ID && reg.store().isNativeTemplateType(canon)) {
                const TypeId resultType = call.resultType;
                const std::string name = std::string(requiredText(*call.m_callee));
                if (resultType == INVALID_TYPE_ID) {
                    m_ctx.diag().reportError(semantic::ErrorId::SemanticNativeTemplateCtorForm, call.range(), name, name);
                } else if (!reg.store().isNativeTemplateType(reg.store().desugaredTypeId(resultType))) {
                    m_ctx.diag().reportError(semantic::ErrorId::SemanticNativeTemplateCtorInstance, call.range(), name, reg.printer().typeNameOf(resultType));
                }
            }
        }
        // Формат-вызов — обычный вызов выбранного callee ([call.single-entity-and-axes]): C++20 требуется для `std::format`
        // (синтетическое объявление) и runtime-функции `trust::formatDynamic` (std::vformat);
        // printf-рантайм C++17-совместим. Категория callee — из записи `Callable` по `DeclId`
        // (не из синтаксиса callee-литерала).
        if (const BuiltinOp* builtin = m_ctx.readTypes().callables().builtinOpOf(ast::callSiteOf(call).callee());
            builtin != nullptr && builtin->runtime() == RuntimeSymbolId::kFormatDynamic) {
            requireFeature(call.range(), CppFeature::StdFormat, "trust::formatDynamic");
        } else if (ast::callSiteOf(call).callee().isValid() && ast::callSiteOf(call).callee() == builtinStdFormatDeclId()) {
            requireFeature(call.range(), CppFeature::StdFormat, "std::format");
        }
        visitNode(call.m_callee);
        if (call.m_args) {
            for (const AstNodePtr& arg : *call.m_args) {
                visitNode(arg);
            }
        }
    }

    void visitArrayInit(const DictLiteralNode& n) {
        const TypeReadModel& reg = m_ctx.readTypes();
        const TypeId arrayId = n.arrayType.getTypeId();
        if (arrayId != INVALID_TYPE_ID && isMultiDimArray(arrayId, reg)) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticMultiDimArray, n.range());
        }
        visitNode(n.m_type);
        for (const AstNodePtr& el : n.m_body) {
            visitNode(el);
        }
    }

    void checkComptimeString(const VarDecl& v) {
        if (!v.has_attr(m_ctx.attrs(), attr::Comptime)) {
            return;
        }
        TypeId type = v.inferredType.getTypeId();
        if (type == INVALID_TYPE_ID && v.m_type && v.m_type->kind() == ParserToken::Kind::TypeName) {
            type = v.m_type->as<IdentType>()->resolvedTypeId;
        }
        if (type != INVALID_TYPE_ID && m_ctx.readTypes().store().isStringType(type)) {
            const std::string name = std::string(v.text());
            m_ctx.diag().reportError(semantic::ErrorId::SemanticComptimeStringConst, v.range(), name, name);
        }
    }

    void checkVariadicOperator(const FuncDecl& f) {
        if (!f.m_isOperator || !f.m_params) {
            return;
        }
        for (const AstNodePtr& p : *f.m_params) {
            if (p && isVariadicParamMarker(p.get())) {
                const std::string_view symbol = op::symbolOfFunction(f.text());
                m_ctx.diag().reportError(semantic::ErrorId::SemanticVariadicOperator, f.range(), std::string(symbol));
                return;
            }
        }
    }

    template <typename DeclT>
    void checkExport(const DeclT& decl) {
        if (decl.isNativeImport()) {
            return;
        }
        const DeclId id = decl.declId();
        const std::string_view native = m_ctx.declCppFacts().cppNameOf(id);
        const std::string_view alias = m_ctx.declCppFacts().cppAliasNameOf(id);
        if (!native.empty()) {
            const CppQualifiedParts parts = splitCppName(native);
            if (!namespacesToOpenForFullName(parts.namespaces, m_state.namespaces).has_value()) {
                m_ctx.diag().reportError(semantic::ErrorId::SemanticExportNameUnreachable, decl.range(), std::string(native),
                                         namespacePathString(m_state.namespaces));
            }
        }
        if (!alias.empty() && requiresCppLinkageExport(decl)) {
            m_ctx.diag().reportError(semantic::ErrorId::SemanticCLinkageExportType, decl.range(), std::string(decl.text()));
        }
    }

    [[nodiscard]] bool typeRequiresLinkage(const AstNodeBase* typeNode, TypeId inferred) const {
        if (inferred != INVALID_TYPE_ID) {
            return typeRequiresCppLinkage(m_ctx, inferred);
        }
        if (typeNode != nullptr && typeNode->kind() == ParserToken::Kind::TypeName) {
            const auto* it = typeNode->as<IdentType>();
            if (it != nullptr && it->resolvedTypeId != INVALID_TYPE_ID) {
                return typeRequiresCppLinkage(m_ctx, it->resolvedTypeId);
            }
        }
        return false;
    }

    [[nodiscard]] bool requiresCppLinkageExport(const FuncDecl& f) const {
        if (typeRequiresLinkage(f.m_type.get(), INVALID_TYPE_ID)) {
            return true;
        }
        if (f.m_params) {
            for (const AstNodePtr& p : *f.m_params) {
                if (!p || !p->is<Parameter>()) {
                    continue;
                }
                const auto& param = static_cast<const Parameter&>(*p);
                if (isVariadicParamMarker(&param)) {
                    continue;
                }
                if (typeRequiresLinkage(param.m_type.get(), INVALID_TYPE_ID)) {
                    return true;
                }
            }
        }
        return false;
    }

    [[nodiscard]] bool requiresCppLinkageExport(const VarDecl& v) const { return typeRequiresLinkage(v.m_type.get(), v.inferredType.getTypeId()); }

    Context& m_ctx;
    State m_state;
};

} // namespace

void checkRepresentationConstraints(Context& ctx, const std::vector<AstNodePtr>& roots) {
    RepresentationChecker checker(ctx);
    checker.run(roots);
}

} // namespace trust
