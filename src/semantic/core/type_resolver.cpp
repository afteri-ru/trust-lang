#include "semantic/diag.hpp"

// Резолв типов, ключей их регистрации, модульных ссылок и runtime-символов.
#include "types/type_read.hpp"
#include "semantic/core/type_resolver.hpp"

#include "semantic/core/namespace_scope.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/type_set.hpp"
#include "semantic/ref/ref_qualifiers.hpp"
#include "semantic/ref/stack_check.hpp"
#include "attrs/attr.hpp"
#include "attrs/attr_builtin.hpp"
#include "session/context.hpp"
#include "module_api/module_resolver.hpp"
#include "target/target.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/token_type.hpp"
#include "diag/diag.hpp"
#include "types/intrinsics.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "target/runtime_symbols.hpp"
#include "utils/strings.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

TypeResolution::TypeResolution(Context& ctx, TypeSystem& registry, const SymbolTable& symbols, const NamespaceScope& namespaces)
: m_ctx(ctx)
, m_registry(registry)
, m_symbols(symbols)
, m_namespaces(namespaces) {
}

namespace {

/// Итоговая identity аннотации: материализованный resolvedState (const/reftype/policy/impl) либо base.
TypeId annotationIdentity(const AstNodeBase* node, TypeId base) {
    if (node != nullptr && node->kind() == ParserToken::Kind::TypeName) {
        const auto& it = static_cast<const IdentType&>(*node);
        if (it.resolvedState.isValid()) {
            return it.resolvedState.getTypeId();
        }
    }
    return base;
}

/// Аннотация несёт объявленные квалификаторы, требующие материализации.
bool hasDeclarationQualifiers(const AttrPool& attrs, const AstNodeAttr* node) {
    if (node == nullptr) {
        return false;
    }
    const std::string_view names[] = {attr::ReadOnly, attr::Reftype, attr::Deleter, attr::Lifetime, attr::Pin};
    for (const std::string_view name : names) {
        if (node->has_attr(attrs, name)) {
            return true;
        }
    }
    return false;
}

/// Разбор списка размерностей `[...]` (тензор/массив): элемент обязан быть IntLiteral,
/// значение — в диапазоне uint64. Ошибки сообщаются здесь; nullopt — уже диагностировано.
std::optional<std::vector<uint64_t>> parseDimensions(const IdentType& it, DiagnosticEngine& diag, std::string_view nonIntMsg, std::string_view outOfRangeMsg) {
    std::vector<uint64_t> dims;
    if (!it.dims()) {
        return dims;
    }
    dims.reserve(it.dims()->size());
    for (const auto& d : *it.dims()) {
        if (!d || d->kind() != ParserToken::Kind::IntLiteral) {
            diag.reportError(trust::semantic::ErrorId::SemanticError3, d ? d->range() : it.range(), std::string(nonIntMsg));
            return std::nullopt;
        }
        unsigned long long v = 0;
        if (!parseDecimalUInt(requiredText(*d), v)) {
            diag.reportError(trust::semantic::ErrorId::SemanticIsOut, d->range(), std::string(outOfRangeMsg), std::string(requiredText(*d)));
            return std::nullopt;
        }
        dims.push_back(v);
    }
    return dims;
}

} // namespace

std::vector<StorageKey> TypeResolution::typeStorageKeys(std::string_view name) const {
    if (m_symbols.inFilePrivateScope()) {
        return std::vector<StorageKey>{m_symbols.declarationStorageKey(name)};
    }
    return m_symbols.declarationStorageKeys(utils::qualifyTrustName(m_namespaces.namespacePath(), name), /*moduleRoot=*/true, SiteDeclVisibility::Public);
}

std::vector<StorageKey> TypeResolution::typeStorageKeys(const AstNodeBase& decl, std::string_view name) const {
    const SiteDeclVisibility declVisibility =
        decl.isFilePrivate() ? SiteDeclVisibility::Private
                             : (decl.visibility == AstNodeBase::Visibility::Protected ? SiteDeclVisibility::Protected : SiteDeclVisibility::Public);
    return m_symbols.declarationStorageKeys(utils::qualifyTrustName(m_namespaces.namespacePath(), name), /*moduleRoot=*/true, declVisibility);
}

std::string TypeResolution::qualifiedTypeName(std::string_view name) const {
    // Тот же кодек, что у typeStorageKeys: namespace-путь текущей области + имя.
    return utils::qualifyTrustName(m_namespaces.namespacePath(), name);
}

std::optional<TypeId> TypeResolution::lookupTemplateParam(std::string_view name) const {
    for (auto it = m_templateParamScopes.rbegin(); it != m_templateParamScopes.rend(); ++it) {
        auto found = it->find(std::string(name));
        if (found != it->end()) {
            return found->second;
        }
    }
    return std::nullopt;
}

void TypeResolution::pushTemplateParamScope(std::vector<std::pair<std::string, TypeId>> params) const {
    m_templateParamScopes.emplace_back();
    auto& top = m_templateParamScopes.back();
    for (auto& [name, id] : params) {
        top.emplace(std::move(name), id);
    }
}

void TypeResolution::popTemplateParamScope() const {
    EXPECT(!m_templateParamScopes.empty() && "popTemplateParamScope without push");
    m_templateParamScopes.pop_back();
}

void TypeResolution::pushFuncTemplateParamScope(const FuncDecl& func_node) const {
    EXPECT(func_node.m_templateParams.has_value() && "pushFuncTemplateParamScope requires type parameters");
    std::vector<std::pair<std::string, TypeId>> params;
    params.reserve(func_node.m_templateParams->size());
    for (const auto& p : *func_node.m_templateParams) {
        if (!p || !p->is<ArgNode>()) {
            continue;
        }
        // Единый путь интернирования параметра: граница `T:Bound` входит в identity параметра,
        // поэтому scope и прочие потребители обязаны получать один TypeId (semantic/template_param.hpp).
        const TypeId paramId = semantic::templateParamTypeId(*this, m_registry, static_cast<const ArgNode&>(*p), INVALID_TYPE_ID, 0, 0);
        params.emplace_back(std::string(requiredText(*p)), paramId);
    }
    pushTemplateParamScope(std::move(params));
}

std::optional<TypeId> TypeResolution::resolveTupleAnnotation(const IdentType& it, std::string_view name) const {
    // Параметризованный кортеж `Tuple(:Rational, :Rational)` / `Tuple(sum:Rational, ...)` -
    // аннотация структурного Tuple-типа: строим тип через getOrCreateTupleType (элементы
    // позиционные имя="" или именованные). Такой тип становится возвращаемым типом функции ->
    // getOrCreateFunctionType интернирует функции по нему. Распознавание - по типу из реестра
    // (TypeId), а НЕ по строковому сравнению имени. nullopt - аннотация не кортеж.
    if (!it.params() || it.params()->empty()) {
        return std::nullopt;
    }
    auto& reg = m_registry;
    // Резолв имени — единым путём semantic (`lookupTypeName`: скоуп-стек -> ключи реестра).
    if (auto tid = lookupTypeName(name); tid.has_value() && reg.read().store().desugaredTypeId(*tid) == reg.read().getType(type_category::Tuple)) {
        std::vector<std::pair<std::string, QualType>> elems;
        elems.reserve(it.params()->size());
        for (const auto& p : *it.params()) {
            if (!p) {
                continue;
            }
            TypeId et = INVALID_TYPE_ID;
            std::string ename;
            if (p->kind() == ParserToken::Kind::TypeName) {
                et = resolveTypeRef(*p).value_or(INVALID_TYPE_ID); // позиционный тип-параметр :Rational
            } else if (p->kind() == ParserToken::Kind::ArgNode) {
                // Именованный параметр `sum:Rational` -> ArgNode(name, type).
                const auto& pd = static_cast<const ArgNode&>(*p);
                ename = std::string(pd.text());
                if (pd.m_type) {
                    et = resolveTypeRef(*pd.m_type).value_or(INVALID_TYPE_ID);
                }
            }
            elems.emplace_back(ename, QualType::fromTypeId(getUnqualifiedType(et)));
        }
        return reg.interner().getOrCreateTupleType(std::move(elems));
    }
    return std::nullopt;
}

std::optional<TypeId> TypeResolution::resolveRefAnnotation(const AstNodeBase& type_node) const {
    // Символический сигл ссылочного типа в аннотации (`x : &Int32` / `*Int32` / `&?Int32`):
    // `&`/`&?` -> RefMakeExpr, `*` -> RefTakeExpr (грамматика `COLON STAR NAME` -> TAKE).
    // Единственный ребёнок - pointee-тип; сигл (text()) отображается на вид ссылки и применяется
    // к pointee (первая ссылка - fast-path бит, вложенность - составной узел).
    const auto& seq = static_cast<const Sequence&>(type_node);
    if (seq.m_body.empty()) {
        return INVALID_TYPE_ID;
    }
    const auto kind = refKindOfTypeNode(&type_node);
    if (!kind) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnsupportedReference, type_node.range(), ParserToken::name(type_node.kind()));
        return INVALID_TYPE_ID;
    }
    // `^`-суффикс маркера (`&!^`/`&*^`/`&?^`): READONLY — константность привязки; применяется к
    // РЕЗУЛЬТИРУЮЩЕМУ ссылочному типу (единообразно с позицией переменной `&*^ x := ...`).
    const auto* make = type_node.as<RefMakeExpr>();
    bool readonly = make != nullptr && make->m_sigilReadonly;
    // `^` может быть выражен атрибутом ReadOnly на самом узле маркера (applyReadonlyFromCaret):
    // учитываем ОБА носителя, иначе константность привязки теряется.
    if (const auto* attrNode = type_node.as_attr(); attrNode != nullptr && attrNode->has_attr(m_ctx.attrs(), attr::ReadOnly)) {
        readonly = true;
    }
    const auto pointee = resolveTypeRef(*seq.m_body[0]);
    if (!pointee.has_value() || *pointee == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    // Квалификаторы pointee (`^`/`@[readonly]` на имени pointee, напр. `&*^Int32`) материализованы
    // в IdentType::resolvedState, а `resolveTypeRef` возвращает identity без qualifier-байта.
    // Переносим const в ref-тип, иначе он теряется (`getTypeId()`).
    QualType pointeeState = QualType::fromTypeId(*pointee);
    if (seq.m_body[0] && seq.m_body[0]->kind() == ParserToken::Kind::TypeName) {
        const auto* child = static_cast<const IdentType*>(seq.m_body[0].get());
        if (child != nullptr && child->resolvedState.isValid()) {
            pointeeState = child->resolvedState;
        }
    }
    QualType refType = m_registry.interner().applyRefType(pointeeState, *kind);
    if (readonly) {
        // `^`-суффикс маркера (`&!^`/`&*^`/`&?^`) = READONLY-ПРИВЯЗКА (top-level const ссылки,
        // `const Shared<T>`), а не константность цели: остаётся qualifier-фактом (bit B), не identity.
        refType = refType.withConst();
    }
    // Материализация QualType на узле маркера: var_decl_analyzer/codegen читают её, поэтому
    // константность привязки не теряется при возврате identity (`getTypeId()` снимает qualifier).
    if (const auto* makeNode = type_node.as<RefMakeExpr>(); makeNode != nullptr) {
        const_cast<RefMakeExpr*>(makeNode)->m_resultType = refType;
    }
    return refType.getTypeId();
}

std::optional<TypeId> TypeResolution::resolveTypeRef(const AstNodeBase& type_node, TypeId* deleterOutsideType) const {
    // Материализованный результат (кэш): повторный резолв того же узла не переприменяет
    // квалификаторы и не дублирует диагностику.
    if (type_node.kind() == ParserToken::Kind::TypeName) {
        const auto& it = static_cast<const IdentType&>(type_node);
        if (it.resolvedState.isValid() && it.resolvedTypeId.isValid()) {
            return it.resolvedTypeId;
        }
    }
    const std::optional<TypeId> resolved = resolveTypeRefImpl(type_node);
    if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
        return resolved;
    }
    // Аннотация с квалификаторами: финальный тип (const/reftype/policy/impl) материализуется
    // ОДИН раз здесь; identity остаётся базовой для проверок, требующих pointee.
    if (type_node.kind() == ParserToken::Kind::TypeName) {
        const AstNodeAttr* attrNode = type_node.as_attr();
        const AttrPool& attrs = m_ctx.attrs();
        if (hasDeclarationQualifiers(attrs, attrNode)) {
            const auto& it = static_cast<const IdentType&>(type_node);
            it.resolvedState = applyAnnotationQualifiers(QualType::fromTypeId(*resolved), *attrNode, type_node.range(), deleterOutsideType);
        }
    }
    // Материализация факта: кодоген рендерит разрешённый тип узла и не резолвит имя заново.
    recordTypeName(type_node, *resolved);
    return resolved;
}

QualType TypeResolution::applyAnnotationQualifiers(QualType base, const AstNodeAttr& node, MapperRange range, TypeId* deleterOutsideType) const {
    return applyDeclarationQualifiers(m_ctx, *this, base, node, range, deleterOutsideType);
}

void TypeResolution::reportAmbiguousName(const AstNodeBase& node, std::string_view name, const std::vector<ModuleIndex>& candidates,
                                         std::string_view what) const {
    std::string modules;
    for (const ModuleIndex index : candidates) {
        if (!modules.empty()) {
            modules.append(", ");
        }
        modules.append(moduleLabel(index));
    }
    const std::string hint = candidates.empty() ? std::string(name) : utils::qualifyTrustName(moduleLabel(candidates.front()), name);
    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticAmbiguous, node.range(), what, name, modules, hint);
}

void TypeResolution::recordTypeName(const AstNodeBase& node, TypeId type_id) const {
    if (type_id == INVALID_TYPE_ID) {
        return;
    }
    if (!node.is<IdentName>()) {
        return;
    }
    node.as<IdentName>()->resolvedTypeId = type_id;
}

TypeId TypeResolution::typeNameOfSymbol(const Symbol& sym) const {
    if (sym.decl == nullptr) {
        return INVALID_TYPE_ID;
    }
    // Нативный шаблон-ТИП объявляется оператором типа (`<T> Name ::= %cpp { };`), а не FuncDecl
    // (остальные FuncDecl — функции, не типы). Struct/Class — RecordDecl/ClassDecl, алиасы — TypeDecl.
    const bool denotesType = isTypeDeclKind(sym.decl->kind());
    return denotesType ? sym.type.getTypeId() : INVALID_TYPE_ID;
}

void TypeResolution::aliasTypeKeys(TypeId id, const std::vector<StorageKey>& keys) const {
    for (std::size_t i = 1; i < keys.size(); ++i) {
        m_registry.names().aliasKey(id, keys[i]);
    }
}

std::optional<TypeId> TypeResolution::lookupTypeNameInRegistry(std::string_view name) const {
    // Ключи visibility: private/hidden текущего модуля, затем квалифицированное имя, затем плоское.
    const std::string qualified = utils::qualifyTrustName(m_namespaces.namespacePath(), name);
    for (const auto& key : m_symbols.storageKeyVariants(qualified)) {
        if (auto id = m_ctx.readTypes().findType(key)) {
            return id;
        }
    }
    if (qualified != name) {
        for (const auto& key : m_symbols.storageKeyVariants(name)) {
            if (auto id = m_ctx.readTypes().findType(key)) {
                return id;
            }
        }
    }
    // Плоская экспортируемая привязка (site-binding либо единственный экспорт по имени):
    // устойчива к резолву ВНЕ текущего импорт-скоупа (верификация сигнатуры после обхода).
    if (auto id = m_ctx.readTypes().findType(name)) {
        const TypeReadModel& reg = m_ctx.readTypes();
        const ModuleIndex module = reg.store().moduleOf(*id);
        if (!module.isValid()) {
            return id; // встроенный/глобальный домен: сайт-видимость не применима
        }
        const std::string qualified = utils::qualifyTrustName(reg.store().namespacePath(*id), reg.store().nameOf(*id));
        // Прямой сайт импорта модуля-владельца: `maskBypass` находит и скрытые маской имена —
        // это признак того, что имя пришло НЕ реэкспортом, поэтому применяем обычную видимость.
        if (m_symbols.findVisibleFromModule(module, qualified, /*maskBypass=*/true) == nullptr) {
            return id; // нет прямого сайта: уникальный экспорт виден через реэкспорт
        }
        if (m_symbols.findVisibleFromModule(module, qualified) != nullptr) {
            return id; // прямо импортировано и не скрыто маской
        }
        // прямо импортировано, но скрыто маской — невидимо (visibility-aware)
    }
    return std::nullopt;
}

std::optional<TypeId> TypeResolution::lookupTypeName(std::string_view name) const {
    if (const Symbol* s = m_symbols.resolve(name);
        s != nullptr && s->decl != nullptr && isTypeDeclKind(s->decl->kind()) && s->type.getTypeId() != INVALID_TYPE_ID) {
        return s->type.getTypeId();
    }
    return lookupTypeNameInRegistry(name);
}

std::optional<TypeId> TypeResolution::resolveTemplateArgNode(const AstNodeBase& arg) const {
    switch (arg.kind()) {
    case ParserToken::Kind::TypeName:
    case ParserToken::Kind::RefMakeExpr:
    case ParserToken::Kind::RefTakeExpr:
        return resolveTypeRef(arg);
    case ParserToken::Kind::Ident: {
        // Голое `T` в типовых аргументах: scope типовых параметров функции/класса, затем реестр.
        const std::string_view name = utils::stripTypeSigil(requiredText(arg));
        if (auto tp = lookupTemplateParam(name)) {
            return *tp;
        }
        if (const Symbol* s = m_symbols.resolve(name);
            s != nullptr && s->type.getTypeId() != INVALID_TYPE_ID &&
            m_registry.read().store().isTemplateParamType(m_registry.read().store().desugaredTypeId(s->type.getTypeId()))) {
            return s->type.getTypeId();
        }
        return lookupTypeName(name);
    }
    default:
        return std::nullopt; // value-аргумент шаблона: не тип
    }
}

std::optional<TypeId> TypeResolution::resolveFunctionTypeAnnotation(const IdentType& it) const {
    const auto& args = *it.templateArgs();
    if (args.empty()) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticFunctionRequiresReturn, it.range());
        return std::nullopt;
    }
    TypeId returnType = INVALID_TYPE_ID;
    bool hasReturn = false;
    bool sawPack = false;
    std::vector<TypeId> paramTypes;
    TypeId variadicType = INVALID_TYPE_ID;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const AstNodePtr& argNode = args[i].node;
        if (!argNode) {
            continue;
        }
        const std::optional<TypeId> resolved = resolveTemplateArgNode(*argNode);
        if (!resolved.has_value() || *resolved == INVALID_TYPE_ID) {
            if (argNode->kind() == ParserToken::Kind::TypeName || argNode->kind() == ParserToken::Kind::Ident) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeArgumentIn, argNode->range(), requiredText(*argNode));
            } else {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticFunction, argNode->range());
            }
            return std::nullopt;
        }
        const TypeId type = getUnqualifiedType(*resolved);
        if (args[i].isPack) {
            if (i + 1 != args.size()) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticInFunctionThe, argNode->range());
                return std::nullopt;
            }
            if (!hasReturn) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticInFunction, argNode->range());
                return std::nullopt;
            }
            sawPack = true;
            // `...` в объявлении функции де-эрэйзится как «любой тип» (buildFuncType использует
            // sentinel Auto); `:Any...` в аннотации означает ровно это, поэтому нормализуем Any→Auto.
            const TypeId anyId = m_ctx.readTypes().getType(type_generic::Any);
            variadicType = (anyId != INVALID_TYPE_ID && m_ctx.readTypes().store().desugaredTypeId(type) == m_ctx.readTypes().store().desugaredTypeId(anyId))
                               ? m_ctx.readTypes().getType(type_generic::Auto)
                               : type;
            continue;
        }
        if (sawPack) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticIn, argNode->range());
            return std::nullopt;
        }
        if (!hasReturn) {
            returnType = type;
            hasReturn = true;
        } else {
            paramTypes.push_back(type);
        }
    }
    if (!hasReturn) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticFunctionRequires, it.range());
        return std::nullopt;
    }
    return m_registry.interner().getOrCreateFunctionType(returnType, std::move(paramTypes), variadicType);
}

std::string TypeResolution::moduleLabel(ModuleIndex index) const {
    const ModuleResolver* resolver = m_ctx.moduleResolver();
    EXPECT(resolver != nullptr && "moduleLabel: Pipeline must inject ModuleLoader into Context");
    return std::string(resolver->moduleLogicalName(index));
}

std::optional<TypeId> TypeResolution::resolveTypeRefImpl(const AstNodeBase& type_node) const {
    // Inline-набор типов (`:(:A + :B)`) как ТИП: единый вход построения набора (`internTypeSet`).
    // Позиция значения — без структурных веток (`~~`/`<~` выражают границу/интерфейс, не значение).
    if (type_node.kind() == ParserToken::Kind::TypeSet) {
        const std::optional<TypeId> set =
            semantic::internTypeSet(*this, m_registry, m_ctx.diag(), "", static_cast<const Sequence&>(type_node), /*allowStructural=*/false);
        // Возвращаем ЗНАЧЕНИЕ (INVALID при ошибке): причина уже выдана, generic «unknown type» не дублируем.
        return std::optional<TypeId>{set.value_or(INVALID_TYPE_ID)};
    }
    if (type_node.kind() == ParserToken::Kind::RefMakeExpr || type_node.kind() == ParserToken::Kind::RefTakeExpr) {
        return resolveRefAnnotation(type_node);
    }
    if (type_node.kind() != ParserToken::Kind::TypeName) {
        return std::nullopt;
    }
    const auto& it = static_cast<const IdentType&>(type_node);
    // Указатель на член (`mptr`): аннотация `<Class>::<MemberType>` -> MemberPointerTypeData
    // (C++ `MemberType Class::*`). Единственный вход построения — getOrCreateMemberPointerType.
    if (const AstNodeAttr* a = type_node.as_attr(); a != nullptr) {
        const auto rk = refKindOfAttr(m_ctx.attrs(), *a);
        if (rk.has_value() && *rk == RefType::kMptr) {
            const std::string_view text = utils::stripTypeSigil(it.text());
            const std::size_t pos = text.rfind("::");
            if (pos == std::string_view::npos || pos == 0 || pos + 2 >= text.size()) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticMemberPointer, type_node.range(), it.text());
                return INVALID_TYPE_ID;
            }
            const std::string_view classPart = text.substr(0, pos);
            const std::string_view memberPart = text.substr(pos + 2);
            const auto cls = lookupTypeName(classPart);
            const auto mem = lookupTypeName(memberPart);
            if (!cls.has_value()) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownClass, type_node.range(), classPart);
                return INVALID_TYPE_ID;
            }
            if (!mem.has_value()) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownMemberType, type_node.range(), memberPart);
                return INVALID_TYPE_ID;
            }
            return m_registry.interner().getOrCreateMemberPointerType(getUnqualifiedType(*cls), getUnqualifiedType(*mem));
        }
    }
    std::string_view name = utils::stripTypeSigil(it.text());
    // `:$` — статический тип текущего контекста (ближайшее тело типа). Вне тела типа псевдо-имя
    // `$` не обозначает тип: это ошибка (у `$` нет иного смысла в позиции типа).
    if (name == "$") {
        const TypeId body = m_namespaces.currentTypeBodyId();
        if (!body.isValid()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticStaticType, type_node.range());
            return INVALID_TYPE_ID;
        }
        return body;
    }
    // Неоднозначное голое имя типа (импортировано из нескольких модулей) — ошибка на сайте;
    // выбор только квалификацией `\модуль::T`.
    if (const std::vector<ModuleIndex>* candidates = m_symbols.ambiguousModules(name); candidates != nullptr) {
        reportAmbiguousName(type_node, name, *candidates, "type name");
        return INVALID_TYPE_ID;
    }
    // Встроенный функциональный тип значения `:Function<:Ret, :P1, ..., :T...>` (return-first).
    // `Function` — зарезервированное имя: без аргументов это ошибка, второй трактовки нет (R1).
    if (name == type_category::Function) {
        if (!it.isTemplate()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticFunctionIsThe, type_node.range());
            return INVALID_TYPE_ID;
        }
        const std::optional<TypeId> fn = resolveFunctionTypeAnnotation(it);
        return fn.has_value() ? std::optional<TypeId>{*fn} : std::nullopt;
    }
    // Нативный шаблон-тип `vector<Int32>` (IdentType::isTemplate): резолв абстрактного шаблона по
    // имени + интернирование конкретной инстанциации. Встроенные контейнеры (`std::vector` →
    // `:Array`) инстанцируются через Array-структуру (объединение с `:Array`); прочие - через
    // NativeTemplateTypeData. Если базы-шаблона нет - это ошибка (в т.ч. shift→template
    // переработал сравнение `:Int8 < 5` в `:Int8<5>`, где Int8 не шаблон).
    if (name == type::Str) {
        if (!it.isTemplate()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticStrIs, type_node.range());
            return INVALID_TYPE_ID;
        }
        const auto& targs = *it.templateArgs();
        if (targs.size() != 1) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateStr, it.range());
            return INVALID_TYPE_ID;
        }
        const TypeId elem = targs.front().node ? resolveTemplateArgNode(*targs.front().node).value_or(INVALID_TYPE_ID) : INVALID_TYPE_ID;
        if (elem == INVALID_TYPE_ID) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticCannotResolve, it.range());
            return INVALID_TYPE_ID;
        }
        const TypeId canonicalElem = getUnqualifiedType(m_registry.read().store().desugaredTypeId(elem));
        if (typeGroupOf(canonicalElem) != Group::kChars && typeGroupOf(canonicalElem) != Group::kTemplateParam) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticStr, it.range());
            return INVALID_TYPE_ID;
        }
        return m_registry.interner().getOrCreateStringType(canonicalElem);
    }
    // Динамический builtin-контейнер `:Vector<:Elem>` — структурный `Vector<Elem>`
    // (`getOrCreateVectorType`, тот же Group::kContainers). Абстрактный `:Vector` (без аргументов)
    // остаётся валидным и резолвится обычным путём (его API объявляет builtin/vector.src).
    if (name == type::Vector && it.isTemplate()) {
        const auto& targs = *it.templateArgs();
        if (targs.size() != 1) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplate, it.range(), name);
            return INVALID_TYPE_ID;
        }
        const TypeId elem = targs.front().node ? resolveTemplateArgNode(*targs.front().node).value_or(INVALID_TYPE_ID) : INVALID_TYPE_ID;
        if (elem == INVALID_TYPE_ID) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticCannotResolve, it.range());
            return INVALID_TYPE_ID;
        }
        return m_registry.interner().getOrCreateVectorType(getUnqualifiedType(elem));
    }
    if (it.isTemplate()) {
        auto& reg = m_registry;
        auto base = lookupTypeName(name);
        // Шаблонная позиция: symbol-резолв мог вернуть ПРЕДОБЪЯВЛЕНИЕ (non-template), затеняющее
        // зарегистрированный provider-шаблон (интерфейс импортируется позже, чем резолвится
        // сигнатура). Для синтаксической формы `Name<...>` база обязана быть шаблоном: если
        // найденный тип — не шаблон, используем зарегистрированный шаблон (тот же кодек ключей).
        if (base.has_value() && !reg.read().store().isRecordTemplate(*base) && !reg.read().store().isNativeTemplateType(*base)) {
            if (auto registered = lookupTypeNameInRegistry(name);
                registered.has_value() && (reg.read().store().isRecordTemplate(*registered) || reg.read().store().isNativeTemplateType(*registered))) {
                base = *registered;
            }
        }
        // Резолв типовых аргументов (общий для record- и native-шаблонов): `:Int32`, `:MyClass<:Int8>`
        // либо голое имя `Int32`.
        const auto resolveArgs = [&]() {
            std::vector<TypeId> args;
            if (it.templateArgs()) {
                const auto& targs = *it.templateArgs();
                size_t packCount = 0;
                for (size_t idx = 0; idx < targs.size(); ++idx) {
                    const auto& a = targs[idx].node;
                    if (!a) {
                        continue;
                    }
                    TypeId at = INVALID_TYPE_ID;
                    if (const std::optional<TypeId> resolvedArg = resolveTemplateArgNode(*a)) {
                        at = *resolvedArg;
                    }
                    if (at == INVALID_TYPE_ID) {
                        // Неразрешённый ТИПОВОЙ аргумент - ошибка, а не тихий пропуск
                        // (value-аргументы: digits/literal/paren - отдельные kind, сюда не входят).
                        if (a->kind() == ParserToken::Kind::TypeName || a->kind() == ParserToken::Kind::Ident) {
                            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeArgument, a->range(), requiredText(*a));
                        }
                        continue;
                    }
                    at = getUnqualifiedType(at);
                    const bool isPackArg = targs[idx].isPack;
                    if (isPackArg) {
                        ++packCount;
                        if (!reg.read().store().isTemplateParamType(reg.read().store().desugaredTypeId(at))) {
                            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTypeParameterPackExpansion, a->range());
                            continue;
                        }
                        at = reg.interner().getOrCreatePackExpansionType(at);
                    }
                    args.push_back(at);
                }
                if (packCount > 1) {
                    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticZip, it.range());
                }
            }
            return args;
        };
        // Пользовательский шаблон-класс (`<T> :Box ::= :Class{...}`): инстанциация record-шаблона.
        if (base.has_value() && reg.read().store().isRecordTemplate(*base)) {
            const std::size_t expected = reg.read().store().templateParamsOf(*base).size();
            std::vector<TypeId> args = resolveArgs();
            for (const TypeId a : args) {
                if (reg.read().store().isPackExpansionType(a)) {
                    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticRecord, it.range(), name);
                    return INVALID_TYPE_ID;
                }
            }
            if (args.size() != expected) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateExpects, it.range(), name, expected, args.size());
                return INVALID_TYPE_ID;
            }
            // Контекст инстанциации (R30/R50): диагностики внутри (лимит глубины, цикл, подстановка
            // полей) идут с цепочкой Notes «in instantiation of …» + точкой запроса. Стек — у
            // владельца диагностики (`diag`), а не в AST/узле.
            DiagnosticEngine::ContextScope instantiationScope(m_ctx.diag(), it.range(), std::format("in instantiation of template '{}'", name));
            return reg.interner().getOrCreateRecordTemplateInstance(*base, std::move(args));
        }
        // Имя не найдено либо найдено, но не является шаблоном (record-шаблоны обработаны выше).
        if (!base.has_value() || !reg.read().store().isNativeTemplateType(*base)) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTypeIsNot, it.range(), name);
            return INVALID_TYPE_ID;
        }
        const TypeReadModel trend = m_ctx.readTypes();
        const CppTypeFacts* baseFacts = m_ctx.target().typeCppFacts().factsOf(trend.store().cppFactsKeyOf(trend.store().desugaredTypeId(*base)));
        const std::string cppTpl = baseFacts != nullptr ? baseFacts->cppTemplate : std::string{};
        std::vector<TypeId> args = resolveArgs();
        // `Optional` — встроенный шаблон ровно с одним типовым аргументом; явная диагностика
        // вместо надежды на C++ static_assert (`std::optional<T, U>`).
        if (trend.store().desugaredTypeId(*base) == trend.store().desugaredTypeId(optionalBaseType(trend)) && args.size() != 1) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplate, it.range(), name);
            return INVALID_TYPE_ID;
        }
        // Встроенный контейнер `std::vector` → динамический `:Vector<Elem>` (ОДНА идентичность;
        // `std::array` не спец-случай: фиксированный массив задаётся `:Elem[N]`).
        if (cppTpl == "std::vector" && !args.empty()) {
            if (reg.read().store().isPackExpansionType(args[0])) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticType, it.range());
                return INVALID_TYPE_ID;
            }
            return reg.interner().getOrCreateVectorType(args[0]);
        }
        // Общий нативный шаблон (`std::pair` и т.п.): идентичность — языковой ключ (абстрактный
        // шаблон `*base`); C++-имя/include — целевые факты абстрактного шаблона (on-use).
        return reg.interner().getOrCreateNativeTemplateType(*base, std::move(args));
    }
    if (auto tuple = resolveTupleAnnotation(it, name); tuple.has_value()) {
        return tuple;
    }
    // Типовой параметр активной generic-функции (`<T> f(x: T)`): его TypeId живёт в
    // template-param scope AnalysisContext, а не в SymbolTable (имя функции должно
    // регистрироваться во внешнем скоупе).
    if (auto tp = lookupTemplateParam(name)) {
        return *tp;
    }
    // Пользовательские алиасы, связанные в скоуп-стеке (с учётом shadowing).
    if (const Symbol* s = m_symbols.resolve(name)) {
        // Типовой параметр шаблона (Symbol с типом Group::kTemplateParam): возвращаем его тип,
        // чтобы поля/методы `: T` резолвились внутри определения шаблон-класса.
        if (s->type.getTypeId() != INVALID_TYPE_ID && m_ctx.readTypes().store().isTemplateParamType(s->type.getTypeId())) {
            return s->type.getTypeId();
        }
        if (s->decl && s->decl->kind() == ParserToken::Kind::TypeDecl && s->type.getTypeId() != INVALID_TYPE_ID) {
            // Абстрактный пользовательский шаблон-класс без аргументов (`:Box` вместо `Box<...>`).
            if (m_ctx.readTypes().store().isRecordTemplate(s->type.getTypeId())) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateRequires, it.range(), name, name);
                return INVALID_TYPE_ID;
            }
            // Массив фиксированного размера из пользовательского типа (`Rows: Row[2]`): из-за
            // раннего symbol-резолва общий путь размерностей ниже недостижим — применяем здесь
            // (тот же смысл, что у builtin-элемента: `:Elem[N]` → Array<Elem, [N]>).
            if (it.dims() && !it.dims()->empty()) {
                auto parsed = parseDimensions(it, m_ctx.diag(), "array dimension must be an integer literal", "array dimension");
                if (!parsed) {
                    return INVALID_TYPE_ID;
                }
                return m_registry.interner().getOrCreateArrayType(s->type.getTypeId(), std::move(*parsed));
            }
            return s->type.getTypeId();
        }
    }
    // Builtin-типы и глобальные алиасы - в реестре типов (объявления скоупа - выше).
    auto base = lookupTypeName(name);
    if (!base.has_value()) {
        return std::nullopt;
    }
    // Абстрактный пользовательский шаблон-класс без аргументов (`:Box` вместо `Box<...>`) - ошибка.
    if (m_ctx.readTypes().store().isRecordTemplate(*base)) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateRequires, it.range(), name, name);
        return INVALID_TYPE_ID;
    }
    // Голый native-шаблон (`:Optional`, `:vector`) без аргументов — не тип-значение:
    // инстанциация требует типовых аргументов (`:Optional<Int32>`).
    if (m_ctx.readTypes().store().isNativeTemplateType(*base)) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateRequires, it.range(), name, name);
        return INVALID_TYPE_ID;
    }
    // Тензорный тип `:Tensor[dims]`: dtype выводится из инициализатора (аннотации элементов
    // или значений). `:Tensor(...)` с типовым аргументом не является синтаксисом языка.
    const TypeId abstractTensor = m_ctx.readTypes().store().abstractTensorOf(*base);
    if (abstractTensor != INVALID_TYPE_ID) {
        const bool sparse = abstractTensor == m_ctx.readTypes().getType(type::SparseTensor);
        if (it.params() && !it.params()->empty()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTensorElement, it.range());
            return INVALID_TYPE_ID;
        }
        std::vector<uint64_t> shape;
        if (it.dims() && !it.dims()->empty()) {
            auto parsed = parseDimensions(it, m_ctx.diag(), "tensor shape dimensions must be integer literals", "tensor dimension");
            if (!parsed) {
                return INVALID_TYPE_ID;
            }
            shape = std::move(*parsed);
        }
        if (shape.empty()) {
            return *base; // `:Tensor` без формы - абстрактный (методы/динамический тип)
        }
        // dtype неизвестен: временный тип с Any; coerceArrayInitToTarget заменит его конкретным
        // по аннотации элемента/инициализатору. Без инициализатора кодогенерация даст диагностику.
        return m_registry.interner().getOrCreateTensorType(m_ctx.readTypes().getType(type_generic::Auto), std::move(shape), sparse);
    }
    // `:Elem[d1,d2,...]` (более одной размерности) - тензор с элементным типом Elem.
    // Одномерное `:Elem[n]` остаётся массивом (фиксированный std::array).
    if (it.dims() && it.dims()->size() > 1) {
        const TypeId baseCanon = m_ctx.readTypes().store().desugaredTypeId(*base);
        const Group elemGroup = typeGroupOf(baseCanon);
        const bool scalarElem = isArithmeticOrLogicalGroup(elemGroup);
        if (scalarElem) {
            auto parsed = parseDimensions(it, m_ctx.diag(), "tensor shape dimensions must be integer literals", "tensor dimension");
            if (!parsed) {
                return INVALID_TYPE_ID;
            }
            return m_registry.interner().getOrCreateTensorType(*base, std::move(*parsed));
        }
    }
    // Тип-определение массива `:Elem[3]` / `:Elem[3,4]`: размерности из `[...]` (без финальной
    // запятой) → структурный Array<Elem, dims> (ArrayTypeData). Определения N-D (`[3,4]`) работают
    // без кодогенерации (диагностика «не реализовано» при генерации); 1D (`[3]`) - фиксированный
    // (std::array). Размерности кладутся в данные типа.
    if (it.dims() && !it.dims()->empty()) {
        std::vector<uint64_t> dims;
        auto parsed = parseDimensions(it, m_ctx.diag(), "array dimension must be an integer literal", "array dimension");
        if (!parsed) {
            return INVALID_TYPE_ID;
        }
        dims = std::move(*parsed);
        if (!dims.empty()) {
            // Определение типа массива `:Elem[3]`: изменяемый массив (std::vector) с известной
            // размерностью (для проверки границ при доступе). N-D определения работают без
            // кодогенерации (при генерации - диагностика «не реализовано»).
            return m_registry.interner().getOrCreateArrayType(*base, std::move(dims));
        }
    }
    return base;
}
TypeId TypeResolution::buildFuncType(const FuncDecl& func_node) const {
    std::vector<TypeId> paramTypes;
    bool variadic = false;
    TypeId paramPackType = INVALID_TYPE_ID;
    uint8_t paramPackPosition = 0;
    if (func_node.m_params) {
        const size_t nparams = func_node.m_params->size();
        for (size_t i = 0; i < nparams; ++i) {
            const auto& p = (*func_node.m_params)[i];
            if (!p || p->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            const auto& pd = static_cast<const ArgNode&>(*p);
            // Замыкающее многоточие ПРОТОТИПА (`f(a:Int32, ...)`) - «произвольное число аргументов
            // в последней позиции», а НЕ параметр: в paramTypes НЕ входит, кодируется variadicType
            // (= Any: тип не фиксирован). В C++ эмитится как чистая variadic-метка `...` (по AST).
            if (isVariadicParamMarker(p.get())) {
                variadic = true;
                continue;
            }
            TypeId pt = INVALID_TYPE_ID;
            if (pd.m_type) {
                pt = annotationIdentity(pd.m_type.get(), resolveTypeRef(*pd.m_type).value_or(INVALID_TYPE_ID));
            }
            // Optional-параметр (`a? : T`): тип параметра — Optional<T> (маркер объявления).
            if (pd.has_attr(m_ctx.attrs(), attr::Optional) && pt != INVALID_TYPE_ID) {
                pt = makeOptionalType(m_registry, pt);
            }
            // Типовой пакет параметров (`xs: T...`): отдельный слот сигнатуры. Форму
            // (один pack, trailing) валидирует analyzeFuncDecl ДО buildFuncType - здесь только
            // инвариант, без дублирования диагностик.
            if (pd.isTypePack) {
                EXPECT(paramPackType == INVALID_TYPE_ID && "multiple type parameter packs must be rejected before buildFuncType");
                EXPECT(i + 1 == nparams && "non-trailing type parameter pack must be rejected before buildFuncType");
                paramPackType = pt;
                paramPackPosition = 1; // trailing
                continue;
            }
            paramTypes.push_back(pt);
        }
    }

    TypeId returnType = INVALID_TYPE_ID; // INVALID = Void
    if (func_node.m_type) {
        returnType = annotationIdentity(func_node.m_type.get(), resolveTypeRef(*func_node.m_type).value_or(INVALID_TYPE_ID));
    }
    const TypeId variadicType = variadic ? m_ctx.readTypes().getType(type_generic::Auto) : INVALID_TYPE_ID;

    // Функция с trust-условиями (пред/пост, m_trust) получает ОТДЕЛЬНЫЙ функциональный TypeId
    // от идентичной сигнатуры без условий (бит kTrustFlag в TypeKind, см. registry.hpp).
    return m_registry.interner().getOrCreateFunctionType(returnType, paramTypes, variadicType, !func_node.m_trust.empty(), paramPackType, paramPackPosition);
}

TypeId TypeResolution::buildLambdaValueType(const FuncDecl& func_node) const {
    // Собственный scope типовых параметров: функция вызывается и ПОСЛЕ выхода из скоупа лямбды
    // (например, при чтении типа значения в вызове) — резолв `:T` обязан работать детерминированно.
    const bool scoped = func_node.m_templateParams.has_value();
    if (scoped) {
        pushFuncTemplateParamScope(func_node);
    }
    const TypeId signature = buildFuncType(func_node);
    if (scoped) {
        popTemplateParamScope();
    }
    if (signature == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    if (!func_node.m_templateParams.has_value()) {
        // Тип значения обычной лямбды — мономорфный функциональный тип.
        return signature;
    }
    // Generic-лямбда: НОМИНАЛЬНЫЙ closure-тип (именованный closure-класс с шаблонным operator() в C++).
    // Устойчивая идентичность — `DeclId` лямбды (R23, назначается до семантики и переживает клон).
    const DeclId declId = func_node.declId();
    EXPECT(declId.isValid() && "generic lambda closure type requires a declaration id");
    return m_registry.interner().getOrCreateClosureType(signature, declId.value());
}

void TypeResolution::coerceTemplateCtor(AstNodeBase* init, TypeId target) const {
    if (init == nullptr || target == INVALID_TYPE_ID || init->kind() != ParserToken::Kind::CallExpr) {
        return;
    }
    auto& call = static_cast<CallExpr&>(*init);
    if (!call.m_callee || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    TypeSystem& reg = m_registry;
    // Callee обозначает тип? Предпочтителен материализованный `resolvedTypeId`; если обход ещё
    // не записал его, резолвим символ в скоупе (учитывает shadowing) и записываем факт.
    TypeId calleeType = call.m_callee->as<IdentName>()->resolvedTypeId;
    if (calleeType == INVALID_TYPE_ID) {
        if (const Symbol* calleeSym = m_symbols.resolve(requiredText(*call.m_callee))) {
            calleeType = typeNameOfSymbol(*calleeSym);
            if (calleeType != INVALID_TYPE_ID) {
                recordTypeName(*call.m_callee, calleeType);
            }
        }
    }
    if (calleeType == INVALID_TYPE_ID) {
        return;
    }
    // Record-шаблон: тип-цель обязан быть инстанциацией ИМЕННО этого шаблона.
    if (reg.read().store().isRecordTemplate(calleeType)) {
        const auto inst = reg.read().store().instanceOf(target);
        if (!inst) {
            return;
        }
        if (reg.read().store().desugaredTypeId(inst->templateOf) != reg.read().store().desugaredTypeId(calleeType)) {
            return;
        }
        call.resultType = target;
        call.resultState = QualType::fromTypeId(target);
        return;
    }
    // Native-шаблон (Iterator<T>): цель - его инстанциация с тем же C++-шаблоном.
    if (reg.read().store().isNativeTemplateType(calleeType) && reg.read().store().isNativeTemplateType(target)) {
        // Языковая идентичность (абстрактный шаблон `templateOf`, R37): совпадение abstract-шаблонов.
        if (reg.read().store().nativeTemplateOwner(target) != reg.read().store().nativeTemplateOwner(calleeType)) {
            return;
        }
        call.resultType = target;
        call.resultState = QualType::fromTypeId(target);
    }
}

bool TypeResolution::isRegisteredRuntimeSymbol(std::string_view name) const {
    // Имя в trust-коде сопоставляется с ИСТОЧНИК-именем реестра (C++-символ отличается
    // пространством имён, напр. `_print_` ↔ `trust::_print_`).
    return findRuntimeSymbolBySourceName(name).has_value();
}

bool TypeResolution::isRegisteredIntrinsic(std::string_view name) const {
    // Интринсик - не нативная функция: имя сопоставляется дословно (без '%').
    // Функции контроля стека (`trust_stack_check*`) — тоже записи реестра интринсиков.
    return findIntrinsicByName(name).has_value();
}

const AstNodeBase* TypeResolution::trustTypeDeclOf(TypeId typeId) const {
    if (typeId == INVALID_TYPE_ID || !isTrustedType(typeId)) {
        return nullptr;
    }
    const TypeReadModel trend = m_ctx.readTypes();
    const std::string_view typeName = trend.store().nameOf(getUnqualifiedType(typeId));
    if (typeName.empty()) {
        return nullptr;
    }
    const Symbol* s = m_symbols.resolve(typeName);
    if (s == nullptr || s->decl == nullptr || s->decl->kind() != ParserToken::Kind::TypeDecl) {
        return nullptr;
    }
    return s->decl;
}

} // namespace trust
