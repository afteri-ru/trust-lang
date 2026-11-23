#include "semantic/core/reflect_expander.hpp"
#include "location/module_name.hpp"

#include "ast/ast_nodes.hpp"
#include "attrs/attr_pool.hpp"
#include "diag/diag.hpp"
#include "diag/severity.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/diag.hpp"
#include "symbols/symbol_table.hpp"
#include "target/runtime_symbols.hpp"
#include "types/call.hpp"
#include "types/names.hpp"
#include "types/reflect.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {

namespace {

using Kind = ParserToken::Kind;

[[nodiscard]] AstNodePtr makeStringLiteral(std::string value) {
    return std::make_shared<Literal>(Kind::StrChar, std::move(value));
}

/// `:Array<StrChar>` — литерал массива строк (элементы-ArgNode без имени).
/// Элементный тип задаётся аннотацией `]:StrChar`: пустой список не должен вырождаться в
/// `Array<Any>` (иначе `__attribute__` без аргументов терял бы тип элемента).
[[nodiscard]] AstNodePtr makeStringArray(std::vector<std::string> values) {
    auto array = std::make_shared<DictLiteralNode>(Kind::ArrayInit);
    array->m_type = std::make_shared<IdentType>(type::StrChar);
    array->m_body.reserve(values.size());
    for (std::string& value : values) {
        array->m_body.push_back(std::make_shared<ArgNode>(std::string{}, nullptr, makeStringLiteral(std::move(value)), nullptr));
    }
    return array;
}

/// `:Dict<StrChar, StrChar>`; порядок записей — порядок записи.
[[nodiscard]] AstNodePtr makeStringMap(std::vector<std::pair<std::string, std::string>> entries) {
    auto dict = std::make_shared<DictLiteralNode>(Kind::DictLiteral);
    dict->m_body.reserve(entries.size());
    for (auto& [key, value] : entries) {
        dict->m_body.push_back(std::make_shared<ArgNode>(std::move(key), nullptr, makeStringLiteral(std::move(value)), nullptr));
    }
    return dict;
}

/// Ошибка контракта рефлектора: диагностика + ErrorExpr (каскад «undefined name» не выдаётся).
[[nodiscard]] ReflectExpandResult fail(AnalysisContext& actx, AstNodePtr& node, semantic::DiagId id, std::string message) {
    const MapperRange range = node ? node->range() : MapperRange{};
    actx.ctx().diag().report(Severity::Error, range, id, "{}", message);
    node = std::make_shared<ErrorExpr>(std::move(node));
    return ReflectExpandResult::kFailed;
}

/// Значение уже выдало диагностику при типизации: заменяем узел без второй диагностики.
[[nodiscard]] ReflectExpandResult failSilent(AstNodePtr& node) {
    node = std::make_shared<ErrorExpr>(std::move(node));
    return ReflectExpandResult::kFailed;
}

/// ЕДИНАЯ точка метки рефлектора в диагностике: `compiler builtin '<имя>'` (без хвостового пробела).
[[nodiscard]] std::string builtinDiagLabel(reflect::ReflectId id) {
    return "compiler builtin '" + std::string(reflect::reflectName(id)) + "'";
}

/// Префикс диагностики рефлектора с хвостовым пробелом: `compiler builtin '<имя>' <деталь>`.
[[nodiscard]] std::string builtinDiagPrefix(reflect::ReflectId id) {
    return builtinDiagLabel(id) + " ";
}

/// Имя рефлектора в кавычках: `'<имя>'` — единая запись в текстах диагностик.
[[nodiscard]] std::string quotedBuiltinName(reflect::ReflectId id) {
    return "'" + std::string(reflect::reflectName(id)) + "'";
}

[[nodiscard]] bool isTypeArgument(const AstNodePtr& arg) noexcept {
    return arg && arg->kind() == Kind::TypeName;
}

/// Типовой аргумент (`:T`) резолвится штатным путём типов (не как значение/конструктор).
[[nodiscard]] std::optional<TypeId> resolveTypeArgument(AnalysisContext& actx, const AstNodePtr& arg) {
    if (!isTypeArgument(arg)) {
        return std::nullopt;
    }
    return actx.types().resolveTypeRef(*arg);
}

/// Логический литерал `1:Bool`/`0:Bool` — каноническая запись Bool в языке (см. annotatedLiteralType).
[[nodiscard]] AstNodePtr makeBoolLiteral(bool value) {
    auto literal = std::make_shared<Literal>(Kind::IntLiteral, value ? "1" : "0");
    literal->typeAnnotation = std::make_shared<IdentType>(type::Bool);
    return literal;
}

/// Record-узел объявления типа: StructDecl/ClassDecl — сам узел; TypeDecl (`::=`) — его правая часть.
/// ЕДИНЫЙ навигатор «тип → record-узел»: им пользуются и атрибуты объявления, и поля record.
[[nodiscard]] const AstNodeBase* recordNodeOf(const AstNodeBase& node) noexcept {
    if (node.kind() == Kind::TypeDecl) {
        const auto& typeDecl = static_cast<const Binary&>(node);
        if (typeDecl.m_right && (typeDecl.m_right->kind() == Kind::StructDecl || typeDecl.m_right->kind() == Kind::ClassDecl)) {
            return typeDecl.m_right.get();
        }
        return nullptr;
    }
    if (node.kind() == Kind::StructDecl || node.kind() == Kind::ClassDecl) {
        return &node;
    }
    return nullptr;
}

/// Узел-владелец АТРИБУТОВ объявления. Для record/class-типа атрибуты владеет дочерний
/// RecordDecl/ClassDecl (обёртка TypeDecl их не несёт) — читаем владельца, а не обёртку
/// (одна проекция, без второго хранилища).
[[nodiscard]] const AstNodeAttr* attributeOwnerOf(const AstNodeBase& node) {
    const AstNodeAttr* own = node.as_attr();
    if (own == nullptr) {
        return nullptr;
    }
    const AstNodeBase* record = recordNodeOf(node);
    if (record != nullptr && record != &node) {
        if (const AstNodeAttr* inner = record->as_attr(); inner != nullptr && !inner->attrs().empty()) {
            return inner;
        }
    }
    return own;
}

/// Набор (имя атрибута, аргументы) как множество — для сравнения атрибутов перегрузок.
[[nodiscard]] std::vector<std::pair<std::string, std::vector<std::string>>> attributeKeys(const AttrPool& pool, const AstNodeAttr& attrsNode) {
    std::vector<std::pair<std::string, std::vector<std::string>>> keys;
    for (const AttrId id : attrsNode.attrs()) {
        const std::vector<std::string>* args = attrsNode.attr_args(id);
        keys.emplace_back(std::string(pool.get_name(id)), args != nullptr ? *args : std::vector<std::string>{});
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

/// Record-объявление типа по символу объявления. nullptr — тип не record-объявление.
[[nodiscard]] const RecordDecl* recordDeclOfSymbol(const Symbol* sym) {
    if (sym == nullptr || sym->decl == nullptr) {
        return nullptr;
    }
    return static_cast<const RecordDecl*>(recordNodeOf(*sym->decl));
}

/// Владелец атрибутов поля record по имени: узел `VarDecl`-члена тела (единственный владелец
/// атрибутов поля — AST-объявление члена, реестр формы их не хранит). nullptr — поля нет.
[[nodiscard]] const AstNodeAttr* fieldAttrsOf(const RecordDecl& rec, std::string_view fieldName) {
    const std::vector<AstNodePtr>* body = rec.body();
    if (body == nullptr) {
        return nullptr;
    }
    for (const AstNodePtr& member : *body) {
        if (member && member->is<VarDecl>() && requiredText(*member) == fieldName) {
            return member->as_attr();
        }
    }
    return nullptr;
}

[[nodiscard]] bool requireRecord(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type, const TypeReadModel& read) {
    if (read.store().isRecordType(type)) {
        return true;
    }
    (void)fail(actx, node, semantic::DiagId::ReflectUnsupported,
               quotedBuiltinName(builtin) + " applies only to a record (struct/class) type, got '" + read.printer().typeNameOf(type) + "'");
    return false;
}

/// nullptr — форма не материализована (forward declaration): это ошибка, не пустой список.
[[nodiscard]] const std::vector<TupleElementData>* requireRecordFields(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type,
                                                                       const TypeReadModel& read) {
    if (!requireRecord(actx, node, builtin, type, read)) {
        return nullptr;
    }
    const std::vector<TupleElementData>* fields = read.store().fieldsOf(type);
    if (fields == nullptr) {
        (void)fail(actx, node, semantic::DiagId::ReflectUnsupported,
                   "record shape of '" + read.printer().typeNameOf(type) + "' is not materialized (forward declaration?)");
    }
    return fields;
}

/// Поля типа, затем прямые базы, затем их базы (DFS); дубликаты имён — первое вхождение.
/// `visited` защищает от зависания на цикле наследования (цикл отвергается семантикой).
void addFieldsOf(const TypeReadModel& read, TypeId type, std::vector<std::pair<std::string, std::string>>& entries, std::unordered_set<std::string>& seenNames,
                 std::unordered_set<TypeId>& visited) {
    const TypeId canonical = read.store().desugaredTypeId(type);
    if (!visited.insert(canonical).second) {
        return;
    }
    if (const std::vector<TupleElementData>* fields = read.store().fieldsOf(canonical)) {
        for (const TupleElementData& field : *fields) {
            EXPECT(field.type.isValid() && "reflect all-fields: a declared record field must have a resolved type");
            if (seenNames.insert(field.name).second) {
                entries.emplace_back(field.name, read.printer().typeNameOf(field.type.getTypeId()));
            }
        }
    }
    for (const BaseClass& base : read.store().basesOf(canonical)) {
        addFieldsOf(read, base.type, entries, seenNames, visited);
    }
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
    // Обычный call-путь распознаёт рефлекторы ТОЛЬКО в reserved-пространстве `_..._`.
    // Поверхностное имя (`fields`) приходит сюда уже канонизированным конвертером SYSTEM_NAME;
    // голый пользовательский `fields(...)` рефлектором не считается и затеняется штатно.
    std::optional<reflect::ReflectId> builtin;
    if (op::isSystemName(name)) {
        builtin = reflect::reflectIdOf(name);
    }
    if (!builtin.has_value()) {
        // Закрытое пространство `_..._`: системное имя, не являющееся ни оператором, ни
        // рефлектором, ни рантайм-символом, — ошибка (не «undefined name», чтобы подсказать
        // ближайшее имя реестра). Рантайм-символы (`_print_`/`_abort_`) — обычные вызовы.
        if (op::isSystemName(name) && name != moduleEntrySuffix() && !op::isOperatorFunctionName(name) && !findRuntimeSymbolBySourceName(name).has_value()) {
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

    const AttrPool& pool = actx.ctx().attrs();

    // Поле-адресованные рефлекторы атрибутов: `(:T, "поле"[, "атрибут"])`. Атрибуты поля — у
    // AST-объявления члена (`VarDecl` тела record); реестр формы их не хранит (единственный владелец).
    if (argKind == reflect::ReflectArgKind::kTypeAndField || argKind == reflect::ReflectArgKind::kTypeFieldAttr) {
        AstNodePtr& typeArg = (*args)[0];
        if (!isTypeArgument(typeArg)) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "requires a type argument with the ':' sigil (e.g. " + std::string(reflect::reflectName(*builtin)) +
                            "(:Type, \"field\"))");
        }
        AstNodePtr& fieldArg = (*args)[1];
        if (!fieldArg || fieldArg->kind() != Kind::StrChar) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "requires a string literal field name as its second argument");
        }
        const std::string typeText(requiredText(*typeArg));
        const std::string fieldName(requiredText(*fieldArg));
        const RecordDecl* rec = recordDeclOfSymbol(core.resolveSimple(typeArg.get(), typeText));
        if (rec == nullptr || !rec->hasBody()) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a record (struct/class) type declaration with a body, got '" + typeText + "'");
        }
        const AstNodeAttr* fieldAttrs = fieldAttrsOf(*rec, fieldName);
        if (fieldAttrs == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "no field '" + fieldName + "' in record '" + typeText + "'");
        }
        if (argKind == reflect::ReflectArgKind::kTypeAndField) {
            std::vector<std::string> names;
            names.reserve(fieldAttrs->attrs().size());
            for (const AttrId id : fieldAttrs->attrs()) {
                names.emplace_back(pool.get_name(id));
            }
            node = makeStringArray(std::move(names));
            return ReflectExpandResult::kReplaced;
        }
        AstNodePtr& attrArg = (*args)[2];
        if (!attrArg || attrArg->kind() != Kind::StrChar) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        builtinDiagPrefix(*builtin) + "requires a string literal attribute name as its third argument");
        }
        const std::string attrName(requiredText(*attrArg));
        const std::optional<AttrId> id = pool.lookup(attrName);
        if (*builtin == reflect::ReflectId::HasFieldAttribute) {
            node = makeBoolLiteral(id.has_value() && fieldAttrs->has_attr(*id));
            return ReflectExpandResult::kReplaced;
        }
        // ReflectId::FieldAttribute
        if (!id.has_value() || !fieldAttrs->has_attr(*id)) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        "field '" + fieldName + "' has no attribute '" + attrName + "' (reflection does not substitute a default)");
        }
        std::vector<std::string> values;
        if (const std::vector<std::string>* attrArgs = fieldAttrs->attr_args(*id)) {
            values = *attrArgs;
        }
        node = makeStringArray(std::move(values));
        return ReflectExpandResult::kReplaced;
    }

    // Аргументы классифицируются ДО типизации: `kDecl*` — объявление, иначе `:T` (тип) либо значение.
    TypeId operandType = INVALID_TYPE_ID;
    const AstNodeAttr* declAttrs = nullptr;
    std::string attributeName;
    for (std::size_t i = 0; i < expected; ++i) {
        AstNodePtr& arg = (*args)[i];
        if (!arg || arg->kind() == Kind::ArgNode) {
            return fail(actx, node, semantic::DiagId::ReflectArg, builtinDiagPrefix(*builtin) + "does not accept named arguments");
        }
        if (argKind == reflect::ReflectArgKind::kOperatorSymbol) {
            // Аргумент — литерал системного имени оператора (`funcname(`==`)`). Тип/значение не
            // типизируется: символ принадлежит реестру операторов, иной символ — ошибка.
            if (arg->kind() != Kind::SystemName) {
                return fail(actx, node, semantic::DiagId::ReflectArg,
                            builtinDiagPrefix(*builtin) + "requires an operator symbol literal (e.g. " + std::string(reflect::reflectName(*builtin)) + "(`==`))");
            }
            const std::string_view symbol = requiredText(*arg);
            const std::string_view dunder = op::functionNameOfSymbol(symbol);
            if (dunder.empty()) {
                return fail(actx, node, semantic::DiagId::ReflectArg,
                            builtinDiagLabel(*builtin) + ": unknown operator symbol '" + std::string(symbol) + "'");
            }
            node = makeStringLiteral(std::string(dunder));
            return ReflectExpandResult::kReplaced;
        }
        if (i == 1) {
            // Второй аргумент kDeclAndString — имя атрибута: строковый литерал (не значение).
            if (arg->kind() != Kind::StrChar) {
                return fail(actx, node, semantic::DiagId::ReflectArg,
                            builtinDiagPrefix(*builtin) + "requires a string literal attribute name as its second argument");
            }
            attributeName = std::string(requiredText(*arg));
            continue;
        }
        if (argKind == reflect::ReflectArgKind::kDecl || argKind == reflect::ReflectArgKind::kDeclAndString) {
            // Объявление резолвится обычным поиском имени (без типизации значения): символ —
            // владелец узла объявления; набор перегрузок допустим только с идентичными атрибутами.
            Symbol* sym = core.resolveSimple(arg.get(), requiredText(*arg));
            if (sym == nullptr) {
                return fail(actx, node, semantic::DiagId::ReflectArg,
                            builtinDiagPrefix(*builtin) + "expects a declaration name (variable/function/type), but '" + std::string(requiredText(*arg)) +
                                "' is not declared");
            }
            std::vector<AstNodeBase*> candidates;
            if (!sym->overloads.empty()) {
                for (const SymbolOverload& overload : sym->overloads) {
                    candidates.push_back(overload.decl);
                }
            } else {
                candidates.push_back(sym->decl);
            }
            const AstNodeAttr* first = nullptr;
            for (AstNodeBase* candidate : candidates) {
                const AstNodeAttr* attrsNode = candidate != nullptr ? attributeOwnerOf(*candidate) : nullptr;
                if (attrsNode == nullptr) {
                    return fail(actx, node, semantic::DiagId::ReflectArg,
                                builtinDiagPrefix(*builtin) + "cannot reflect attributes: the resolved declaration carries no attribute storage");
                }
                if (first == nullptr) {
                    first = attrsNode;
                } else if (attributeKeys(pool, *first) != attributeKeys(pool, *attrsNode)) {
                    return fail(actx, node, semantic::DiagId::ReflectArg,
                                builtinDiagPrefix(*builtin) + "is ambiguous: overloads of '" + std::string(requiredText(*arg)) + "' carry different attributes");
                }
            }
            declAttrs = first;
            continue;
        }
        if (isTypeArgument(arg)) {
            if (argKind == reflect::ReflectArgKind::kTypeOrDecl) {
                // Абстрактный шаблон не выразим как тип (нужна инстанциация): берём TypeId из
                // символа объявления, иначе — обычный резолв имени типа (builtin/алиас).
                if (Symbol* sym = core.resolveSimple(arg.get(), requiredText(*arg))) {
                    operandType = sym->type.getTypeId();
                } else if (const std::optional<TypeId> resolved = actx.types().lookupTypeName(requiredText(*arg))) {
                    operandType = *resolved;
                } else {
                    return fail(actx, node, semantic::DiagId::ReflectArg,
                                builtinDiagPrefix(*builtin) + "cannot resolve type '" + std::string(requiredText(*arg)) + "'");
                }
                if (operandType == INVALID_TYPE_ID) {
                    return failSilent(node);
                }
                continue;
            }
            const std::optional<TypeId> resolved = resolveTypeArgument(actx, arg);
            if (!resolved.has_value()) {
                return failSilent(node);
            }
            operandType = *resolved;
        } else {
            if (argKind == reflect::ReflectArgKind::kType) {
                return fail(actx, node, semantic::DiagId::ReflectArg,
                            builtinDiagPrefix(*builtin) + "requires a type argument with the ':' sigil (e.g. " +
                                std::string(reflect::reflectName(*builtin)) + "(:Type))");
            }
            core.analyzeNode(arg);
            operandType = actx.facts().exprType(*arg);
            if (operandType == INVALID_TYPE_ID) {
                return failSilent(node);
            }
        }
    }

    const TypeReadModel& read = actx.registry().read();
    const TypeStore& store = read.store();

    switch (*builtin) {
    case reflect::ReflectId::TypeName: {
        node = makeStringLiteral(read.printer().typeNameOf(operandType));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Fields: {
        const std::vector<TupleElementData>* fields = requireRecordFields(actx, node, *builtin, operandType, read);
        if (fields == nullptr) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::pair<std::string, std::string>> entries;
        entries.reserve(fields->size());
        for (const TupleElementData& field : *fields) {
            EXPECT(field.type.isValid() && "reflect fields: a declared record field must have a resolved type");
            entries.emplace_back(field.name, read.printer().typeNameOf(field.type.getTypeId()));
        }
        node = makeStringMap(std::move(entries));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::FieldNames: {
        const std::vector<TupleElementData>* fields = requireRecordFields(actx, node, *builtin, operandType, read);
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
    case reflect::ReflectId::AllFields: {
        if (requireRecordFields(actx, node, *builtin, operandType, read) == nullptr) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::pair<std::string, std::string>> entries;
        std::unordered_set<std::string> seenNames;
        std::unordered_set<TypeId> visited;
        addFieldsOf(read, operandType, entries, seenNames, visited);
        node = makeStringMap(std::move(entries));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Bases: {
        if (!requireRecord(actx, node, *builtin, operandType, read)) {
            return ReflectExpandResult::kFailed;
        }
        std::vector<std::string> names;
        for (const BaseClass& base : store.basesOf(operandType)) {
            names.push_back(read.printer().typeNameOf(base.type));
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Methods: {
        if (!requireRecord(actx, node, *builtin, operandType, read)) {
            return ReflectExpandResult::kFailed;
        }
        const std::map<MethodKey, MethodInfo>* methods = store.methodsOf(operandType);
        if (methods == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        "record method table of '" + read.printer().typeNameOf(operandType) + "' is not materialized");
        }
        std::vector<std::string> names;
        names.reserve(methods->size());
        for (const auto& entry : *methods) {
            names.push_back(entry.first.name);
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::EnumeratorNames: {
        const TypeId canonical = store.desugaredTypeId(operandType);
        if (store.getTypeDataAs<EnumTypeData>(canonical) == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to an enum type, got '" + read.printer().typeNameOf(operandType) + "'");
        }
        // Единая проекция состава членов сумы (`TypeStore::sumMemberNamesOf`, R1).
        node = makeStringArray(store.sumMemberNamesOf(canonical));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::AlternativeNames: {
        const TypeId canonical = store.desugaredTypeId(operandType);
        if (store.getTypeDataAs<VariantTypeData>(canonical) == nullptr) {
            return fail(actx, node, semantic::DiagId::ReflectUnsupported,
                        quotedBuiltinName(*builtin) + " applies only to a variant type, got '" + read.printer().typeNameOf(operandType) + "'");
        }
        node = makeStringArray(store.sumMemberNamesOf(canonical, /*alternativesOnly=*/true));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::TemplateParams: {
        std::vector<std::string> names;
        for (const TypeId param : store.templateParamsOf(store.desugaredTypeId(operandType))) {
            names.emplace_back(store.templateParamName(param));
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Attributes: {
        EXPECT(declAttrs != nullptr && "reflect attributes: declaration attributes must be resolved before evaluation");
        std::vector<std::string> names;
        names.reserve(declAttrs->attrs().size());
        for (const AttrId id : declAttrs->attrs()) {
            names.emplace_back(pool.get_name(id));
        }
        node = makeStringArray(std::move(names));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::Attribute: {
        EXPECT(declAttrs != nullptr && "reflect attribute: declaration attributes must be resolved before evaluation");
        const std::optional<AttrId> id = pool.lookup(attributeName);
        if (!id.has_value() || !declAttrs->has_attr(*id)) {
            return fail(actx, node, semantic::DiagId::ReflectArg,
                        "declaration has no attribute '" + attributeName + "' (reflection does not substitute a default)");
        }
        std::vector<std::string> values;
        if (const std::vector<std::string>* attrArgs = declAttrs->attr_args(*id)) {
            values = *attrArgs;
        }
        node = makeStringArray(std::move(values));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::HasAttribute: {
        EXPECT(declAttrs != nullptr && "reflect has-attribute: declaration attributes must be resolved before evaluation");
        const std::optional<AttrId> id = pool.lookup(attributeName);
        node = makeBoolLiteral(id.has_value() && declAttrs->has_attr(*id));
        return ReflectExpandResult::kReplaced;
    }
    case reflect::ReflectId::FuncName:
        // `kOperatorSymbol` разрешается в фазе аргументов (dunder по реестру операторов):
        // до общего switch управление не доходит.
        FAULT("reflect builtin 'funcname' must be expanded in the argument phase");
    case reflect::ReflectId::FieldAttributes:
    case reflect::ReflectId::FieldAttribute:
    case reflect::ReflectId::HasFieldAttribute:
        // `kTypeAndField`/`kTypeFieldAttr` разрешаются в фазе аргументов (доступ к AST-полю):
        // до общего switch управление не доходит.
        FAULT("field-attribute reflectors must be expanded in the argument phase");
    case reflect::ReflectId::Count:
        FAULT("ReflectId::Count is a sentinel value, not a compiler builtin");
    }
    FAULT("unhandled compiler builtin '{}'", name);
}

} // namespace trust