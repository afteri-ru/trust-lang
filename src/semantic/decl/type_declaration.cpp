#include "semantic/diag.hpp"

#include "semantic/decl/type_declaration.hpp"

#include "semantic/core/name_resolution.hpp"
#include "semantic/core/namespace_hint.hpp"
#include "semantic/core/namespace_scope.hpp"
#include "ast/declaration_ids.hpp"
#include "symbols/decl_binders.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "attrs/attr_builtin.hpp"
#include "semantic/decl/exported_signature_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/operator_check.hpp"
#include "types/call/method_signatures.hpp"
#include "session/context.hpp"
#include "ast/token.hpp"
#include "types/types.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "utils/strings.hpp"

#include <cstdint>
#include <string>

namespace trust {
namespace semantic {

namespace {

/// RAII-активация СОБСТВЕННЫХ типовых параметров метода/оператора на время построения сигнатуры.
/// Параметры типа-владельца уже в стеке охватывающего scope; собственные `<T>` известны только здесь.
/// Без scope `resolveTypeRef` не материализует `T` и сигнатура получила бы INVALID-параметр.
class SignatureTemplateScope {
  public:
    SignatureTemplateScope(AnalysisContext& actx, const FuncDecl& f)
    : m_actx(actx)
    , m_active(f.m_templateParams.has_value()) {
        if (m_active) {
            m_actx.types().pushFuncTemplateParamScope(f);
        }
    }
    ~SignatureTemplateScope() {
        if (m_active) {
            m_actx.types().popTemplateParamScope();
        }
    }
    SignatureTemplateScope(const SignatureTemplateScope&) = delete;
    SignatureTemplateScope& operator=(const SignatureTemplateScope&) = delete;

  private:
    AnalysisContext& m_actx;
    bool m_active;
};

} // namespace

bool isGlobalTypeNameInScope(const AnalysisContext& actx, std::string_view name) {
    if (utils::isQualifiedName(name)) {
        return false;
    }
    return actx.namespaces().namespacePath().empty();
}

void checkDeclarationExportVisibility(AnalysisContext& actx, TypeId checked, MapperRange range, std::string_view entity) {
    if (isExportedTopLevel(actx)) {
        checkExportedTypeVisibility(actx, checked, range, entity);
    }
}

bool checkTypeNameConflictsWithNamespace(AnalysisContext& actx, std::string_view name, MapperRange range) {
    const std::string_view bare = utils::shortNameOf(utils::stripTypeSigil(name));
    if (bare.empty() || utils::isQualifiedName(name)) {
        return true;
    }
    const std::string qualified = utils::qualifyTrustName(actx.namespaces().namespacePath(), bare);
    if (actx.symbols().hasNamespaceScope(qualified)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNameConflictsWithNamespace, range, bare, qualified);
        return false;
    }
    return true;
}

void materializeTypeScopeRoles(AnalysisContext& actx, TypeId id) {
    if (id == INVALID_TYPE_ID) {
        return;
    }
    actx.registry().registrar().setScopeRoles(id, actx.namespaces().namespaceRoles());
}

bool bindTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range) {
    if (!checkTypeNameConflictsWithNamespace(actx, name, range)) {
        return false;
    }
    Symbol symbol;
    symbol.name = stableSymbolName(name);
    symbol.type = QualType::fromTypeId(id);
    symbol.decl = decl;
    const DeclResult result = actx.symbols().declare(symbol);
    if (result == DeclResult::Duplicate) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicate, range, name);
        return false;
    }
    if (result != DeclResult::Inserted) {
        return false; // повторная регистрация того же объявления (ромбовидный/повторный импорт)
    }
    TRUST_DEBUG("declare", "type '{}' depth={}", name, actx.symbols().depth());
    actx.registry().registrar().setTypeDeclaration(id, declarationIdOf(*decl));
    for (auto& hook : core.hooks()) {
        hook->onDeclare(symbol);
    }
    return true;
}

bool completeForwardTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range,
                             StorageKey storageKey) {
    if (!checkTypeNameConflictsWithNamespace(actx, name, range)) {
        return false;
    }
    Symbol symbol;
    symbol.name = stableSymbolName(name);
    symbol.type = QualType::fromTypeId(id);
    symbol.decl = decl;
    const Symbol* existing = actx.symbols().lookupCurrent(name);
    // Объявление ДРУГОГО модуля с тем же spelling — не дубль: голое имя станет неоднозначным
    // (диагностика на сайте использования), `declare` зарегистрирует идентичность модуля.
    const bool foreign = existing != nullptr && actx.symbols().isForeignDeclaration(*existing);
    if (existing != nullptr && !foreign && existing->type.getTypeId() != id) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicate, range, name);
        return false;
    }
    if (existing != nullptr && !foreign) {
        // Завершение forward'а определением: обновляет и текущий скоуп (владелец/сайт импорта),
        // и экспорт-поверхность; для реализации за forward'ом интерфейса поверхность не меняется.
        actx.symbols().completeTypeDeclaration(symbol, storageKey);
        actx.registry().registrar().setTypeDeclaration(id, declarationIdOf(*decl));
        TRUST_DEBUG("declare", "type '{}' depth={}", name, actx.symbols().depth());
        return true; // идемпотентная регистрация: хуки повторно НЕ уведомляются
    }
    const DeclResult result = actx.symbols().declare(symbol);
    if (result == DeclResult::Duplicate) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicate, range, name);
        return false;
    }
    if (result != DeclResult::Inserted) {
        return false;
    }
    TRUST_DEBUG("declare", "type '{}' depth={}", name, actx.symbols().depth());
    actx.registry().registrar().setTypeDeclaration(id, declarationIdOf(*decl));
    for (auto& hook : core.hooks()) {
        hook->onDeclare(symbol);
    }
    return true;
}

std::optional<TypeId> registerMethodSignature(AnalysisContext& actx, TypeId owner, const MethodKey& key, FuncDecl& f, const TemplateBinders& binders,
                                              std::string_view what, std::string_view displayName, bool isVirtual) {
    // Собственные типовые параметры метода/оператора активируются ДО buildFuncType: единая точка
    // регистрации — единственный владелец этого scope (иначе `:T` в сигнатуре не разрешался бы).
    SignatureTemplateScope signatureScope(actx, f);
    const TypeId signature = actx.types().buildFuncType(f);
    if (signature == INVALID_TYPE_ID) {
        return std::nullopt; // сигнатура уже диагностирована
    }
    const bool isFinal = f.has_attr(actx.ctx().attrs(), attr::Final);
    TypeSystem& registry = actx.registry();
    // Перегружаемый `.` (`_dot_`): единственная допустимая форма — `_dot_(name: StrChar): T`
    // (имя члена передаётся строковым литералом). Арность (1 параметр) уже проверена
    // `validateOperatorDecl`; здесь — только тип параметра (семантика, до регистрации).
    if (f.m_isOperator && f.text() == op::dotFunctionName()) {
        const auto* opFd = registry.read().store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(signature));
        const TypeId strChar = registry.read().getType(type::StrChar);
        EXPECT(strChar != INVALID_TYPE_ID && "dot operator: builtin StrChar type is not available");
        const bool validForm = opFd != nullptr && !opFd->paramTypes.empty() &&
                               registry.read().store().desugaredTypeId(opFd->paramTypes.front()) == registry.read().store().desugaredTypeId(strChar);
        if (!validForm) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDotOperatorName, f.range());
            return std::nullopt;
        }
    }
    // Собственный типовой параметр, не встречающийся в сигнатуре, не может быть выведен ни при
    // вызове, ни C++: метод/оператор молча не компилировался бы в целевой C++. Явная диагностика
    // (паритет с проверкой свободных функций `validateTemplateParamsUsed`).
    if (f.m_templateParams.has_value()) {
        std::vector<TypeId> usedParams;
        collectTemplateParams(registry.read(), signature, usedParams);
        for (const auto& node : *f.m_templateParams) {
            if (!node || !node->is<TemplateParam>()) {
                continue;
            }
            const std::string_view binderName = requiredText(*node);
            bool used = false;
            for (const TypeId param : usedParams) {
                if (registry.read().store().templateParamName(param) == binderName) {
                    used = true;
                    break;
                }
            }
            if (!used) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateParameter, node->range(), binderName);
                return std::nullopt;
            }
        }
    }
    // Forward-объявление метода завершается определением той же сигнатуры (единая семантика
    // с top-level `SymbolTable::declareOrComplete`): запись MethodTable обновляется, forward-узел
    // помечается «поглощён определением» (кодоген его не эмитит).
    if (const auto existingIndex = registry.read().methods().findOwnMethodOverloadIndex(owner, key, signature, binders); existingIndex.has_value()) {
        const auto existing = registry.read().methods().ownMethodOverload(owner, key, *existingIndex);
        const AstNodeBase* existingNode = existing.has_value() ? actx.ctx().declNodes().find(existing->decl) : nullptr;
        const FuncDecl* existingFunc = (existingNode != nullptr && existingNode->is<FuncDecl>()) ? existingNode->as<FuncDecl>() : nullptr;
        if (existing.has_value() && existingFunc != nullptr && existingFunc->isForwardDeclaration() && !f.isForwardDeclaration()) {
            const FunctionIdentity identity = actx.ctx().readTypes().identity();
            if (identity.compare(existing->signature, bindersOfDecl(existingFunc), signature, binders, IdentityScope::kDeclaration) !=
                SignatureRelation::kEquivalent) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefinition, f.range(), f.text());
                return std::nullopt;
            }
            if (existing->params.hasAnyDefault() && !callableParamInfo(f).hasAnyDefault()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefinition, f.range(), f.text());
                return std::nullopt;
            }
            const_cast<AstNodeBase*>(existingNode)->as<FuncDecl>()->markForwardCompletedByDefinition();
            registry.methods().completeMethodOverload(owner, key, *existingIndex, callableParamInfo(f), f.declId(), f.visibility, isVirtual, isFinal);
            return signature;
        }
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWith, f.range(), what, displayName);
        return std::nullopt;
    }
    if (registry.read().methods().hasOwnMethodSignature(owner, key, signature, binders)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWith, f.range(), what, displayName);
        return std::nullopt;
    }
    registry.methods().addMethod(owner, key, callableRecordOfFuncDecl(actx.ctx().attrs(), f, signature), {});
    return signature;
}

CallableOverload callableRecordOfFuncDecl(const AttrPool& attrs, const FuncDecl& f, TypeId signature) {
    CallableOverload record = callableOverloadOfDecl(&f, signature, callableParamInfo(f));
    record.isConst = f.has_attr(attrs, attr::Const);
    record.isVirtual = methodDeclaresVirtual(attrs, f);
    record.isFinal = f.has_attr(attrs, attr::Final);
    record.isSupersede = f.has_attr(attrs, attr::Supersede);
    record.access = f.visibility;
    return record;
}

bool registerMemberOperator(AnalysisContext& actx, TypeId owner, const MethodKey& key, FuncDecl& f, const TemplateBinders& binders, bool isVirtual) {
    if (!validateOperatorDecl(actx.ctx(), f, /*isMember=*/true)) {
        return false;
    }
    return registerMethodSignature(actx, owner, key, f, binders, "operator", op::symbolOfFunction(f.text()), isVirtual).has_value();
}

void applyMethodAnalyticAttrs(AnalysisContext& actx, const FuncDecl& f, std::string_view displayName) {
    const AttrPool& attrs = actx.ctx().attrs();
    if (f.has_attr(attrs, attr::Container)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, f.range(), displayName);
    }
    const bool dependent = f.has_attr(attrs, attr::Dependent);
    const bool releases = f.has_attr(attrs, attr::Releases);
    if (f.m_isOperator) {
        if (dependent || releases) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeIsNotSupported, f.range(), dependent ? attr::Dependent : attr::Releases);
        }
        return;
    }
    if (dependent) {
        actx.registry().annotations().markDependentFunction(f.declId());
    }
    if (releases) {
        actx.registry().annotations().markReleaseMethod(f.declId());
    }
}

void materializeMemberSignatureTypes(AnalysisContext& actx, FuncDecl& f) {
    // Собственные типовые параметры метода (`<F> m(x: F)`) активны только внутри своего scope
    // (парного `SignatureTemplateScope` в `registerMethodSignature`). Без него `resolveTypeRef`
    // ложно не находит `F`/`T` — scope обязан стоять вокруг резолва.
    const bool scoped = f.m_templateParams.has_value();
    if (scoped) {
        actx.types().pushFuncTemplateParamScope(f);
    }
    const auto resolveAnnotation = [&](const AstNodeBase* typeNode) {
        if (typeNode == nullptr) {
            return;
        }
        // resolveTypeRef сам выдаёт диагностику для неоднозначных имён; здесь — только
        // «имя типа не найдено» (та же реакция, что у свободной функции в `declareFuncParams`).
        if (!actx.types().resolveTypeRef(*typeNode).has_value()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, typeNode->range(), requiredText(*typeNode));
        }
    };
    if (f.m_params) {
        for (const auto& p : *f.m_params) {
            if (p && p->is<Parameter>()) {
                resolveAnnotation(p->as<Parameter>()->m_type.get());
            }
        }
    }
    resolveAnnotation(f.m_type.get());
    if (scoped) {
        actx.types().popTemplateParamScope();
    }
}

TypeId resolveBaseTypeRef(AnalysisContext& actx, const AstNodeBase& typeNode, std::string& baseName) {
    baseName = std::string(requiredText(typeNode));
    if (!baseName.empty() && baseName.front() == ':') {
        baseName.erase(0, 1);
    }
    const std::optional<TypeId> resolved = actx.types().resolveTypeRef(typeNode);
    if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknown, typeNode.range(), baseName);
        reportQualifiedNamespaceHint(actx, typeNode.range(), baseName);
        return INVALID_TYPE_ID;
    }
    return *resolved;
}

void checkSumMemberAttributes(AnalysisContext& actx, const AstNodePtr& member) {
    if (!member || !member->is<ElementMember>()) {
        return;
    }
    const auto& a = static_cast<const ElementMember&>(*member);
    checkAttrApplicability(actx.ctx(), {member.get()}, AttrCarrier::EnumMember);
    checkAttrApplicability(actx.ctx(), {a.m_type.get()}, AttrCarrier::TypeUsage);
}

void addSumTypeCountMethod(AnalysisContext& actx, TypeId typeId, std::uint32_t ownerHash) {
    // [call.single-entity-and-axes]: синтетический метод получает синтетическое объявление с валидным DeclId.
    const DeclId syntheticDecl = syntheticDeclId(ownerHash, "sum.count:" + std::to_string(typeId.raw()));
    actx.ctx().declCppFacts().setCppName(syntheticDecl, "count");
    actx.registry().methods().addMethod(typeId, "count", actx.registry().interner().getOrCreateFunctionType(actx.registry().read().getType(type::Int64), {}),
                                        syntheticDecl, {}, {}, {}, Visibility::Public);
}

TypeId resolveSumMemberAnnotationType(AnalysisContext& actx, const AstNodeBase& annotation, std::string_view containerKind, std::string_view containerName) {
    const std::optional<TypeId> resolved = actx.types().resolveTypeRef(annotation);
    if (!resolved.has_value()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownMember, annotation.range(), containerKind, containerName);
        return INVALID_TYPE_ID;
    }
    return actx.registry().read().store().desugaredTypeId(*resolved);
}

bool finalizeSumTypeName(AnalysisContext& actx, NameResolutionPass& core, TypeId sumTypeId, const std::vector<StorageKey>& storageKeys, AstNodeBase& declNode,
                         MapperRange declRange, std::string_view name) {
    actx.types().aliasTypeKeys(sumTypeId, storageKeys, declRange);
    if (!bindTypeName(actx, core, name, sumTypeId, &declNode, declRange)) {
        return false;
    }
    const DeclId declIdentity = declarationIdOf(declNode);
    EXPECT(declIdentity.isValid() && "sum type declaration must carry DeclId (assigned before semantics)");
    const std::uint32_t ownerHash = declIdentity.ownerHash();
    addSumTypeCountMethod(actx, sumTypeId, ownerHash);
    return true;
}

} // namespace semantic
} // namespace trust