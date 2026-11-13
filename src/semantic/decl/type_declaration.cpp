#include "semantic/decl/type_declaration.hpp"

#include "semantic/core/name_resolution.hpp"
#include "semantic/decl/exported_signature_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
#include "utils/strings.hpp"

#include <string>

namespace trust {
namespace semantic {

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
        actx.ctx().diag().report(Severity::Error, range, "duplicate declaration '{}'", name);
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
        actx.ctx().diag().report(Severity::Error, range, "duplicate declaration '{}'", name);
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
        actx.ctx().diag().report(Severity::Error, range, "duplicate declaration '{}'", name);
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
    const TypeId signature = actx.types().buildFuncType(f);
    if (signature == INVALID_TYPE_ID) {
        return std::nullopt; // сигнатура уже диагностирована
    }
    TypeSystem& registry = actx.registry();
    if (registry.read().methods().hasOwnMethodSignature(owner, key, signature, binders)) {
        actx.ctx().diag().report(Severity::Error, f.range(), "{} '{}' with the same parameter types is already declared in this type", what, displayName);
        return std::nullopt;
    }
    registry.methods().addMethod(owner, key, signature, {}, callableParamInfo(f), binders, f.visibility, f.m_isOperator ? DeclId{} : f.declId(), isVirtual);
    return signature;
}

TypeId resolveBaseTypeRef(AnalysisContext& actx, const AstNodeBase& typeNode, std::string& baseName) {
    baseName = std::string(requiredText(typeNode));
    if (!baseName.empty() && baseName.front() == ':') {
        baseName.erase(0, 1);
    }
    const std::optional<TypeId> resolved = actx.types().resolveTypeRef(typeNode);
    if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
        actx.ctx().diag().report(Severity::Error, typeNode.range(), "unknown base type '{}'", baseName);
        return INVALID_TYPE_ID;
    }
    return *resolved;
}

} // namespace semantic
} // namespace trust