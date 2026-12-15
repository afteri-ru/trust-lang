#include "semantic/diag.hpp"

#include "semantic/decl/type_declaration.hpp"

#include "semantic/core/name_resolution.hpp"
#include "semantic/core/namespace_scope.hpp"
#include "symbols/decl_binders.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/exported_signature_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/operator_check.hpp"
#include "session/context.hpp"
#include "ast/token.hpp"
#include "types/types.hpp"
#include "types/type_system.hpp"
#include "types/call.hpp"
#include "utils/strings.hpp"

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

bool bindTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range) {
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
    for (auto& hook : core.hooks()) {
        hook->onDeclare(symbol);
    }
    return true;
}

bool completeForwardTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range,
                             StorageKey storageKey) {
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
    TypeSystem& registry = actx.registry();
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
            registry.methods().completeMethodOverload(owner, key, *existingIndex, callableParamInfo(f), f.m_isOperator ? DeclId{} : f.declId(), f.visibility,
                                                      isVirtual);
            return signature;
        }
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWith, f.range(), what, displayName);
        return std::nullopt;
    }
    if (registry.read().methods().hasOwnMethodSignature(owner, key, signature, binders)) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWith, f.range(), what, displayName);
        return std::nullopt;
    }
    registry.methods().addMethod(owner, key, signature, {}, callableParamInfo(f), binders, f.visibility, f.m_isOperator ? DeclId{} : f.declId(), isVirtual);
    return signature;
}

bool registerMemberOperator(AnalysisContext& actx, TypeId owner, const MethodKey& key, FuncDecl& f, const TemplateBinders& binders, bool isVirtual) {
    if (!validateOperatorDecl(actx.ctx(), f, /*isMember=*/true)) {
        return false;
    }
    return registerMethodSignature(actx, owner, key, f, binders, "operator", op::symbolOfFunction(f.text()), isVirtual).has_value();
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

void addSumTypeCountMethod(TypeSystem& reg, TypeId typeId) {
    reg.methods().addMethod(typeId, "count", reg.interner().getOrCreateFunctionType(reg.read().getType(type::Int64), {}));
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
    addSumTypeCountMethod(actx.registry(), sumTypeId);
    return true;
}

} // namespace semantic
} // namespace trust