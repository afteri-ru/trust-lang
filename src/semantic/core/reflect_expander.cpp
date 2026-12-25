#include "semantic/core/reflect_expander.hpp"
#include "types/intrinsics.hpp"
#include "location/module_name.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "attrs/attr_pool.hpp"
#include "diag/severity.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/core/reflect/reflect_diag.hpp"
#include "semantic/core/reflect/reflect_member.hpp"
#include "semantic/core/reflect/reflect_value.hpp"
#include "semantic/diag.hpp"
#include "symbols/symbol_table.hpp"
#include "target/runtime_symbols.hpp"
#include "types/call.hpp"
#include "types/names.hpp"
#include "types/reflect.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/visibility.hpp"
#include "utils/strings.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

namespace {

using Kind = ParserToken::Kind;

using reflect_internal::addFieldsOf;
using reflect_internal::attributeOwnerOf;
using reflect_internal::builtinDiagLabel;
using reflect_internal::builtinDiagPrefix;
using reflect_internal::fail;
using reflect_internal::failSilent;
using reflect_internal::isTypeArgument;
using reflect_internal::makeBoolLiteral;
using reflect_internal::makeIntLiteral;
using reflect_internal::makeMetaInfoArray;
using reflect_internal::makeMetaInfoMap;
using reflect_internal::makeStringArray;
using reflect_internal::makeStringLiteral;
using reflect_internal::makeTypeInfoRef;
using reflect_internal::quotedBuiltinName;
using reflect_internal::recordBodyOf;
using reflect_internal::recordNodeOf;
using reflect_internal::requireRecord;
using reflect_internal::requireRecordFields;
using reflect_internal::resolveTypeArgument;

/// Отражаемая СУЩНОСТЬ (тип / объявление / член) — compile-time модель хэндла (аналог `std::meta::info`).
/// Хэндл не существует в рантайме: он строится из хэндл-выражений и потребляется запросом.
struct Entity {
    enum class Kind : std::uint8_t { kType, kDecl, kMember };
    // Род ЧЛЕНА различает константу enum, альтернативу варианта и константу-член варианта:
    // без этого `is_alternative`/`value_of` не могли отличить «не тот род» от «не тот вариант»
    // и молча отвечали на чужом роде (запрещённый тихий fallback, AGENTS §5).
    enum class Member : std::uint8_t { kNone, kField, kMethod, kEnumEnumerator, kVariantAlternative, kVariantConstant };

    Kind kind{Kind::kType};
    Member member{Member::kNone};
    TypeId type{INVALID_TYPE_ID};         ///< Type: сам тип; Decl: тип объявления; Member: тип члена (payload/enum-type/поле)
    TypeId owner{INVALID_TYPE_ID};        ///< Member: тип-владелец (для parent_of_/поиска фактов)
    std::string name;                     ///< имя объявления/члена (Type — пусто)
    DeclId declId{};                      ///< ключ объявления (владелец атрибутов)
    const AstNodeBase* declNode{nullptr}; ///< узел-объявление сущности (тип/decl) — владелец состава (статические члены)
    Visibility access{Visibility::Public};
    std::string value; ///< Member(kEnumEnumerator/kVariantConstant): вычисленное значение
};

/// Идентификатор встроенного рефлектора для call-узла (hэндл-выражения распознаются здесь).
[[nodiscard]] std::optional<reflect::ReflectId> builtinOfCall(const AstNodePtr& node) {
    if (!node || node->kind() != Kind::CallExpr) {
        return std::nullopt;
    }
    const auto& call = static_cast<const CallExpr&>(*node);
    if (!call.m_callee || call.m_callee->kind() != Kind::Ident) {
        return std::nullopt;
    }
    const std::string_view n = requiredText(*call.m_callee);
    if (!op::isSystemName(n)) {
        return std::nullopt;
    }
    return reflect::reflectIdOf(n);
}

[[nodiscard]] AstNodePtr* callArg(const AstNodePtr& node, std::size_t i) {
    const auto& call = static_cast<const CallExpr&>(*node);
    if (!call.m_args.has_value() || i >= call.m_args->size()) {
        return nullptr;
    }
    return const_cast<AstNodePtr*>(&(*call.m_args)[i]);
}

/// Тип-объявление (`:T`) в хэндл-выражении `member_of_(:T, "name")`.
[[nodiscard]] std::optional<TypeId> resolveTypeNameArg(NameResolutionPass& core, const AstNodePtr& typeArg, std::string_view typeText,
                                                       const AstNodeBase** declOut = nullptr) {
    const Symbol* sym = core.resolveSimple(typeArg.get(), std::string(typeText));
    if (sym == nullptr || sym->type.getTypeId() == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    if (declOut != nullptr) {
        *declOut = sym->decl;
    }
    return sym->type.getTypeId();
}

/// Хэндл-выражение `member_of_(:T, "name")` → сущность-член (поле/метод/перечислитель/альтернатива).
[[nodiscard]] bool buildMemberOf(AnalysisContext& actx, NameResolutionPass& core, AstNodePtr& call, Entity& out) {
    AstNodePtr* typeArg = callArg(call, 0);
    AstNodePtr* nameArg = callArg(call, 1);
    if (typeArg == nullptr || nameArg == nullptr) {
        return false;
    }
    if (!isTypeArgument(*typeArg)) {
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: first argument must be a type with the ':' sigil (member_of(:T, \"name\"))");
        return false;
    }
    if ((*nameArg)->kind() != Kind::StrChar) {
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: second argument must be a string literal member name");
        return false;
    }
    const std::string typeText(requiredText(**typeArg));
    const std::string memberName(requiredText(**nameArg));
    const std::optional<TypeId> tid = resolveTypeNameArg(core, *typeArg, typeText);
    if (!tid.has_value()) {
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: cannot resolve type '" + typeText + "'");
        return false;
    }
    const TypeStore& st = actx.registry().read().store();
    const TypeId canonical = st.desugaredTypeId(*tid);
    if (st.isRecordType(canonical)) {
        if (const std::optional<TypeStore::FieldAccessInfo> field = st.findFieldAccess(canonical, memberName)) {
            out.kind = Entity::Kind::kMember;
            out.member = Entity::Member::kField;
            out.owner = canonical;
            out.type = field->type.getTypeId();
            out.name = memberName;
            out.declId = field->declId;
            out.access = field->access;
            return true;
        }
        bool hasMethod = false;
        if (const std::map<MethodKey, MethodInfo>* methods = st.methodsOf(canonical)) {
            for (const auto& entry : *methods) {
                if (entry.first.name == memberName) {
                    hasMethod = true;
                    break;
                }
            }
        }
        if (hasMethod) {
            out.kind = Entity::Kind::kMember;
            out.member = Entity::Member::kMethod;
            out.owner = canonical;
            out.type = canonical;
            out.name = memberName;
            return true;
        }
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: no member '" + memberName + "' in record '" + typeText + "'");
        return false;
    }
    if (const EnumTypeData* en = st.getTypeDataAs<EnumTypeData>(canonical)) {
        const EnumMemberData* member = en->findMember(memberName);
        if (member == nullptr) {
            (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: no enumerator '" + memberName + "' in enum '" + typeText + "'");
            return false;
        }
        out.kind = Entity::Kind::kMember;
        out.member = Entity::Member::kEnumEnumerator;
        out.owner = canonical;
        out.type = en->valueType;
        out.name = memberName;
        out.value = member->value;
        return true;
    }
    if (const VariantTypeData* variant = st.getTypeDataAs<VariantTypeData>(canonical)) {
        const VariantMemberData* member = variant->findMember(memberName);
        if (member == nullptr) {
            (void)fail(actx, call, semantic::DiagId::ReflectArg, "member_of: no member '" + memberName + "' in variant '" + typeText + "'");
            return false;
        }
        out.kind = Entity::Kind::kMember;
        out.member = member->alternative ? Entity::Member::kVariantAlternative : Entity::Member::kVariantConstant;
        out.owner = canonical;
        out.type = member->type;
        out.name = memberName;
        out.value = member->value;
        return true;
    }
    (void)fail(actx, call, semantic::DiagId::ReflectUnsupported, "member_of: '" + typeText + "' is not a record, enum or variant type");
    return false;
}

/// Хэндл-выражение `decl_of_(name)` → сущность-объявление (переменная/функция/тип).
[[nodiscard]] bool buildDeclOf(AnalysisContext& actx, NameResolutionPass& core, AstNodePtr& call, Entity& out) {
    AstNodePtr* nameArg = callArg(call, 0);
    if (nameArg == nullptr || (*nameArg)->is<CallArgument>()) {
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "decl_of: expects a declaration name (variable/function/type)");
        return false;
    }
    const std::string name(requiredText(**nameArg));
    Symbol* sym = core.resolveSimple(nameArg->get(), name);
    if (sym == nullptr) {
        (void)fail(actx, call, semantic::DiagId::ReflectArg, "decl_of: '" + name + "' is not declared");
        return false;
    }
    out.kind = Entity::Kind::kDecl;
    out.name = name;
    out.type = sym->type.getTypeId();
    out.declNode = sym->decl;
    if (sym->decl != nullptr) {
        out.declId = declarationIdOf(*sym->decl);
    }
    return true;
}

/// Отражаемая сущность из аргумента-запроса: хэндл (`type_of_`/`decl_of_`/`member_of_`), тип (`:T`)
/// либо значение (его статический тип). false — ошибка (диагностика выдана, узел заменён).
[[nodiscard]] bool resolveEntity(AnalysisContext& actx, NameResolutionPass& core, AstNodePtr& arg, AstNodePtr& call, Entity& out) {
    if (const std::optional<reflect::ReflectId> id = builtinOfCall(arg)) {
        switch (*id) {
        case reflect::ReflectId::MemberOf:
            return buildMemberOf(actx, core, arg, out);
        case reflect::ReflectId::DeclOf:
            return buildDeclOf(actx, core, arg, out);
        case reflect::ReflectId::TypeOf: {
            AstNodePtr* inner = callArg(arg, 0);
            if (inner == nullptr) {
                return false;
            }
            Entity subject;
            if (!resolveEntity(actx, core, *inner, arg, subject)) {
                return false;
            }
            out = Entity{};
            out.kind = Entity::Kind::kType;
            out.type = subject.type;
            out.declNode = subject.declNode;
            return true;
        }
        default:
            break;
        }
    }
    if (isTypeArgument(arg)) {
        out = Entity{};
        out.kind = Entity::Kind::kType;
        // Символ объявления (достижим абстрактный шаблон) — приоритетно; иначе обычный резолв имени типа.
        const AstNodeBase* declNode = nullptr;
        if (const std::optional<TypeId> symType = resolveTypeNameArg(core, arg, requiredText(*arg), &declNode)) {
            out.type = *symType;
            out.declNode = declNode; // объявление типа — владелец состава (статические члены)
            return true;
        }
        const std::optional<TypeId> resolved = resolveTypeArgument(actx, arg);
        if (!resolved.has_value()) {
            return false;
        }
        out.type = *resolved;
        return true;
    }
    core.analyzeNode(arg);
    const TypeId valueType = actx.facts().exprType(*arg);
    if (valueType == INVALID_TYPE_ID) {
        return false;
    }
    out = Entity{};
    out.kind = Entity::Kind::kType;
    out.type = valueType;
    return true;
}
} // namespace

ReflectExpandResult expandReflectCall(AnalysisContext& actx, NameResolutionPass& core, AstNodePtr& node) {
    if (!node || node->kind() != Kind::CallExpr) {
        return ReflectExpandResult::kNotReflect;
    }
    auto& call = static_cast<CallExpr&>(*node);
    if (!call.m_callee || call.m_callee->kind() != Kind::Ident) {
        return ReflectExpandResult::kNotReflect;
    }
    const std::string_view name = requiredText(*call.m_callee);
    std::optional<reflect::ReflectId> builtin;
    if (op::isSystemName(name)) {
        builtin = reflect::reflectIdOf(name);
    }
    if (!builtin.has_value()) {
        // Закрытое пространство `_..._`: системное имя, не являющееся ни оператором, ни
        // рефлектором, ни рантайм-символом, — ошибка (не «undefined name», чтобы подсказать
        // ближайшее имя реестра). Рантайм-символы (`_print_`/`_abort_`) — обычные вызовы.
        if (op::isSystemName(name) && name != moduleEntrySuffix() && !op::isOperatorFunctionName(name) && !builtinCallableByName(name).has_value()) {
            const std::string_view hint = reflect::closestReflectName(name);
            if (!hint.empty()) {
                actx.ctx().diag().report(Severity::Error, call.range(), semantic::DiagId::ReflectUnknown,
                                         "unknown compiler builtin '{}'; the _..._ name space is reserved (did you mean '{}'?)", name, hint);
            } else {
                actx.ctx().diag().report(Severity::Error, call.range(), semantic::DiagId::ReflectUnknown,
                                         "unknown compiler builtin '{}'; the _..._ name space is reserved for compiler builtins", name);
            }
            return failSilent(node);
        }
        return ReflectExpandResult::kNotReflect;
    }

    const reflect::ReflectArgKind argKind = reflect::reflectArgKind(*builtin);
    std::vector<AstNodePtr>* args = call.m_args.has_value() ? &*call.m_args : nullptr;
    const std::size_t argc = args != nullptr ? args->size() : 0;
    const std::size_t expected = reflect::reflectArity(argKind);
    if (argc != expected) {
        return fail(actx, node, semantic::DiagId::ReflectArg,
                    builtinDiagPrefix(*builtin) + "expects " + std::to_string(expected) + " argument(s), got " + std::to_string(argc));
    }

    // Хэндл-выражения (`member_of_`/`decl_of_`) действительны ТОЛЬКО как аргумент запроса.
    if (*builtin == reflect::ReflectId::MemberOf || *builtin == reflect::ReflectId::DeclOf) {
        return fail(actx, node, semantic::DiagId::ReflectArg,
                    quotedBuiltinName(*builtin) + " is a reflection handle and is valid only as an argument to a reflection query");
    }

    // Литерал системного имени оператора — единственный рефлектор без сущности.
    if (argKind == reflect::ReflectArgKind::kOperatorSymbol) {
        AstNodePtr& arg = (*args)[0];
        if (!arg || arg->kind() != Kind::SystemName) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "requires an operator symbol literal (e.g. " + std::string(reflect::reflectName(*builtin)) + "(`==`))");
        }
        const std::string_view symbol = requiredText(*arg);
        const std::string_view dunder = op::functionNameOfSymbol(symbol);
        if (dunder.empty()) {
            return fail(actx, node, semantic::DiagId::ReflectArg, builtinDiagLabel(*builtin) + ": unknown operator symbol '" + std::string(symbol) + "'");
        }
        node = makeStringLiteral(std::string(dunder));
        return ReflectExpandResult::kReplaced;
    }

    for (std::size_t i = 0; i < expected; ++i) {
        AstNodePtr& arg = (*args)[i];
        if (!arg || arg->is<CallArgument>()) {
            return fail(actx, node, semantic::DiagId::ReflectArg, builtinDiagPrefix(*builtin) + "does not accept named arguments");
        }
    }
    std::string attrName;
    if (argKind == reflect::ReflectArgKind::kEntityAndString) {
        AstNodePtr& attrArg = (*args)[1];
        if (attrArg->kind() != Kind::StrChar) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "requires a string literal attribute name as its second argument");
        }
        attrName = std::string(requiredText(*attrArg));
    }
    Entity entity;
    if (!resolveEntity(actx, core, (*args)[0], node, entity)) {
        (void)failSilent(node);
        return ReflectExpandResult::kFailed;
    }

    const TypeReadModel& read = actx.registry().read();
    const TypeStore& store = read.store();
    const AttrPool& pool = actx.ctx().attrs();

    switch (*builtin) {
    case reflect::ReflectId::NameOf: {
        node = makeStringLiteral(entity.kind == Entity::Kind::kType ? std::string(read.printer().typeNameOf(entity.type)) : entity.name);
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::TypeOf: {
        if (entity.type == INVALID_TYPE_ID) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported, builtinDiagPrefix(*builtin) + "the entity has no reflectable type");
        }
        node = makeTypeInfoRef(entity.type, read.printer().typeNameOf(entity.type));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Annotations:
    case reflect::ReflectId::Annotation:
    case reflect::ReflectId::HasAnnotation: {
        const bool isDecl = entity.kind == Entity::Kind::kDecl;
        const bool isField = entity.kind == Entity::Kind::kMember && entity.member == Entity::Member::kField;
        if (!isDecl && !isField) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " is available only for a declaration or a record field");
        }
        const AstNodeBase* declNode = actx.ctx().declNodes().find(entity.declId);
        const AstNodeAttr* attrs = declNode != nullptr ? (isDecl ? attributeOwnerOf(*declNode) : declNode->as_attr()) : nullptr;
        if (isDecl && attrs == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "cannot reflect attributes: the declaration carries no attribute storage");
        }
        if (*builtin == reflect::ReflectId::Annotations) {
            std::vector<std::string> names;
            if (attrs != nullptr) {
                names.reserve(attrs->attrs().size());
                for (const AttrId id : attrs->attrs()) {
                    names.emplace_back(pool.get_name(id));
                }
            }
            node = makeStringArray(std::move(names));
            return ReflectExpandResult::kReplaced;
        }
        const std::optional<AttrId> id = pool.lookup(attrName);
        const bool hasAttr = attrs != nullptr && id.has_value() && attrs->has_attr(*id);
        if (*builtin == reflect::ReflectId::HasAnnotation) {
            node = makeBoolLiteral(hasAttr);
            return ReflectExpandResult::kReplaced;
        }
        // ReflectId::Annotation
        if (!hasAttr) {
            return fail(actx, node, semantic::DiagId::ReflectArg, "the entity has no attribute '" + attrName + "' (reflection does not substitute a default)");
        }
        std::vector<std::string> values;
        if (const std::vector<std::string>* attrArgs = attrs->attr_args(*id)) {
            values = *attrArgs;
        }
        node = makeStringArray(std::move(values));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::AccessOf: {
        if (entity.kind != Entity::Kind::kMember || entity.member != Entity::Member::kField) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " is available only for a record field (member_of(:Record, \"field\"))");
        }
        node = makeStringLiteral(std::string(visibilityKeyword(entity.access)));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsAlternative: {
        if (entity.kind != Entity::Kind::kMember ||
            (entity.member != Entity::Member::kVariantAlternative && entity.member != Entity::Member::kVariantConstant)) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported, quotedBuiltinName(*builtin) + " applies only to a variant member");
        }
        node = makeBoolLiteral(entity.member == Entity::Member::kVariantAlternative);
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::ValueOf: {
        if (entity.kind != Entity::Kind::kMember || (entity.member != Entity::Member::kEnumEnumerator && entity.member != Entity::Member::kVariantConstant)) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to an enum member or a variant constant member");
        }
        AstNodePtr literal = makeIntLiteral(entity.value);
        // Перечислитель enum: значение остаётся числовым (Int64), но кодоген печатает его
        // символьно — `<Enum>::<MEMBER>.value` (владелец происхождения — здесь).
        if (entity.member == Entity::Member::kEnumEnumerator) {
            auto& lit = static_cast<Literal&>(*literal);
            lit.enumValueOrigin = entity.owner;
            lit.enumValueOriginMember = entity.name;
        }
        node = std::move(literal);
        return ReflectExpandResult::kReplaced;
    }

    case reflect::ReflectId::Structure: {
        const TypeId canonical = store.desugaredTypeId(entity.type);
        std::string out = read.printer().typeNameOf(entity.type);
        if (store.isRecordType(canonical)) {
            const std::vector<TupleElementData>* fields = store.fieldsOf(canonical);
            EXPECT(fields != nullptr && "reflect structure: record form must be materialized");
            out += "{";
            for (std::size_t i = 0; i < fields->size(); ++i) {
                const TupleElementData& field = (*fields)[i];
                EXPECT(field.type.isValid() && "reflect structure: a declared record field must have a resolved type");
                out += (i == 0 ? "" : ", ");
                out += field.name;
                out += ": ";
                out += read.printer().typeNameOf(field.type.getTypeId());
            }
            out += "}";
        } else if (const VariantTypeData* variant = store.getTypeDataAs<VariantTypeData>(canonical)) {
            out += "{";
            for (std::size_t i = 0; i < variant->members.size(); ++i) {
                const VariantMemberData& member = variant->members[i];
                out += (i == 0 ? "" : ", ");
                out += member.name;
                if (member.alternative && member.type != INVALID_TYPE_ID) {
                    out += ": ";
                    out += read.printer().typeNameOf(member.type);
                }
            }
            out += "}";
        } else if (store.getTypeDataAs<EnumTypeData>(canonical) != nullptr) {
            const std::vector<std::string> members = store.sumMemberNamesOf(canonical);
            out += "{";
            for (std::size_t i = 0; i < members.size(); ++i) {
                out += (i == 0 ? "" : ", ");
                out += members[i];
            }
            out += "}";
        }
        node = makeStringLiteral(std::move(out));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsRecord: {
        node = makeBoolLiteral(store.isRecordType(store.desugaredTypeId(entity.type)));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsEnum: {
        node = makeBoolLiteral(store.getTypeDataAs<EnumTypeData>(store.desugaredTypeId(entity.type)) != nullptr);
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsVariant: {
        node = makeBoolLiteral(store.getTypeDataAs<VariantTypeData>(store.desugaredTypeId(entity.type)) != nullptr);
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsTemplate: {
        node = makeBoolLiteral(!store.templateParamsOf(store.desugaredTypeId(entity.type)).empty());
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::DataMembers: {
        const std::vector<TupleElementData>* fields = requireRecordFields(actx, node, *builtin, entity.type, read);
        if (fields == nullptr) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::tuple<std::string, TypeId, std::string>> entries;
        entries.reserve(fields->size());
        for (const TupleElementData& field : *fields) {
            EXPECT(field.type.isValid() && "reflect data_members_of: a declared record field must have a resolved type");
            entries.emplace_back(field.name, field.type.getTypeId(), read.printer().typeNameOf(field.type.getTypeId()));
        }
        node = makeMetaInfoMap(std::move(entries));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::DataMemberNames: {
        const std::vector<TupleElementData>* fields = requireRecordFields(actx, node, *builtin, entity.type, read);
        if (fields == nullptr) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::string> names;
        names.reserve(fields->size());
        for (const TupleElementData& field : *fields) {
            names.push_back(field.name);
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::AllDataMembers: {
        if (requireRecordFields(actx, node, *builtin, entity.type, read) == nullptr) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::tuple<std::string, TypeId, std::string>> entries;
        std::vector<std::string> seenNames;
        std::vector<TypeId> visited;
        addFieldsOf(read, entity.type, entries, seenNames, visited);
        node = makeMetaInfoMap(std::move(entries));
        return ReflectExpandResult::kReplaced;
    }

    case reflect::ReflectId::Methods: {
        if (!requireRecord(actx, node, *builtin, entity.type, read)) {
            return ReflectExpandResult::kFailed;
        }
        const std::map<MethodKey, MethodInfo>* methods = store.methodsOf(entity.type);
        if (methods == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        "record method table of '" + read.printer().typeNameOf(entity.type) + "' is not materialized");
        }
        std::vector<std::string> names;
        names.reserve(methods->size());
        for (const auto& entry : *methods) {
            names.push_back(entry.first.name);
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Enumerators: {
        const TypeId canonical = store.desugaredTypeId(entity.type);
        if (store.getTypeDataAs<EnumTypeData>(canonical) == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to an enum type, got '" + read.printer().typeNameOf(entity.type) + "'");
        }
        node = makeStringArray(store.sumMemberNamesOf(canonical));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Alternatives: {
        const TypeId canonical = store.desugaredTypeId(entity.type);
        if (store.getTypeDataAs<VariantTypeData>(canonical) == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a variant type, got '" + read.printer().typeNameOf(entity.type) + "'");
        }
        node = makeStringArray(store.sumMemberNamesOf(canonical, /*alternativesOnly=*/true));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Bases: {
        if (!requireRecord(actx, node, *builtin, entity.type, read)) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::pair<TypeId, std::string>> types;
        for (const BaseClass& base : store.basesOf(entity.type)) {
            types.emplace_back(base.type, read.printer().typeNameOf(base.type));
        }
        node = makeMetaInfoArray(std::move(types));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::TemplateParams: {
        std::vector<std::string> names;
        for (const TypeId param : store.templateParamsOf(store.desugaredTypeId(entity.type))) {
            names.emplace_back(store.templateParamName(param));
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsField:
        node = makeBoolLiteral(entity.kind == Entity::Kind::kMember && entity.member == Entity::Member::kField);
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::IsMethod:
        node = makeBoolLiteral(entity.kind == Entity::Kind::kMember && entity.member == Entity::Member::kMethod);
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::IsEnumerator:
        node = makeBoolLiteral(entity.kind == Entity::Kind::kMember && entity.member == Entity::Member::kEnumEnumerator);
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::IsConstantMember:
        node = makeBoolLiteral(entity.kind == Entity::Kind::kMember && entity.member == Entity::Member::kVariantConstant);
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::IsScopedEnum: {
        const EnumTypeData* en = store.getTypeDataAs<EnumTypeData>(store.desugaredTypeId(entity.type));
        node = makeBoolLiteral(en != nullptr && enumRepresentationOf(*en, read) == EnumRepresentation::Wrapped);
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::IsCompleteType:
        node = makeBoolLiteral(store.isCompleteType(store.desugaredTypeId(entity.type)));
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::ParentOf:
        if (entity.kind != Entity::Kind::kMember) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a member (type/declaration entities have no owning type)");
        }
        node = makeTypeInfoRef(entity.owner, read.printer().typeNameOf(entity.owner));
        return ReflectExpandResult::kReplaced;
    case reflect::ReflectId::ReturnTypeOf: {
        const FunctionTypeData* fn = store.getTypeDataAs<FunctionTypeData>(store.desugaredTypeId(entity.type));
        if (fn == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a function declaration (the entity is not a function)");
        }
        node = makeTypeInfoRef(fn->returnType, read.printer().typeNameOf(fn->returnType));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::ParametersOf: {
        const FunctionTypeData* fn = store.getTypeDataAs<FunctionTypeData>(store.desugaredTypeId(entity.type));
        if (fn == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a function declaration (the entity is not a function)");
        }
        std::vector<std::pair<TypeId, std::string>> types;
        types.reserve(fn->paramTypes.size());
        for (const TypeId param : fn->paramTypes) {
            types.emplace_back(param, read.printer().typeNameOf(param));
        }
        node = makeMetaInfoArray(std::move(types));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::StaticDataMembers: {
        // Единый view состава ОБЪЯВЛЕНИЯ record (аналог Clang `CXXRecordDecl::decls()`): статические
        // данные-члены читаются из узла-владельца; признак «статический» — ЕДИНЫЙ utils::isStaticName.
        const AstNodeBase* record = entity.declNode != nullptr ? recordNodeOf(*entity.declNode) : nullptr;
        if (record == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported, quotedBuiltinName(*builtin) + " applies only to a record (struct/class) declaration");
        }
        std::vector<std::tuple<std::string, TypeId, std::string>> entries;
        if (const std::vector<AstNodePtr>* body = recordBodyOf(*record)) {
            for (const AstNodePtr& member : *body) {
                if (!member || member->kind() != Kind::VarDecl) {
                    continue;
                }
                const auto& var = static_cast<const VarDecl&>(*member);
                if (!utils::isStaticName(var.text()) || !var.inferredType.isValid()) {
                    continue; // не статический член либо тип не материализован (диагностику выдал анализатор)
                }
                const TypeId memberType = var.inferredType.getTypeId();
                entries.emplace_back(std::string(utils::shortNameOf(utils::bareName(var.text()))), memberType, read.printer().typeNameOf(memberType));
            }
        }
        node = makeMetaInfoMap(std::move(entries));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::FuncName:
        // Литерал системного имени оператора разрешается в фазе аргументов (дундер по реестру операторов).
        FAULT("operator_name_of must be expanded in the symbol phase");
    case reflect::ReflectId::MemberOf:
    case reflect::ReflectId::DeclOf:
        // Хэндл-выражения обрабатываются как аргумент запроса; в самостоятельной позиции — ошибка выше.
        FAULT("reflection handle must be an argument to a reflection query");
    case reflect::ReflectId::Count:
        FAULT("ReflectId::Count is a sentinel value, not a compiler builtin");
    }
    FAULT("unhandled compiler builtin '{}'", name);
}

} // namespace trust
