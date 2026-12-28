#include "semantic/core/type_materialization.hpp"
#include "semantic/diag.hpp"

// Резолв типов, ключей их регистрации, модульных ссылок и runtime-символов.
#include "types/type_read.hpp"
#include "semantic/core/type_resolver.hpp"

#include "semantic/core/namespace_scope.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/type_set.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/ref/ref_qualifiers.hpp"
#include "semantic/ref/stack_check.hpp"
#include "attrs/attr.hpp"
#include "attrs/attr_builtin.hpp"
#include "session/context.hpp"
#include "module_api/module_resolver.hpp"
#include "target/target.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/binary_op.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/token_type.hpp"
#include "diag/diag.hpp"
#include "types/intrinsics.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "target/runtime_symbols.hpp"
#include "utils/strings.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <format>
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

/// Свернуть ЦЕЛОЧИСЛЕННОЕ константное выражение value-аргумента шаблона (`array<Int32, (1+2)>`):
/// целочисленный литерал, унарный минус (конвертер уже свернул его в литерал `-N`) или арифметика
/// `+ - * / %` над константами. nullopt — не константа (деление/остаток на 0 тоже nullopt).
std::optional<std::int64_t> foldIntConstant(const AstNodeBase& node) {
    switch (node.kind()) {
    case ParserToken::Kind::IntLiteral: {
        const std::string text{requiredText(node)};
        if (text.empty()) {
            return std::nullopt;
        }
        char* end = nullptr;
        errno = 0;
        const long long value = std::strtoll(text.c_str(), &end, 0);
        if (errno == ERANGE || end != text.c_str() + text.size()) {
            return std::nullopt;
        }
        return static_cast<std::int64_t>(value);
    }
    case ParserToken::Kind::DictElement:
    case ParserToken::Kind::EnumMember:
    case ParserToken::Kind::VariantMember: {
        const auto& arg = static_cast<const ElementMember&>(node);
        return arg.m_value ? foldIntConstant(*arg.m_value) : std::nullopt;
    }
    case ParserToken::Kind::PositionalArgument:
    case ParserToken::Kind::NamedArgument: {
        const auto& arg = static_cast<const CallArgument&>(node);
        return arg.m_value ? foldIntConstant(*arg.m_value) : std::nullopt;
    }
    case ParserToken::Kind::MathOp: {
        const auto& bin = static_cast<const Binary&>(node);
        const std::optional<std::int64_t> lhs = bin.m_left ? foldIntConstant(*bin.m_left) : std::nullopt;
        const std::optional<std::int64_t> rhs = bin.m_right ? foldIntConstant(*bin.m_right) : std::nullopt;
        if (!lhs || !rhs) {
            return std::nullopt;
        }
        switch (bin.m_op) {
        case BinaryOp::Add:
            return *lhs + *rhs;
        case BinaryOp::Sub:
            return *lhs - *rhs;
        case BinaryOp::Mul:
            return *lhs * *rhs;
        case BinaryOp::Div:
        case BinaryOp::IntDiv:
            return *rhs == 0 ? std::nullopt : std::optional<std::int64_t>(*lhs / *rhs);
        case BinaryOp::Mod:
            return *rhs == 0 ? std::nullopt : std::optional<std::int64_t>(*lhs % *rhs);
        default:
            return std::nullopt;
        }
    }
    default:
        return std::nullopt;
    }
}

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
    const std::string_view names[] = {attr::Const, attr::Reftype, attr::Deleter, attr::Lifetime, attr::Pin};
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
        if (!p || !p->is<TemplateParam>()) {
            continue;
        }
        const auto& binder = static_cast<const TemplateParam&>(*p);
        // Value-параметр (`<N:Int32>`) — НЕ типовой: его имя в скоупе типов не регистрируется
        // (значением он становится отдельным символом в скоупе тела функции).
        if (semantic::valueTemplateParamType(*this, binder).has_value()) {
            continue;
        }
        // Единый путь интернирования параметра: граница `T:Bound` входит в identity параметра,
        // поэтому scope и прочие потребители обязаны получать один TypeId (semantic/template_param.hpp).
        const TypeId paramId = semantic::templateParamTypeId(*this, m_registry, binder, INVALID_TYPE_ID, 0, 0);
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
            } else if (p->is<Parameter>()) {
                // Именованный параметр `sum:Rational` -> Parameter(name, type).
                const auto& pd = static_cast<const Parameter&>(*p);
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
    // `^`-суффикс маркера (`&!^`/`&*^`/`&?^`): const — константность привязки; применяется к
    // РЕЗУЛЬТИРУЮЩЕМУ ссылочному типу (единообразно с позицией переменной `&*^ x := ...`).
    const auto* make = type_node.as<RefMakeExpr>();
    bool isConst = make != nullptr && make->m_sigilConst;
    // `^` может быть выражен атрибутом Const на самом узле маркера (applyConstFromCaret):
    // учитываем ОБА носителя, иначе константность привязки теряется.
    if (const auto* attrNode = type_node.as_attr(); attrNode != nullptr && attrNode->has_attr(m_ctx.attrs(), attr::Const)) {
        isConst = true;
    }
    const auto pointee = resolveTypeRef(*seq.m_body[0]);
    if (!pointee.has_value() || *pointee == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    // Квалификаторы pointee (`^`/`@[const@]` на имени pointee, напр. `&*^Int32`) материализованы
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
    if (isConst) {
        // `^`-суффикс маркера (`&!^`/`&*^`/`&?^`) = const-ПРИВЯЗКА (top-level const ссылки,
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
        // Материализованная identity — достаточный кэш (resolvedState может отсутствовать,
        // если у аннотации нет квалификаторов). Повторный резолв после выхода из скоупа
        // (namespace-контекст уже потерян) обязан вернуть тот же тип, а не переспрашивать имя.
        if (it.resolvedTypeId.isValid()) {
            return it.resolvedTypeId;
        }
        if (it.resolvedState.isValid()) {
            return it.resolvedState.getTypeId();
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
    return applyDeclarationQualifiers(m_ctx, *this, base, node, range, deleterOutsideType, /*nestOnRef=*/true);
}

bool TypeResolution::resolveAnnotationWithDiagnostic(const AstNodeBase& type_node, TypeId& out) const {
    const std::optional<TypeId> resolved = resolveTypeRef(type_node);
    if (!resolved.has_value()) {
        m_ctx.diag().reportError(semantic::ErrorId::SemanticTypeNot, type_node.range(), std::string(requiredText(type_node)));
        m_ctx.diag().reportNote(type_node.range(),
                                "imports are not transitive: add the module that declares the type (for a standard type, e.g. '\\\\stdcpp\\\\string();')");
        out = INVALID_TYPE_ID;
        return false;
    }
    out = *resolved;
    return out != INVALID_TYPE_ID;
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
    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticAmbiguous, node.range(), what, name, modules);
}

void TypeResolution::recordTypeName(const AstNodeBase& node, TypeId type_id) const {
    if (type_id == INVALID_TYPE_ID) {
        return;
    }
    if (!node.is<IdentName>()) {
        return;
    }
    // D4/[fact.single-derivation]: единый вход материализации (`materializeResolvedTypeId`): ровно один раз, иначе ICE.
    materializeResolvedTypeId(*node.as<IdentName>(), type_id);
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

void TypeResolution::aliasTypeKeys(TypeId id, const std::vector<StorageKey>& keys, MapperRange range) const {
    for (std::size_t i = 1; i < keys.size(); ++i) {
        m_registry.names().aliasKey(id, keys[i], range);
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

std::optional<TypeId> TypeResolution::injectedClassNameType(std::string_view name) const {
    if (name.empty() || name.find("::") != std::string_view::npos || !m_namespaces.insideTypeBody()) {
        return std::nullopt;
    }
    const TypeId selfId = m_namespaces.currentTypeBodyId();
    const std::string path = m_namespaces.namespacePath();
    const std::size_t sep = path.rfind("::");
    const std::string_view shortSelf = (sep == std::string::npos) ? std::string_view(path) : std::string_view(path).substr(sep + 2);
    if (selfId != INVALID_TYPE_ID && name == shortSelf) {
        return selfId;
    }
    return std::nullopt;
}

std::optional<TypeId> TypeResolution::lookupTypeName(std::string_view name) const {
    // Injected-class-name (C++): внутри тела типа имя САМОГО типа доступно как тип, даже если
    // конструктор/член с тем же именем занял плоскую привязку (I-006).
    if (const auto selfId = injectedClassNameType(name); selfId.has_value()) {
        return selfId;
    }
    if (const Symbol* s = m_symbols.resolve(name);
        s != nullptr && s->decl != nullptr && isTypeDeclKind(s->decl->kind()) && s->type.getTypeId() != INVALID_TYPE_ID) {
        return s->type.getTypeId();
    }
    return lookupTypeNameInRegistry(name);
}

std::optional<TypeId> TypeResolution::resolveTemplateArgument(const AstNodeBase& arg) const {
    switch (arg.kind()) {
    case ParserToken::Kind::TypeName:
    case ParserToken::Kind::RefMakeExpr:
    case ParserToken::Kind::RefTakeExpr: {
        const std::optional<TypeId> base = resolveTypeRef(arg);
        // Квалификаторы аннотации (`@[reftype(...)@]`, const, policy) материализованы в
        // `IdentType::resolvedState`, а `resolveTypeRef` возвращает базовую identity (для проверок,
        // которым нужен pointee). Типовой АРГУМЕНТ контейнера/шаблона обязан нести ПОЛНЫЙ вид:
        // иначе `Vector<@[reftype("shared")@] A>` терял бы shared у элемента (`std::vector<A>`).
        if (arg.kind() == ParserToken::Kind::TypeName) {
            const auto& it = static_cast<const IdentType&>(arg);
            TypeId id = base.value_or(INVALID_TYPE_ID);
            bool isConstArg = false;
            if (const AstNodeAttr* attrNode = arg.as_attr(); attrNode != nullptr) {
                isConstArg = attrNode->has_attr(m_ctx.attrs(), attr::Const);
            }
            if (it.resolvedState.isValid() && it.resolvedState.getTypeId() != INVALID_TYPE_ID) {
                id = it.resolvedState.getTypeId();
                isConstArg = isConstArg || it.resolvedState.isConst();
            }
            if (id != INVALID_TYPE_ID) {
                // `^`/`@[const@]` без ref-вида на типовом АРГУМЕНТЕ — identity низкоуровневого const
                // (`std::span<const T>`, `std::pair<const K,V>`): qualifier-бит `isConst` в TypeId не
                // входит. Атрибут читается и напрямую с узла (повторный резолв узла может иметь
                // материализованный identity-кэш без `resolvedState`).
                if (isConstArg && !typeRefOf(id).has_value()) {
                    return withLowConst(id);
                }
                return id;
            }
        }
        return base;
    }
    case ParserToken::Kind::Ident: {
        // Голое `T` в типовых аргументах: scope типовых параметров функции/класса, затем реестр.
        const std::string_view name = utils::stripTypeSigil(requiredText(arg));
        // `^`/`@[const@]` на типовом аргументе без ref-вида — identity `const T` (тот же канон,
        // что у `TypeName`-аргумента): применимо и к типовому параметру (`std::pair<:K^,:V>`
        // вложенного шаблона). Без этого `:K^` в Ident-форме терял бы const.
        const auto applyConstArg = [&](TypeId id) -> TypeId {
            if (id == INVALID_TYPE_ID) {
                return id;
            }
            if (const AstNodeAttr* attrNode = arg.as_attr(); attrNode != nullptr && hasDeclarationQualifiers(m_ctx.attrs(), attrNode)) {
                const QualType qualified = applyAnnotationQualifiers(QualType::fromTypeId(id), *attrNode, arg.range(), nullptr);
                if (qualified.isValid() && qualified.getTypeId() != INVALID_TYPE_ID) {
                    if (qualified.isConst() && !typeRefOf(qualified.getTypeId()).has_value()) {
                        return withLowConst(qualified.getTypeId());
                    }
                    return qualified.getTypeId();
                }
            }
            return id;
        };
        if (auto tp = lookupTemplateParam(name)) {
            return applyConstArg(*tp);
        }
        if (const Symbol* s = m_symbols.resolve(name);
            s != nullptr && s->type.getTypeId() != INVALID_TYPE_ID &&
            m_registry.read().store().isTemplateParamType(m_registry.read().store().desugaredTypeId(s->type.getTypeId()))) {
            return applyConstArg(s->type.getTypeId());
        }
        const std::optional<TypeId> resolved = lookupTypeName(name);
        // Аннотация типового аргумента может нести квалификаторы (`@[reftype(...)@]`, const):
        // голое имя `A` в `<...>` — узел `Ident`, поэтому применяем их здесь (как `resolveTypeRef`
        // для `TypeName`); иначе элемент контейнера терял бы ref-вид (`std::vector<A>` вместо
        // `std::vector<std::shared_ptr<A>>`). Тип-аргумент материализуем на узле (`recordTypeName`):
        // кодоген печатает тип из факта, а не резолвит имя (иначе вызов статики шаблона даёт ICE).
        if (resolved.has_value()) {
            const TypeId qualifiedId = applyConstArg(*resolved);
            recordTypeName(arg, qualifiedId);
            return qualifiedId;
        }
        return resolved;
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
        const std::optional<TypeId> resolved = resolveTemplateArgument(*argNode);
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

std::optional<TypeId> TypeResolution::resolveMemberTypeOf(TypeId owner, const IdentType& it) const {
    // Единственный резолв «член-ТИП владельца» (`Owner<...>::A::B::…`). Цепочка имён свёртывается
    // слева-направо: каждый следующий член-тип ищется у типа, полученного на предыдущем шаге (см.
    // memberTypeStep). Владелец базы — инстанс нативного шаблона/записи.
    TypeId current = owner;
    for (const std::string& memberName : it.memberPath()) {
        const TypeId next = memberTypeStep(current, memberName, it.range());
        if (next == INVALID_TYPE_ID) {
            return std::nullopt;
        }
        current = next;
    }
    return current;
}

TypeId TypeResolution::memberTypeStep(TypeId owner, const std::string& memberName, const MapperRange& range) const {
    // Один шаг: объявленный член-тип живёт на дескрипторе владельца (`TypeStore::declaredMemberTypeOf`).
    // Для native-ШАБЛОНА он хранится на абстрактном шаблоне и подставляется по типовым аргументам
    // инстанса (аналог сигнатур методов).
    const TypeStore& store = m_registry.read().store();
    const TypeId canonicalOwner = store.desugaredTypeId(owner);
    TypeId declared = INVALID_TYPE_ID;
    if (store.isNativeTemplateType(canonicalOwner)) {
        declared = store.declaredMemberTypeOf(store.nativeTemplateOwner(canonicalOwner), memberName);
        if (declared != INVALID_TYPE_ID) {
            declared = m_registry.interner().instantiateNativeTemplateMemberType(owner, declared);
        }
    }
    if (declared == INVALID_TYPE_ID) {
        declared = store.declaredMemberTypeOf(canonicalOwner, memberName);
    }
    if (declared == INVALID_TYPE_ID) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownMemberTypeOf, range, std::string(store.nameOf(canonicalOwner)), memberName);
    }
    return declared;
}

std::optional<TypeId> TypeResolution::resolveTypeRefImpl(const AstNodeBase& type_node) const {
    // Inline-набор типов (`:(:A + :B)`) как ТИП: единый вход построения набора (`internTypeSet`).
    // Позиция значения — без структурных веток (`~~`/`<~` выражают границу/интерфейс, не значение).
    if (type_node.kind() == ParserToken::Kind::TypeSet) {
        m_typeSetNodes.insert(&type_node);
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
    // `Function` — зарезервированное имя: без аргументов это ошибка, второй трактовки нет ([fact.owner]).
    if (name == type_category::Function) {
        if (!it.isTemplate()) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticFunctionIsThe, type_node.range());
            return INVALID_TYPE_ID;
        }
        const std::optional<TypeId> fn = resolveFunctionTypeAnnotation(it);
        return fn.has_value() ? std::optional<TypeId>{*fn} : std::nullopt;
    }
    // Встроенные структурные шаблоны: общий шаблонный путь ниже. Строки `std::basic_string<...>` — единственное
    // ИНТЕРПРЕТИРУЕМОЕ исключение (семейство символа + дефолт аллокатора), поэтому имеют отдельную
    // ветку по IDENTITY маркера (не по строковому имени). `:Vector<...>`/`:Array<...>`/`:Optional<...>`/
    // `std::pair<...>` — ОБЩИЙ путь (арность — факт `.src`-декларации, [target.facts-owner]/[naming.generic-vs-concrete]).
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
                    if (const std::optional<TypeId> resolvedArg = resolveTemplateArgument(*a)) {
                        at = *resolvedArg;
                    }
                    if (at == INVALID_TYPE_ID) {
                        // value-аргумент шаблона: целочисленный литерал (`4`) либо целочисленное
                        // константное выражение (`(1+2)`) → узел-значение (compile-time значение,
                        // не тип). Тип параметра известен из объявления шаблона.
                        if (a->kind() == ParserToken::Kind::IntLiteral) {
                            // Канонический десятичный текст: `4`/`0x4`/`0b100` → один TypeId ([fact.identity]).
                            args.push_back(reg.interner().getOrCreateTemplateValueType(canonicalIntegerLiteral(requiredText(*a))));
                            continue;
                        }
                        if (a->is<CallArgument>() || a->is<ElementMember>()) {
                            if (const std::optional<std::int64_t> folded = foldIntConstant(*a)) {
                                // Уже канонический десятичный текст (std::to_string), общий с путь-литералом выше.
                                args.push_back(reg.interner().getOrCreateTemplateValueType(std::to_string(*folded)));
                                continue;
                            }
                            // value-выражение, не сводимое к целочисленной константе.
                            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateValueArgument, a->range());
                            continue;
                        }
                        // Неразрешённый ТИПОВОЙ аргумент - ошибка, а не тихий пропуск.
                        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeArgument, a->range(), requiredText(*a));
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
        // ЕДИНЫЙ вход репорта нарушения типовых аргументов (арность/границы) для record- и native-шаблонов.
        const auto reportTemplateArgViolation = [&](const TemplateArgValidation& check, std::size_t provided) -> bool {
            if (check.kind == TemplateArgValidation::Kind::kArity) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateExpects, it.range(), name, check.expected, provided);
                return true;
            }
            if (check.kind == TemplateArgValidation::Kind::kBound) {
                m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, it.range(), std::format("template '{}'", name),
                                         check.detail);
                return true;
            }
            return false;
        };
        // Пользовательский шаблон-класс (`<T> :Box ::= :Class{...}`): инстанциация record-шаблона.
        if (base.has_value() && reg.read().store().isRecordTemplate(*base)) {
            std::vector<TypeId> args = resolveArgs();
            for (const TypeId a : args) {
                if (reg.read().store().isPackExpansionType(a)) {
                    m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticRecord, it.range(), name);
                    return INVALID_TYPE_ID;
                }
            }
            // Арность и ГРАНИЦЫ типовых параметров (`<T:Bound>`) — ЕДИНЫЙ валидатор `validateTemplateArgs` ([fact.single-derivation]).
            // Pack-аргументы record-шаблона отвергнуты выше → hasPackArg=false.
            // [call.scope-aware-bounds]: границы проверяются в лексической области объявления шаблона (definition-site).
            BoundExtensionScope templateScope(m_ctx.readTypes(), m_symbols, declarationNodeOf(*base));
            const BoundFreeExtensionProvider templateProvider = templateScope.provider();
            const TemplateArgValidation check =
                validateTemplateArgs(reg.read(), reg.read().store().templateParamsOf(*base), {}, args, /*hasPackArg=*/false, &templateProvider);
            if (reportTemplateArgViolation(check, args.size())) {
                return INVALID_TYPE_ID;
            }
            // Контекст инстанциации ([diag.context-stack-owner]/[diag.expansion-provenance]): диагностики внутри (лимит глубины, цикл, подстановка
            // полей) идут с цепочкой Notes «in instantiation of …» + точкой запроса. Стек — у
            // владельца диагностики (`diag`), а не в AST/узле.
            // ДЕКЛАРАТИВНЫЕ УСЛОВИЯ ТЕЛА шаблона ([type-param.bound-single-clause]: `@[comptime@] ok := K <op> :P;`): кандидат —
            // типовой параметр → подставляем аргумент и вычисляем ЕДИНЫМ вычислителем отношений
            // (тело шаблона анализируется ОДИН раз с абстрактным параметром; здесь — пересчёт).
            if (const std::vector<TemplateCondition>& conditions = reg.templateConditionsOf(*base); !conditions.empty()) {
                const std::vector<TypeId>& params = reg.read().store().templateParamsOf(*base);
                const auto substituteArg = [&](TypeId t) -> TypeId {
                    const TypeId d = (t == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.read().store().desugaredTypeId(t);
                    for (std::size_t i = 0; i < params.size() && i < args.size(); ++i) {
                        if (reg.read().store().desugaredTypeId(params[i]) == d) {
                            return args[i];
                        }
                    }
                    return t;
                };
                for (const TemplateCondition& condition : conditions) {
                    TypeRelation relation = TypeRelation::kNominal;
                    switch (condition.relation) {
                    case BoundRelation::kNominal:
                        relation = TypeRelation::kNominal;
                        break;
                    case BoundRelation::kFields:
                        relation = TypeRelation::kFieldsLoose;
                        break;
                    case BoundRelation::kIfaceLoose:
                        relation = TypeRelation::kIfaceLoose;
                        break;
                    case BoundRelation::kIfaceStrict:
                        relation = TypeRelation::kIfaceStrict;
                        break;
                    }
                    const TypeId candSub = getUnqualifiedType(substituteArg(condition.candidate));
                    const TypeId patSub = getUnqualifiedType(substituteArg(condition.pattern));
                    const TypeRelationCheck check = evaluateTypeRelation(reg.read(), candSub, patSub, relation, &templateProvider);
                    if (!check.holds) {
                        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, it.range(),
                                                 std::format("a body condition of template '{}'", name),
                                                 check.mismatchReason.value_or(std::string("the argument does not satisfy the condition")));
                        return INVALID_TYPE_ID;
                    }
                }
            }
            DiagnosticEngine::ContextScope instantiationScope(m_ctx.diag(), it.range(), std::format("in instantiation of template '{}'", name));
            return reg.interner().getOrCreateRecordTemplateInstance(*base, std::move(args));
        }
        // Имя не найдено либо найдено, но не является шаблоном (record-шаблоны обработаны выше).
        if (!base.has_value() || !reg.read().store().isNativeTemplateType(*base)) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTypeIsNot, it.range(), name);
            return INVALID_TYPE_ID;
        }
        const TypeReadModel trend = m_ctx.readTypes();
        std::vector<TypeId> args = resolveArgs();
        // Хвостовые опущенные аргументы заполняются ОБЪЯВЛЕННЫМИ дефолтами внутри
        // `getOrCreateNativeTemplateType` (единая точка в `types`).
        // ЕДИНАЯ валидация арности native-шаблона: арность — ФАКТ объявленных типовых параметров
        // (`nativeTemplateParamsOf`, [fact.owner]), не хардкод имён в компиляторе. Применяется ко ВСЕМ
        // native-шаблонам (Vector/Array/Optional/pair/пользовательские). Строки `:std::basic_string` — ветка выше
        // (семейство+аллокатор); пакетные шаблоны фиксированную арность не объявляют → пропуск;
        // pack-аргумент в позиции — арность не проверяем.
        {
            bool hasPackArg = false;
            for (const TypeId a : args) {
                hasPackArg = hasPackArg || trend.store().isPackExpansionType(a);
            }
            const auto& declaredParams = trend.store().nativeTemplateParamsOf(trend.store().desugaredTypeId(*base));
            const auto& declaredDefaults = trend.store().nativeTemplateDefaultsOf(trend.store().desugaredTypeId(*base));
            // Арность (с учётом дефолтов `<Elem, Alloc = allocator<Elem>>`) и ГРАНИЦЫ — ЕДИНЫЙ валидатор ([fact.single-derivation]).
            // [call.scope-aware-bounds]: definition-site провайдер из области объявления шаблона.
            BoundExtensionScope templateScope(trend, m_symbols, declarationNodeOf(*base));
            const BoundFreeExtensionProvider templateProvider = templateScope.provider();
            const TemplateArgValidation check = validateTemplateArgs(trend, declaredParams, declaredDefaults, args, hasPackArg, &templateProvider);
            if (reportTemplateArgViolation(check, args.size())) {
                return INVALID_TYPE_ID;
            }
        }
        // Общий нативный шаблон (`std::pair`, `Vector`/`Array` через алиас `:std::vector`/`:std::array`):
        // идентичность — ЯЗЫКОВОЙ ключ (абстрактный шаблон `*base` + аргументы), НЕ C++-имя ([target.facts-owner]/§3.C);
        // C++-имя/include — целевые факты абстрактного шаблона (on-use). Унификация `std::vector<T>` ≡
        // `:Vector<T>` идёт через алиас `:std::vector ::- :Vector;` (в `.src`), без спец-ветки по cppTemplate.
        const TypeId instanceType = reg.interner().getOrCreateNativeTemplateType(*base, std::move(args));
        return it.isMemberType() ? resolveMemberTypeOf(instanceType, it) : std::optional<TypeId>{instanceType};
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
        // Квалифицированное имя члена-типа не-шаблонного/алиасного владельца (`std::string::size_type`,
        // `Owner::Type::member`): пробуем префикс-владельца как тип (справа налево) и шаг memberTypeStep.
        std::string_view prefix = name;
        while (true) {
            const std::size_t sep = prefix.rfind("::");
            if (sep == std::string_view::npos || sep == 0 || sep + 2 >= prefix.size()) {
                break;
            }
            const std::string_view ownerText = prefix.substr(0, sep);
            const std::string_view memberText = prefix.substr(sep + 2);
            if (const std::optional<TypeId> owner = lookupTypeName(ownerText); owner.has_value()) {
                const TypeStore& store = m_ctx.readTypes().store();
                const TypeId canonicalOwner = store.desugaredTypeId(*owner);
                TypeId declared = INVALID_TYPE_ID;
                if (store.isNativeTemplateType(canonicalOwner)) {
                    declared = store.declaredMemberTypeOf(store.nativeTemplateOwner(canonicalOwner), memberText);
                }
                if (declared == INVALID_TYPE_ID) {
                    declared = store.declaredMemberTypeOf(canonicalOwner, memberText);
                }
                if (declared != INVALID_TYPE_ID) {
                    return memberTypeStep(*owner, std::string(memberText), it.range());
                }
            }
            prefix = ownerText;
        }
    }
    if (!base.has_value()) {
        return std::nullopt;
    }
    // Абстрактный пользовательский шаблон-класс без аргументов (`:Box` вместо `Box<...>`) - ошибка.
    if (m_ctx.readTypes().store().isRecordTemplate(*base)) {
        m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateRequires, it.range(), name, name);
        return INVALID_TYPE_ID;
    }
    // Голый native-шаблон без аргументов. Различаем ДВА ПОНЯТИЯ (R-конвенция имён, ARCHITECTURE §3.A):
    //   * ОБОБЩЁННЫЙ встроенный тип (`:Vector`/`:Array`/`:Optional`/`:String`, …) — маркер-вид с
    //     автоматическим выводом специализации; как абстрактное тип-имя ВАЛИДЕН (`:Array(a,b)`,
    //     `Vector<Int32>` выводят специализацию сами). Общий предикат — `isBuiltinType` (не список имён).
    //   * КОНКРЕТНЫЙ нативный шаблон (пользовательский `::-`-шаблон, имя с ведущей `T`) — требует
    //     типовых аргументов (`std::pair<K,V>`, `TBigInteger<…>`).
    if (m_ctx.readTypes().store().isNativeTemplateType(*base) && m_ctx.readTypes().store().nativeTemplateArgs(*base).empty()) {
        const TypeId canonBase = m_ctx.readTypes().store().desugaredTypeId(*base);
        if (!m_ctx.readTypes().store().isBuiltinType(canonBase)) {
            m_ctx.diag().reportError(trust::semantic::ErrorId::SemanticTemplateRequires, it.range(), name, name);
            return INVALID_TYPE_ID;
        }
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
    // запятой) → инстанс `:Array<Elem, [dims]>` (абстрактный native-шаблон). Определения N-D (`[3,4]`)
    // работают без кодогенерации (диагностика «не реализовано» при генерации); 1D (`[3]`) — фиксированный
    // (std::array). Размерности кладутся в value-узлы аргументов типа.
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
            if (!p || !p->is<Parameter>()) {
                continue;
            }
            const auto& pd = static_cast<const Parameter&>(*p);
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
    // Устойчивая идентичность — `DeclId` лямбды ([identity.declaration-determinism], назначается до семантики и переживает клон).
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
        // Языковая идентичность (абстрактный шаблон `templateOf`, [target.facts-owner]): совпадение abstract-шаблонов.
        if (reg.read().store().nativeTemplateOwner(target) != reg.read().store().nativeTemplateOwner(calleeType)) {
            return;
        }
        call.resultType = target;
        call.resultState = QualType::fromTypeId(target);
    }
}

const AstNodeBase* TypeResolution::declarationNodeOf(TypeId typeId) const {
    if (typeId == INVALID_TYPE_ID) {
        return nullptr;
    }
    const TypeReadModel trend = m_ctx.readTypes();
    const TypeId raw = getUnqualifiedType(typeId);
    DeclId id = trend.store().typeDeclarationId(raw);
    if (!id.isValid()) {
        id = trend.store().typeDeclarationId(trend.store().desugaredTypeId(raw));
    }
    if (!id.isValid()) {
        return nullptr;
    }
    return m_ctx.declNodes().find(id);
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
