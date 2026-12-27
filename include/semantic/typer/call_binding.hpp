#pragma once

#include "semantic/diag.hpp"

// Привязка аргументов вызова к параметрам: позиционные, именованные (`.name=`) и
// опциональные (default). Метаданные (`CallableParamInfo`) НЕ входят в TypeKey/суффикс;
// опущенный слот с default заполняется выражением объявления (полный список в порядке
// параметров, именованные — в любом порядке; пропуск default в середине допустим).

#include "types/type_read.hpp"
#include "types/subst/template_subst.hpp"
#include "target/decl_cpp_facts.hpp"
#include "symbols/decl_binders.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/value_slots.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/overload_call.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Привязанные аргументы вызова: записи `узел + тип` одного набора.
struct BoundArg {
    const AstNodeBase* node = nullptr;
    TypeId type{INVALID_TYPE_ID};
    DeclId defaultDecl{}; ///< валиден — узел подставлен из default-выражения объявления
};

struct BoundCallArguments {
    std::vector<BoundArg> args;
};

/// Узлы связанных аргументов (проекция для AST-факта `CallResolution::boundArguments`).
[[nodiscard]] inline std::vector<BoundArgument> boundArgumentNodes(const BoundCallArguments& bound) {
    std::vector<BoundArgument> nodes;
    nodes.reserve(bound.args.size());
    for (const BoundArg& arg : bound.args) {
        nodes.push_back(BoundArgument{arg.node, arg.defaultDecl});
    }
    return nodes;
}

[[nodiscard]] inline CallableParamInfo callableParamInfo(const FuncDecl& f, std::vector<const Parameter*>* paramNodesOut = nullptr) {
    CallableParamInfo info;
    const std::vector<const Parameter*> params = ast::parameterSlotsOf(f);
    info.slots.reserve(params.size());
    if (paramNodesOut != nullptr) {
        *paramNodesOut = params;
    }
    for (const Parameter* a : params) {
        info.slots.push_back(ParamSlot{std::string(a->text()), a->m_value != nullptr});
    }
    if (info.hasAnyDefault()) {
        info.defaultsDecl = f.declId();
    }
    return info;
}

/// Template binders of a declaration in DECLARATION ORDER are provided by
/// analysis/decl_binders.hpp (single extractor for SymbolTable and semantic).

/// Метаданные параметров метода по индексу в наборе (nullptr - метаданные неизвестны:
/// native/builtin; это законный случай, не ошибка).
[[nodiscard]] inline const CallableParamInfo* methodParamInfoAt(const ::trust::MethodRef& method, std::size_t index) {
    return index < method.entries.size() ? &method.entries[index].params : nullptr;
}

/// Единый предикат «у набора перегрузок есть default-параметр» ([fact.single-derivation]): ввод в binding-стадию
/// (named/default) решается одним местом, а не повтором циклов в точках вызова.
[[nodiscard]] inline bool symbolHasAnyDefault(const CallableRegistry& callables, const Symbol& symbol) {
    for (const CallableId id : symbol.overloads) {
        if (id.isValid() && callables.get(id).params.hasAnyDefault()) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] inline bool methodHasAnyDefault(const ::trust::MethodRef& method) {
    return std::any_of(method.entries.begin(), method.entries.end(), [](const CallableOverload& entry) { return entry.params.hasAnyDefault(); });
}

/// Причина отказа binding-стадии ([call.single-entity-and-axes]): типизированное значение вместо готового текста;
/// текст формируется ЕДИНЫМ маппингом `formatArgumentBindingFailure` в диагностическом слое.
enum class ArgumentBindingFailureKind : std::uint8_t {
    kNone,
    kNullArgument,
    kNoValue,
    kUnknownNamed,
    kDuplicateNamed,
    kMissingRequired,
    kOptionalBeforeRequired,
    kTooMany,
    kNamedWithoutMetadata,
    kSignatureNotInstantiable,
};

struct ArgumentBindingFailure {
    ArgumentBindingFailureKind kind = ArgumentBindingFailureKind::kNone;
    std::string name; ///< имя аргумента/параметра (для named/missing) — данные, не текст

    [[nodiscard]] bool failed() const noexcept { return kind != ArgumentBindingFailureKind::kNone; }
};

/// ЕДИНЫЙ текст причины binding-отказа (`Failure → диагностика`, [call.single-entity-and-axes]).
[[nodiscard]] inline std::string formatArgumentBindingFailure(const ArgumentBindingFailure& failure, std::string_view what) {
    const std::string subject(what);
    switch (failure.kind) {
    case ArgumentBindingFailureKind::kNone:
        return {};
    case ArgumentBindingFailureKind::kNullArgument:
        return "null argument node for " + subject;
    case ArgumentBindingFailureKind::kNoValue:
        return "argument '" + failure.name + "' has no value";
    case ArgumentBindingFailureKind::kUnknownNamed:
        return "unknown named argument '." + failure.name + "' for " + subject;
    case ArgumentBindingFailureKind::kDuplicateNamed:
        return "duplicate argument '." + failure.name + "' for " + subject;
    case ArgumentBindingFailureKind::kMissingRequired:
        return "missing required argument '" + failure.name + "' for " + subject;
    case ArgumentBindingFailureKind::kOptionalBeforeRequired:
        return "optional parameter before a required parameter";
    case ArgumentBindingFailureKind::kTooMany:
        return "too many arguments for " + subject;
    case ArgumentBindingFailureKind::kNamedWithoutMetadata:
        return "named arguments require parameter metadata for a callable candidate";
    case ArgumentBindingFailureKind::kSignatureNotInstantiable:
        return "constructor signature cannot be instantiated";
    }
    return {};
}

/// Привязать сырые аргументы вызова к слотам параметров. nullopt - ошибка (failure заполнен).
[[nodiscard]] inline std::optional<BoundCallArguments> bindCallArguments(AnalysisContext& actx, const std::vector<AstNodePtr>& raw,
                                                                         const CallableParamInfo& info, bool variadic, ArgumentBindingFailure* failure) {
    const auto fail = [&](ArgumentBindingFailureKind kind, std::string name = {}) -> std::optional<BoundCallArguments> {
        if (failure != nullptr) {
            failure->kind = kind;
            failure->name = std::move(name);
        }
        return std::nullopt;
    };
    bool seenDefault = false;
    for (const ParamSlot& slot : info.slots) {
        if (slot.hasDefault) {
            seenDefault = true;
        } else if (seenDefault) {
            return fail(ArgumentBindingFailureKind::kOptionalBeforeRequired);
        }
    }
    const std::size_t n = info.slots.size();
    std::vector<const AstNodeBase*> slots(n);
    std::vector<bool> bound(n, false);
    std::vector<bool> fromDefault(n, false);
    std::vector<const AstNodeBase*> extras;

    // Default-выражения принадлежат объявлению-владельцу (`defaultsDecl`): адрес — через индекс
    // `DeclId → узел` ([fact.owner]). Список узлов параметров строится ТЕМ ЖЕ фильтром, что и `slots`.
    std::vector<const Parameter*> defaultParams;
    if (info.defaultsDecl.isValid()) {
        const AstNodeBase* owner = actx.ctx().declNodes().find(info.defaultsDecl);
        EXPECT(owner != nullptr && owner->is<FuncDecl>() && "defaultsDecl must address a function declaration");
        const CallableParamInfo ownerInfo = callableParamInfo(*owner->as<FuncDecl>(), &defaultParams);
        EXPECT(ownerInfo.slots.size() == n && "default owner parameter count must match callable metadata");
    }

    for (const auto& arg : raw) {
        if (!arg) {
            return fail(ArgumentBindingFailureKind::kNullArgument);
        }
        const ast::SyntaxArgumentView view = ast::syntaxArgumentViewOf(arg);
        std::string name(view.name);
        const AstNodeBase* value = view.value;
        if (value == nullptr) {
            return fail(ArgumentBindingFailureKind::kNoValue, name);
        }
        if (!name.empty()) {
            std::size_t idx = n;
            for (std::size_t i = 0; i < n; ++i) {
                if (info.slots[i].name == name) {
                    idx = i;
                    break;
                }
            }
            if (idx == n) {
                return fail(ArgumentBindingFailureKind::kUnknownNamed, name);
            }
            if (bound[idx]) {
                return fail(ArgumentBindingFailureKind::kDuplicateNamed, name);
            }
            slots[idx] = value;
            bound[idx] = true;
        } else {
            std::size_t idx = 0;
            while (idx < n && bound[idx]) {
                ++idx;
            }
            if (idx < n) {
                slots[idx] = value;
                bound[idx] = true;
            } else {
                extras.push_back(value);
            }
        }
    }

    const std::size_t required = info.requiredCount();
    for (std::size_t i = 0; i < required; ++i) {
        if (!bound[i]) {
            return fail(ArgumentBindingFailureKind::kMissingRequired, info.slots[i].name);
        }
    }
    // Подстановка defaults в ПРАВИЛЬНУЮ позицию: опущенный слот с default получает выражение
    // объявления; список аргументов становится полным (порядок = порядок параметров).
    for (std::size_t i = 0; i < n; ++i) {
        if (bound[i]) {
            continue;
        }
        if (!info.slots[i].hasDefault) {
            return fail(ArgumentBindingFailureKind::kMissingRequired, info.slots[i].name);
        }
        EXPECT(i < defaultParams.size() && defaultParams[i] != nullptr && defaultParams[i]->m_value != nullptr &&
               "declared default parameter must own a default expression");
        slots[i] = defaultParams[i]->m_value.get();
        bound[i] = true;
        fromDefault[i] = true;
    }
    if (!extras.empty() && !variadic) {
        return fail(ArgumentBindingFailureKind::kTooMany);
    }

    BoundCallArguments out;
    out.args.reserve(n + extras.size());
    for (std::size_t i = 0; i < n; ++i) {
        out.args.push_back(
            BoundArg{slots[i], nativeRefOperandValue(actx.registry(), actx.facts().exprType(*slots[i])), fromDefault[i] ? info.defaultsDecl : DeclId{}});
    }
    for (const auto& extra : extras) {
        out.args.push_back(BoundArg{extra, nativeRefOperandValue(actx.registry(), actx.facts().exprType(*extra)), DeclId{}});
    }
    return out;
}

/// Причина отказа именованной агрегатной инициализации ([call.single-entity-and-axes]): типизированное
/// значение вместо готового текста; текст формирует единый маппинг `formatAggregateFieldBindingError`.
enum class AggregateFieldBindingError : std::uint8_t {
    kNone,
    kNoFields,
    kBasesUnsupported,
    kMixedPositionalNamed,
    kNullArgument,
    kUnknownField,
    kDuplicateField,
    kMissingField,
};

/// Результат привязки именованной агрегатной инициализации `:T(.field=...)`/`T(.field=...)`.
struct AggregateFieldBinding {
    bool ok = false;
    std::vector<BoundArgument> boundArguments; ///< по полям в порядке объявления; value=nullptr — пропуск (default поля)
    AggregateFieldBindingError error = AggregateFieldBindingError::kNone;
    std::string fieldName; ///< имя поля для `kUnknownField`/`kDuplicateField`/`kMissingField` (данные, не текст)

    [[nodiscard]] bool failed() const noexcept { return error != AggregateFieldBindingError::kNone; }
};

/// ЕДИНЫЙ текст причины отказа агрегатной привязки (`Failure → диагностика`, [call.single-entity-and-axes]).
[[nodiscard]] inline std::string formatAggregateFieldBindingError(const AggregateFieldBinding& binding) {
    switch (binding.error) {
    case AggregateFieldBindingError::kNone:
        return {};
    case AggregateFieldBindingError::kNoFields:
        return "type has no aggregate fields";
    case AggregateFieldBindingError::kBasesUnsupported:
        return "named aggregate initialization is not supported for types with bases";
    case AggregateFieldBindingError::kMixedPositionalNamed:
        return "cannot mix positional and named arguments in aggregate initialization";
    case AggregateFieldBindingError::kNullArgument:
        return "null aggregate argument";
    case AggregateFieldBindingError::kUnknownField:
        return "unknown field '." + binding.fieldName + "' in aggregate initialization";
    case AggregateFieldBindingError::kDuplicateField:
        return "duplicate field '." + binding.fieldName + "' in aggregate initialization";
    case AggregateFieldBindingError::kMissingField:
        return "missing field '." + binding.fieldName + "' in aggregate initialization (no default value)";
    }
    return {};
}

/// Причина отказа семантической проверки позиционной агрегатной конструкции record без
/// объявленного конструктора ([call.single-resolver]/[diag.fail-closed]): лишние аргументы или
/// несовместимый с полем тип отвергаются до целевого C++ ([codegen.not-validator]).
/// Недобор допустим — C++ value-инициализирует опущенные поля; `T()` — value-initialization;
/// типы с базами не переопределяются (элементы агрегата включают базы).
struct PositionalAggregateFailure {
    enum class Kind : std::uint8_t { kNone, kArity, kFieldType };
    Kind kind = Kind::kNone;
    std::size_t argCount = 0;
    std::string detail; ///< текст причины для `kFieldType`

    [[nodiscard]] bool failed() const noexcept { return kind != Kind::kNone; }
};

/// ЕДИНАЯ проверка позиционной агрегатной конструкции (общая для `T(...)` и `:T(...)`).
/// `values` — значения аргументов в позиционном порядке (nullptr — отсутствующий узел).
[[nodiscard]] inline PositionalAggregateFailure checkPositionalAggregate(AnalysisContext& actx, TypeId typeId, std::span<const AstNodeBase* const> values) {
    PositionalAggregateFailure failure;
    const TypeReadModel& reg = actx.registry().read();
    const TypeId canonical = reg.store().desugaredTypeId(typeId);
    const std::size_t argCount = values.size();
    if (argCount == 0 || canonical == INVALID_TYPE_ID) {
        return failure;
    }
    if (!reg.store().basesOf(canonical).empty()) {
        return failure;
    }
    const std::vector<TupleElementData>* fields = reg.store().fieldsOf(canonical);
    if (fields == nullptr || argCount > fields->size()) {
        failure.kind = PositionalAggregateFailure::Kind::kArity;
        failure.argCount = argCount;
        return failure;
    }
    for (std::size_t i = 0; i < argCount; ++i) {
        const AstNodeBase* value = values[i];
        if (value == nullptr) {
            continue;
        }
        const TypeId fieldType = (*fields)[i].type.getTypeId();
        TypeId argType = actx.facts().exprType(*value);
        if (argType == INVALID_TYPE_ID) {
            continue; // ошибка аргумента уже диагностирована
        }
        // Литерал-массив, совместимый с целевым контейнерным полем, ранжируется как точное
        // совпадение с целью (то же правило, что в `adaptedCandidateArgTypes`).
        if (value->kind() == ParserToken::Kind::ArrayInit && reg.store().isArrayType(getUnqualifiedType(fieldType)) &&
            semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*value), fieldType)) {
            argType = fieldType;
        }
        if (overloadConversionRank(reg, argType, fieldType) == conversion_rank::kNotViable) {
            failure.kind = PositionalAggregateFailure::Kind::kFieldType;
            failure.argCount = argCount;
            failure.detail = std::format("argument {} ('{}') cannot be converted to field '.{}' of type '{}'", i + 1, reg.printer().typeNameOf(argType),
                                         (*fields)[i].name, reg.printer().typeNameOf(fieldType));
            return failure;
        }
    }
    return failure;
}

/// ЕДИНЫЙ маппинг отказа позиционной агрегатной конструкции в диагностику (`Failure → диагностика`).
inline void reportPositionalAggregateFailure(AnalysisContext& actx, MapperRange range, TypeId typeId, const PositionalAggregateFailure& failure) {
    if (!failure.failed()) {
        return;
    }
    const TypeReadModel& reg = actx.registry().read();
    const std::string what = std::format("aggregate initialization of '{}'", reg.printer().typeNameOf(typeId));
    if (failure.kind == PositionalAggregateFailure::Kind::kArity) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, range, what, failure.argCount);
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, range, what, failure.detail);
}

/// Привязать ИМЕНОВАННЫЕ аргументы агрегатной конструкции к полям record/class. Смешивание
/// позиционных и именованных запрещено; пропуск поля без инициализатора — ошибка.
[[nodiscard]] inline AggregateFieldBinding bindAggregateFields(AnalysisContext& actx, TypeId typeId,
                                                               const std::vector<std::pair<std::string, const AstNodeBase*>>& raw) {
    AggregateFieldBinding out;
    const TypeReadModel& reg = actx.registry().read();
    const TypeId canonical = reg.store().desugaredTypeId(typeId);
    const std::vector<TupleElementData>* fields = reg.store().fieldsOf(canonical);
    if (fields == nullptr) {
        out.error = AggregateFieldBindingError::kNoFields;
        return out;
    }
    if (!reg.store().basesOf(canonical).empty()) {
        out.error = AggregateFieldBindingError::kBasesUnsupported;
        return out;
    }
    bool hasNamed = false;
    bool hasPositional = false;
    for (const auto& [name, value] : raw) {
        (void)value;
        if (name.empty()) {
            hasPositional = true;
        } else {
            hasNamed = true;
        }
    }
    if (hasPositional && hasNamed) {
        out.error = AggregateFieldBindingError::kMixedPositionalNamed;
        return out;
    }
    const std::size_t n = fields->size();
    std::vector<const AstNodeBase*> slots(n, nullptr);
    std::vector<bool> bound(n, false);
    for (const auto& [name, value] : raw) {
        if (value == nullptr) {
            out.error = AggregateFieldBindingError::kNullArgument;
            return out;
        }
        if (name.empty()) {
            continue;
        }
        std::size_t idx = n;
        for (std::size_t i = 0; i < n; ++i) {
            if ((*fields)[i].name == name) {
                idx = i;
                break;
            }
        }
        if (idx == n) {
            out.error = AggregateFieldBindingError::kUnknownField;
            out.fieldName = name;
            return out;
        }
        if (bound[idx]) {
            out.error = AggregateFieldBindingError::kDuplicateField;
            out.fieldName = name;
            return out;
        }
        slots[idx] = value;
        bound[idx] = true;
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (bound[i]) {
            continue;
        }
        const DeclId fieldDecl = (*fields)[i].declId;
        const AstNodeBase* declNode = fieldDecl.isValid() ? actx.ctx().declNodes().find(fieldDecl) : nullptr;
        const auto* vd = (declNode != nullptr && declNode->is<VarDecl>()) ? declNode->as<VarDecl>() : nullptr;
        if (vd == nullptr || vd->initKind() != VarInitKind::Initialized || vd->m_initializer == nullptr) {
            out.error = AggregateFieldBindingError::kMissingField;
            out.fieldName = (*fields)[i].name;
            return out;
        }
    }
    out.boundArguments.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        out.boundArguments.push_back(BoundArgument{slots[i], DeclId{}});
    }
    out.ok = true;
    return out;
}

} // namespace trust
