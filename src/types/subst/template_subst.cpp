// Реализация подстановки типовых параметров (engine), см. types/subst/template_subst.hpp.
#include "types/subst/template_subst.hpp"

#include "types/registry/structural_interner.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/type/data_record_access.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/type_traversal.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"

#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace trust {

TypeId substituteTemplateParams(TypeWriteContext ctx, const TemplateBindings& bindings, TypeId type) {
    if (type == INVALID_TYPE_ID || bindings.empty()) {
        return type;
    }
    const TypeId canonical = ctx.read.store().desugaredTypeId(type);
    // Прямая привязка типового параметра.
    for (const auto& b : bindings) {
        if (ctx.read.store().desugaredTypeId(b.param) != canonical) {
            continue;
        }
        if (!b.isPack) {
            if (b.types.empty()) {
                return INVALID_TYPE_ID;
            }
            // TypeId — identity-value: квалификаторы не переносятся (для state — QualType-обёртка).
            return getUnqualifiedType(b.types.front());
        }
        // Пакет в одиночной позиции недопустим (splice — `substituteTemplateArgList`).
        return INVALID_TYPE_ID;
    }
    // PackExpansion(pattern): подставляем только non-pack привязки в pattern.
    if (ctx.read.store().isPackExpansionType(canonical)) {
        const TypeId pattern = ctx.read.store().packExpansionPattern(canonical);
        TemplateBindings nonPack;
        nonPack.reserve(bindings.size());
        for (const auto& b : bindings) {
            if (!b.isPack) {
                nonPack.push_back(b);
            }
        }
        const TypeId sub = substituteTemplateParams(ctx, nonPack, pattern);
        if (sub == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        return ctx.interner.getOrCreatePackExpansionType(sub);
    }
    // Pack-splice в списковом контексте native-шаблона. Только НЕ-ссылочные узлы: ссылочный
    // вид обрабатывает pair-механизм ниже (иначе потерялся бы ref-бит/узел).
    if (!typeRefOf(canonical).has_value()) {
        // Нативный шаблон: splice нужен ТОЛЬКО при наличии PackExpansion-аргумента; обычная
        // подстановка уходит в pair-механизм (единая реализация, без дублирования).
        if (const auto* nt = ctx.read.store().getTypeDataAs<NativeTemplateTypeData>(canonical)) {
            const std::vector<TypeId> a0 = nt->args;
            bool hasPack = false;
            for (const TypeId a : a0) {
                if (ctx.read.store().isPackExpansionType(a)) {
                    hasPack = true;
                    break;
                }
            }
            if (hasPack) {
                const TypeId templateOf = nt->templateOf;
                std::vector<TypeId> args;
                args.reserve(a0.size());
                for (const TypeId a : a0) {
                    if (ctx.read.store().isPackExpansionType(a)) {
                        const TypeId pattern = ctx.read.store().desugaredTypeId(ctx.read.store().packExpansionPattern(a));
                        bool bound = false;
                        for (const auto& b : bindings) {
                            if (b.isPack && ctx.read.store().desugaredTypeId(b.param) == pattern) {
                                bound = true;
                                break;
                            }
                        }
                        if (!bound) {
                            return INVALID_TYPE_ID;
                        }
                        const auto spliced = substituteTemplateArgList(ctx, bindings, a);
                        args.insert(args.end(), spliced.begin(), spliced.end());
                        continue;
                    }
                    const TypeId sub = substituteTemplateParams(ctx, bindings, a);
                    if (sub == INVALID_TYPE_ID) {
                        return INVALID_TYPE_ID;
                    }
                    args.push_back(sub);
                }
                return ctx.interner.getOrCreateNativeTemplateType(templateOf, std::move(args));
            }
        }
        // Структурный кортеж: pair-механизм его не покрывает. Элементы - одиночные контексты
        // (pack-элемент вернёт INVALID → явная ошибка вызывающего).
        if (const auto* tt = ctx.read.store().getTypeDataAs<TupleTypeData>(canonical)) {
            const std::vector<TupleElementData> e0 = tt->elements;
            std::vector<std::pair<std::string, QualType>> elems;
            elems.reserve(e0.size());
            for (const auto& e : e0) {
                const TypeId sub = substituteTemplateParams(ctx, bindings, e.type.getTypeId());
                if (sub == INVALID_TYPE_ID) {
                    return INVALID_TYPE_ID;
                }
                elems.emplace_back(e.name, e.type.withIdentity(sub));
            }
            return ctx.interner.getOrCreateTupleType(std::move(elems));
        }
    }
    // Обычная подстановка: pair-механизм (record-шаблоны, native без pack-аргументов и пр.).
    std::vector<std::pair<TypeId, TypeId>> mapping;
    mapping.reserve(bindings.size());
    for (const auto& b : bindings) {
        if (!b.isPack && !b.types.empty()) {
            mapping.emplace_back(b.param, b.types.front());
        }
    }
    return substituteTypeParams(ctx, mapping, type);
}

namespace {

/// Общий worker инстанцирования сигнатуры: подстановка bindings + разворот type-pack заданными
/// `packArgs` (плоские параметры за фиксированными). `pack0` — слот пака, его наличие проверяется
/// вызывающим; INVALID — пак в одиночной позиции возврата (эффективную сигнатуру построить нельзя).
TypeId instantiateFunctionTypeImpl(TypeWriteContext ctx, TypeId declaredSig, const TemplateBindings& bindings, std::span<const TypeId> packArgs) {
    const TypeId sig = getUnqualifiedType(declaredSig);
    const auto* fd = ctx.read.store().getTypeDataAs<FunctionTypeData>(sig);
    EXPECT(fd != nullptr && "instantiateFunctionTypeImpl: declared signature must be a function type");
    const TypeId ret0 = fd->returnType;
    const TypeId var0 = fd->variadicType;
    const TypeId pack0 = fd->paramPackType;
    const std::vector<TypeId> p0 = fd->paramTypes;
    const bool hasTrust = isTrustedType(sig);
    std::vector<TypeId> params;
    params.reserve(p0.size() + packArgs.size());
    for (const TypeId p : p0) {
        const TypeId sub = substituteTemplateParams(ctx, bindings, p);
        // INVALID параметр (нетипизированный) - законный Any-подобный случай; ошибка только если
        // реальный тип не удалось подставить.
        EXPECT((p == INVALID_TYPE_ID || sub != INVALID_TYPE_ID) && "instantiateCallSignature: cannot substitute a call parameter type");
        params.push_back(sub);
    }
    TypeId pack = pack0;
    uint8_t packPos = fd->paramPackPosition;
    if (pack0 != INVALID_TYPE_ID) {
        // Trailing type-pack: фактические аргументы начиная с fixed-позиции образуют плоский
        // список параметров (порядок значим). В эффективной сигнатуре pack-слота НЕТ (C++-модель
        // специализации: пак развёрнут в конкретные параметры).
        for (const TypeId actual : packArgs) {
            params.push_back(getUnqualifiedType(actual));
        }
        pack = INVALID_TYPE_ID;
        packPos = 0;
    }
    const TypeId ret = substituteTemplateParams(ctx, bindings, ret0);
    if (ret0 != INVALID_TYPE_ID && ret == INVALID_TYPE_ID) {
        // Пак в одиночной позиции возврата: эффективную сигнатуру построить нельзя. FAULT здесь
        // недопустим (это диагностируемая ошибка программы) - вызывающий обязан её сообщить.
        return INVALID_TYPE_ID;
    }
    const TypeId var = substituteTemplateParams(ctx, bindings, var0);
    return ctx.interner.getOrCreateFunctionType(ret, std::move(params), var, hasTrust, pack, packPos);
}

} // namespace

TypeId instantiateCallSignature(TypeWriteContext ctx, TypeId declaredSig, const TemplateBindings& bindings, std::span<const TypeId> argTypes) {
    const TypeId sig = getUnqualifiedType(declaredSig);
    const auto* fd = ctx.read.store().getTypeDataAs<FunctionTypeData>(sig);
    EXPECT(fd != nullptr && "instantiateCallSignature: declared signature must be a function type");
    if (fd->paramPackType == INVALID_TYPE_ID) {
        return instantiateFunctionTypeImpl(ctx, declaredSig, bindings, {});
    }
    EXPECT(argTypes.size() >= fd->paramTypes.size() && "instantiateCallSignature: fewer arguments than fixed parameters");
    return instantiateFunctionTypeImpl(ctx, declaredSig, bindings, argTypes.subspan(fd->paramTypes.size()));
}

TypeId instantiateDeclaredSignature(TypeWriteContext ctx, TypeId declaredSig, const TemplateBindings& bindings) {
    const TypeId sig = getUnqualifiedType(declaredSig);
    const auto* fd = ctx.read.store().getTypeDataAs<FunctionTypeData>(sig);
    EXPECT(fd != nullptr && "instantiateDeclaredSignature: declared signature must be a function type");
    std::vector<TypeId> packArgs;
    if (fd->paramPackType != INVALID_TYPE_ID) {
        for (const auto& binding : bindings) {
            if (binding.isPack) {
                packArgs.insert(packArgs.end(), binding.types.begin(), binding.types.end());
            }
        }
    }
    return instantiateFunctionTypeImpl(ctx, declaredSig, bindings, packArgs);
}

std::vector<TypeId> substituteTemplateArgList(TypeWriteContext ctx, const TemplateBindings& bindings, TypeId arg) {
    std::vector<TypeId> out;
    EXPECT(arg != INVALID_TYPE_ID && "substituteTemplateArgList: INVALID type argument");
    const TypeId canonical = ctx.read.store().desugaredTypeId(arg);
    if (ctx.read.store().isPackExpansionType(canonical)) {
        const TypeId pattern = ctx.read.store().packExpansionPattern(canonical);
        for (const auto& b : bindings) {
            if (!b.isPack || ctx.read.store().desugaredTypeId(b.param) != ctx.read.store().desugaredTypeId(pattern)) {
                continue;
            }
            for (const TypeId t : b.types) {
                TemplateBindings one = bindings;
                for (auto& x : one) {
                    if (ctx.read.store().desugaredTypeId(x.param) == ctx.read.store().desugaredTypeId(b.param)) {
                        x.isPack = false;
                        x.types = {t};
                    }
                }
                const TypeId sub = substituteTemplateParams(ctx, one, pattern);
                EXPECT(sub != INVALID_TYPE_ID && "substituteTemplateArgList: pack element substitution failed");
                out.push_back(sub);
            }
            return out;
        }
        EXPECT(false && "substituteTemplateArgList: pack binding is missing");
        return out;
    }
    const TypeId sub = substituteTemplateParams(ctx, bindings, arg);
    EXPECT(sub != INVALID_TYPE_ID && "substituteTemplateArgList: type substitution failed");
    out.push_back(sub);
    return out;
}

/// Внутренний worker (file-local, реализация ниже): O(1)-карта param(канонический) -> arg для
/// однопроходной подстановки БЕЗ линейного поиска по типовым параметрам. Ключ —
/// desugaredTypeId(param): у типового параметра semantic-идентичность == сам id, а алиасы параметра
/// в теле схлопываются канонизацией — это эквивалент `identity.sameSemanticType(from,
/// occurrence)`, но за O(1), а не O(#params) на каждый узел.
using SubstArgMap = std::unordered_map<TypeId, TypeId, std::hash<TypeId>>;
TypeId substituteTypeParamsImpl(TypeWriteContext ctx, const SubstArgMap& byId, TypeId type);

namespace {

template <typename>
inline constexpr bool kUnhandledSubstData = false;

/// Исчерпывающая реконструкция типа подстановкой: `std::visit` + `static_assert` (зеркало
/// `forEachTypeChild`, но ВОЗВРАЩАЕТ новый TypeId вместо сбора type-детей). Нереконструируемые
/// контейнеры (enum/variant/typeset/requirement/member-pointer) — fail-closed: если внутри
/// окажется связанный параметр, возвращается INVALID (диагностирует вызывающий), а не тихий
/// пропуск ([diag.fail-closed]). Новый вариант `TypeData` не компилируется без описания его реконструкции.
struct SubstVisitor {
    TypeWriteContext ctx;
    const SubstArgMap& byId;
    TypeId canonical;

    /// Меняет ли подстановка хотя бы одного type-ребёнка (для нереконструируемых контейнеров).
    [[nodiscard]] bool childChanges(const TypeData& data) const {
        bool changed = false;
        forEachTypeChild(data, [&](TypeId child) {
            if (!changed && substituteTypeParamsImpl(ctx, byId, child) != child) {
                changed = true;
            }
        });
        return changed;
    }

    template <typename D>
    TypeId operator()(const D& d) const {
        const auto sub = [&](TypeId child) { return substituteTypeParamsImpl(ctx, byId, child); };
        if constexpr (std::is_same_v<D, FunctionTypeData>) {
            std::vector<TypeId> params;
            params.reserve(d.paramTypes.size());
            for (const TypeId p : d.paramTypes) {
                params.push_back(sub(p));
            }
            // Pack-слот, позиция и trust-бит — часть идентичности сигнатуры: сохраняются.
            return ctx.interner.getOrCreateFunctionType(sub(d.returnType), std::move(params), sub(d.variadicType), isTrustedType(canonical),
                                                        sub(d.paramPackType), d.paramPackPosition);
        } else if constexpr (std::is_same_v<D, RefTypeData>) {
            // pointee обязателен у ссылки; INVALID — вложенная инстанциация уже выдала диагностику.
            const TypeId pointee = sub(d.pointeeType);
            if (pointee == INVALID_TYPE_ID) {
                return INVALID_TYPE_ID;
            }
            RefTypeData data = d;
            data.pointeeType = pointee;
            forEachRefModifier(d, [&](RefModifierAxis axis, TypeId modifier) { setRefModifier(data, axis, sub(modifier)); });
            const std::optional<RefType> nodeKind = typeRefOf(canonical);
            EXPECT(nodeKind.has_value() && "RefTypeData node must carry a reference kind");
            return ctx.interner.getOrCreateRefType(*nodeKind, data, hasPointeeConstFlag(getTypeKind(canonical)));
        } else if constexpr (std::is_same_v<D, TensorTypeData>) {
            return ctx.interner.getOrCreateTensorType(sub(d.elementType), d.shape, ctx.read.store().isSparseTensorType(canonical));
        } else if constexpr (std::is_same_v<D, TupleTypeData>) {
            std::vector<std::pair<std::string, QualType>> elems;
            elems.reserve(d.elements.size());
            for (const TupleElementData& e : d.elements) {
                elems.emplace_back(e.name, e.type.withIdentity(sub(e.type.getTypeId())));
            }
            return ctx.interner.getOrCreateTupleType(std::move(elems));
        } else if constexpr (std::is_same_v<D, NativeTemplateTypeData>) {
            std::vector<TypeId> args;
            args.reserve(d.args.size());
            for (const TypeId a : d.args) {
                args.push_back(sub(a));
            }
            return ctx.interner.getOrCreateNativeTemplateType(d.templateOf, std::move(args));
        } else if constexpr (std::is_same_v<D, RecordTypeData>) {
            if (RecordTypeAccess::templateOf(d) == INVALID_TYPE_ID) {
                return canonical; // абстрактный шаблон/обычный record: подстановка идёт В инстанциацию, не сюда
            }
            std::vector<TypeId> args;
            const std::vector<TypeId> a0 = RecordTypeAccess::templateArgsOf(d);
            args.reserve(a0.size());
            for (const TypeId a : a0) {
                args.push_back(sub(a));
            }
            return ctx.interner.getOrCreateRecordTemplateInstance(RecordTypeAccess::templateOf(d), std::move(args));
        } else if constexpr (std::is_same_v<D, PackExpansionTypeData>) {
            const TypeId pattern = sub(d.pattern);
            if (pattern == INVALID_TYPE_ID) {
                return INVALID_TYPE_ID;
            }
            return ctx.interner.getOrCreatePackExpansionType(pattern);
        } else if constexpr (std::is_same_v<D, SimpleTypeData> || std::is_same_v<D, ClosureTypeData> || std::is_same_v<D, NativeClassTypeData> ||
                             std::is_same_v<D, TemplateParamTypeData> || std::is_same_v<D, TemplateValueTypeData>) {
            return canonical; // нет подставляемых type-полей (или параметр уже проверен по byId)
        } else if constexpr (std::is_same_v<D, EnumTypeData> || std::is_same_v<D, VariantTypeData> || std::is_same_v<D, TypeSetTypeData> ||
                             std::is_same_v<D, RequirementTypeData> || std::is_same_v<D, MemberPointerTypeData>) {
            // Нет реконструктора: если подстановка затронула бы ребёнка — явный INVALID ([diag.fail-closed]), не тихий пропуск.
            const std::optional<TypeData>& full = ctx.read.store().getTypeData(canonical);
            if (full.has_value() && childChanges(*full)) {
                return INVALID_TYPE_ID;
            }
            return canonical;
        } else {
            static_assert(kUnhandledSubstData<D>, "substituteTypeParamsImpl: unhandled TypeData variant - describe its reconstruction");
            return canonical;
        }
    }
};

} // namespace

TypeId substituteTypeParams(TypeWriteContext ctx, const std::vector<std::pair<TypeId, TypeId>>& mapping, TypeId type) {
    if (type == INVALID_TYPE_ID || mapping.empty()) {
        return type;
    }
    SubstArgMap byId;
    byId.reserve(mapping.size());
    for (const auto& [from, to] : mapping) {
        if (from == INVALID_TYPE_ID) {
            continue;
        }
        byId.emplace(ctx.read.store().desugaredTypeId(from), getUnqualifiedType(to));
    }
    return substituteTypeParamsImpl(ctx, byId, type);
}

TypeId substituteTypeParamsImpl(TypeWriteContext ctx, const SubstArgMap& byId, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return type;
    }
    // Низкоуровневый const (`const T` как типовой аргумент): const — часть identity аргумента.
    // Подставляем внутренний тип и возвращаем const-бит (в C++ `std::pair<const K,V>`/`std::span<const T>`
    // сохраняет const при подстановке параметра).
    if (const TypeId structural = getUnqualifiedType(type); isLowConstValueType(structural)) {
        const TypeId substitutedInner = substituteTypeParamsImpl(ctx, byId, withoutLowConst(structural));
        if (substitutedInner == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        return withLowConst(getUnqualifiedType(substitutedInner));
    }
    const TypeId canonical = ctx.read.store().desugaredTypeId(type);
    // O(1) поиск по канонической идентичности параметра; квалификаторы occurrence остаются в
    // QualType и не переносятся (TypeId — identity-value).
    const auto it = byId.find(canonical);
    if (it != byId.end()) {
        return getUnqualifiedType(it->second);
    }
    // Fast-path ref-вид (первая ссылка на тип без структурного узла): вид лежит в TypeKind, а
    // TypeData отсутствует, поэтому ветки ниже не сработали бы и `shared<T>` в шаблоне НЕ
    // подставился бы. Снимаем вид, подставляем pointee, применяем вид заново.
    {
        const std::optional<RefType> fastKind = typeRefOf(canonical);
        if (fastKind.has_value() && ctx.read.store().getTypeDataAs<RefTypeData>(canonical) == nullptr) {
            const TypeId pointee = ctx.read.store().getPointeeType(canonical);
            const bool pointeeConst = hasPointeeConstFlag(getTypeKind(canonical));
            const TypeId substitutedPointee = substituteTypeParamsImpl(ctx, byId, pointee);
            if (substitutedPointee == INVALID_TYPE_ID) {
                return INVALID_TYPE_ID; // диагностику выдал вложенный запрос инстанциации ([diag.fail-closed])
            }
            return ctx.interner.applyRefType(substitutedPointee, *fastKind, pointeeConst);
        }
    }
    const std::optional<TypeData>& data = ctx.read.store().getTypeData(canonical);
    if (!data.has_value()) {
        return canonical;
    }
    return std::visit(SubstVisitor{ctx, byId, canonical}, *data);
}

} // namespace trust
