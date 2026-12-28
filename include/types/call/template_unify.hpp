#pragma once

// Унификация типовых параметров generic-функций/шаблонных native-import:
//   AsyncTask<T>  ~  AsyncTask<Int32>   =>  T := Int32
// Модель привязок - TemplateBindings (types/binders.hpp): non-pack хранит ровно один тип,
// pack - набор. Pack-параметр функции (`<T...>`/`xs: T...`) собирается здесь; splice
// в списковые позиции выполняет substituteTemplateArgList (types/subst/template_subst.hpp).
// Унификация строгая: после связывания T требует КАНОНИЧЕСКОГО равенства. Числовые
// конверсии применяются позже, к уже инстанцированной сигнатуре (overloadConversionRank).

#include "types/type_read.hpp"
#include "types/func/fn_identity.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/call/template_bound.hpp"
#include "types/call/function_type_match.hpp"
#include "types/call/argument_rank.hpp"
#include "types/type/type_traversal.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace trust {

struct TemplateDeduction {
    enum class Status { Ok, NotMatch, Conflict, Unbound, BoundViolation };

    TemplateBindings bindings;
    /// Параметры, привязка которых получена из ЦЕЛЕВОГО типа возврата (не из аргументов):
    /// в позиции голого параметра аргумент проверяется конвертируемостью к связанному типу,
    /// а не строгим каноническим равенством (внутри конструкторов типов — строгое равенство).
    std::vector<TypeId> targetBoundParams;
    Status status = Status::Ok;
    TypeId conflictingParam = INVALID_TYPE_ID;
    /// Человекочитаемая ПРИЧИНА отказа (сейчас — нарушение границы: какого члена не хватает).
    /// Пустая строка — причина не детализирована. Сам предикат остаётся в types/call/template_bound.
    std::string failureDetail;
    /// [call.scope-aware-bounds]: провайдер свободных функций из области объявления ограниченной сущности
    /// (передаётся из semantic через `resolveCall`; nullptr — только type-keyed проверка).
    const BoundFreeExtensionProvider* freeExtensions = nullptr;

    [[nodiscard]] bool ok() const noexcept { return status == Status::Ok; }
    [[nodiscard]] bool hasBinding(TypeId param) const noexcept {
        for (const auto& b : bindings) {
            if (b.param == param) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] bool isTargetBound(TypeId param) const noexcept {
        for (const TypeId p : targetBoundParams) {
            if (p == param) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] TypeId boundType(TypeId param) const noexcept {
        for (const auto& b : bindings) {
            if (b.param == param && !b.types.empty()) {
                return b.types.front();
            }
        }
        return INVALID_TYPE_ID;
    }
    TemplateBinding* findBinding(TypeId param) noexcept {
        for (auto& b : bindings) {
            if (b.param == param) {
                return &b;
            }
        }
        return nullptr;
    }
};

/// Целевой тип привязки ГОЛОГО типового параметра, связанного ЦЕЛЬЮ (INVALID — иначе). Голый
/// цель-связанный параметр-аргумент проверяется конверсией значения; внутри конструкторов типов
/// (`Vector<T>`, `Optional<T>`, record-шаблоны, ref-виды) — строгим структурным равенством.
inline TypeId targetBoundBareParamType(const TypeReadModel& reg, const TemplateDeduction& ded, TypeId param) {
    const TypeId pc = reg.store().identityOf(param, TypeIdentityScope::kCanonical);
    if (typeRefOf(pc).has_value() || !reg.store().isTemplateParamType(pc) || !ded.isTargetBound(pc)) {
        return INVALID_TYPE_ID;
    }
    return ded.boundType(pc);
}

/// Собрать типовые параметры, встречающиеся в типе (рекурсивно). Используется для проверки
/// «все ли параметры выведены» (T только в возврате => Unbound).
void collectTemplateParams(const TypeReadModel& reg, TypeId type, std::vector<TypeId>& out);

/// Унифицировать один тип-параметр с конкретным типом.
bool unifyTemplateType(const TypeReadModel& reg, TypeId param, TypeId arg, TemplateDeduction& ded);

/// Унифицировать сигнатуру `sig` с типами аргументов вызова и (если задан) с ЦЕЛЕВЫМ типом
/// возврата `expectedReturn`: параметры, встречающиеся в возврате, выводятся из цели (структурное
/// равенство `returnType ~ expectedReturn`). В позиции голого параметра, связанного целью, аргумент
/// проверяется конвертируемостью значения; внутри конструкторов типов — только структурным равенством.
/// `deduceSlots` (необязательный, по позициям объявленных параметров): 0 — слот подставлен из
/// default-выражения и в выводе типовых параметров не участвует (его тип известен из сигнатуры).
/// Для не-generic сигнатур (без TemplateParam/paramPack) ведёт себя как проверка арности.
bool unifyTemplateSignature(const TypeReadModel& reg, TypeId sig, std::span<const TypeId> argTypes, TemplateDeduction& ded,
                            TypeId expectedReturn = INVALID_TYPE_ID, std::span<const std::uint8_t> deduceSlots = {});

inline void collectTemplateParamsFromStore(const TypeStore& store, TypeId type, std::vector<TypeId>& out) {
    if (type == INVALID_TYPE_ID) {
        return;
    }
    std::vector<TypeId> stack{type};
    std::vector<TypeId> seen;
    while (!stack.empty()) {
        const TypeId raw = stack.back();
        stack.pop_back();
        if (raw == INVALID_TYPE_ID) {
            continue;
        }
        const TypeId t = store.identityOf(raw, TypeIdentityScope::kCanonical);
        bool already = false;
        for (const TypeId s : seen) {
            if (s == t) {
                already = true;
                break;
            }
        }
        if (already) {
            continue;
        }
        seen.push_back(t);
        // Низкоуровневый const (`const T` — типовой аргумент шаблона): параметры внутри — сам `T`;
        // const — часть identity АРГУМЕНТА, а не отдельный свободный типовой параметр.
        if (isLowConstValueType(t)) {
            stack.push_back(withoutLowConst(t));
            continue;
        }
        // ⚠ Ref-вид проверяется ДО `isTemplateParamType`: fast-path ref-бит поверх `TemplateParam`
        // (`shared<T>`) по группе выглядит как сам `T`, но это ссылочный тип; его pointee/aux
        // поля - отдельные type-дети (для fast-path бита RefTypeData нет — общий обход ниже его
        // не увидел бы, поэтому pointee берётся здесь).
        if (typeRefOf(t).has_value()) {
            stack.push_back(store.getPointeeType(t));
            if (const auto* rd = store.getTypeDataAs<RefTypeData>(t); rd != nullptr) {
                forEachRefModifier(*rd, [&](RefModifierAxis, TypeId modifier) { stack.push_back(modifier); });
            }
            continue;
        }
        if (store.isTemplateParamType(t)) {
            bool dup = false;
            for (const TypeId p : out) {
                if (p == t) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                out.push_back(t);
            }
            continue;
        }
        // Тип замыкания — ОПАКЕН: его собственные типовые параметры связаны внутри значения и НЕ
        // являются свободными переменными вывода (иначе closure-аргумент дал бы ложный Unbound).
        if (store.isClosureType(t)) {
            continue;
        }
        // Все остальные type-поля - ЕДИНЫЙ исчерпывающий обход (types/type_traversal.hpp):
        // PackExpansion, NativeTemplate, Array, Tensor, Tuple, Range, Record, Function и т.д.
        const std::optional<TypeData>& data = store.getTypeData(t);
        if (data.has_value()) {
            forEachTypeChild(*data, [&](TypeId child) { stack.push_back(child); });
        }
    }
}

inline void collectTemplateParams(const TypeReadModel& reg, TypeId type, std::vector<TypeId>& out) {
    collectTemplateParamsFromStore(reg.store(), type, out);
}

inline void collectTemplateParams(const TypeStore& store, TypeId type, std::vector<TypeId>& out) {
    collectTemplateParamsFromStore(store, type, out);
}
inline bool unifyTemplateType(const TypeReadModel& reg, TypeId param, TypeId arg, TemplateDeduction& ded) {
    // Нетипизированный параметр = Any-подобный (существующая модель перегрузки): не блокирует.
    if (param == INVALID_TYPE_ID) {
        return true;
    }
    if (arg == INVALID_TYPE_ID) {
        std::vector<TypeId> params;
        collectTemplateParams(reg, param, params);
        if (!params.empty()) {
            ded.status = TemplateDeduction::Status::Unbound;
            ded.conflictingParam = params.front();
            return false;
        }
        return true; // unknown arg для не-generic параметра: решает C++-слой
    }
    const TypeId p = reg.store().identityOf(param, TypeIdentityScope::kCanonical);
    const TypeId a = reg.store().identityOf(arg, TypeIdentityScope::kCanonical);
    // Низкоуровневый const шаблона (`const T` в `std::span<T^>`/`std::pair<K^,V>`): const — часть
    // identity аргумента. Паттерн `const T` сопоставим только с `const A`; внутренние типы
    // унифицируются общим правилом (T := A).
    if (isLowConstValueType(p)) {
        if (!isLowConstValueType(a)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        return unifyTemplateType(reg, withoutLowConst(p), withoutLowConst(a), ded);
    }
    const FunctionIdentity& identity = reg.identity();

    // ⚠ Ref-вид / указатель на член проверяются ДО `isTemplateParamType`: fast-path ref-бит
    // поверх `TemplateParam` (`shared<T>`) по группе выглядит как сам `T`, но это ссылочный тип.
    if (const auto* pm = reg.store().getTypeDataAs<MemberPointerTypeData>(p); pm != nullptr) {
        const auto* am = reg.store().getTypeDataAs<MemberPointerTypeData>(a);
        if (am == nullptr) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        if (!unifyTemplateType(reg, pm->classType, am->classType, ded)) {
            return false;
        }
        return unifyTemplateType(reg, pm->memberType, am->memberType, ded);
    }
    const std::optional<RefType> pr = typeRefOf(p);
    const std::optional<RefType> ar = typeRefOf(a);
    // Голый типовой параметр (`<F> f(fn: F)`) связывается с любым типом аргумента, включая
    // ссылочный вид (`& f` → F = указатель на функцию). Проверка идёт ДО ветки ref-вида, т.к.
    // fast-path ref-бит поверх TemplateParam (`shared<T>`) по группе выглядит как сам T.
    if (!pr.has_value() && reg.store().isTemplateParamType(p)) {
        // ГРАНИЦА параметра `T:Bound` (bound): задаёт допустимое МНОЖЕСТВО типов, поэтому проверка —
        // ЧЛЕНСТВО `X ∈ Bound`, а не только сужение (внутри границы `+` расширяет множество, `-` сужает).
        // Проверяется ДО связывания (иначе T связался бы с недопустимым типом, диагностика была бы поздней).
        if (std::optional<std::string> reason = boundViolationReason(reg, p, a, ded.freeExtensions)) {
            ded.status = TemplateDeduction::Status::BoundViolation;
            ded.conflictingParam = p;
            ded.failureDetail = std::move(*reason);
            return false;
        }
        if (TemplateBinding* existing = ded.findBinding(p); existing != nullptr) {
            if (existing->isPack) {
                ded.status = TemplateDeduction::Status::Conflict;
                ded.conflictingParam = p;
                return false;
            }
            if (existing->types.empty() || !identity.sameSemanticType(existing->types.front(), a)) {
                ded.status = TemplateDeduction::Status::Conflict;
                ded.conflictingParam = p;
                return false;
            }
            return true;
        }
        ded.bindings.push_back(TemplateBinding{p, false, {a}});
        return true;
    }
    // Адрес функции (указатель/ссылка) → значение функционального типа: сигнатуры унифицируются
    // по pointee. Обратная конверсия не допускается (значение, тем более с захватами, не
    // становится указателем на функцию).
    if (!pr.has_value() && ar.has_value() && reg.store().getTypeDataAs<FunctionTypeData>(p) != nullptr) {
        if (const std::optional<TypeId> signature = callableSignatureOf(reg, a)) {
            return unifyTemplateType(reg, p, *signature, ded);
        }
    }
    if (pr.has_value() || ar.has_value()) {
        // ⚠ НАТИВНАЯ ссылка (`@[reftype("ref")@]` → C++ `T&`) с VALUE-аргументом: C++-вывод снимает
        // ссылку аргумента (binding lvalue→T&), поэтому шаблонный параметр выводится из pointee
        // ПАРАМЕТРА против САМОГО аргумента. Симметрично ранжированию (`overloadConversionRank`).
        if (pr.has_value() && isLvalueNativeRefKind(*pr) && !ar.has_value()) {
            const TypeId pointee = reg.store().getPointeeType(p);
            if (pointee != INVALID_TYPE_ID) {
                return unifyTemplateType(reg, pointee, a, ded);
            }
        }
        // Конкретный (не-шаблонный) ref-параметр: форму и конверсию (в т.ч. value→ref wrap,
        // ковариантный upcast, запрет смены оси/замка) проверяет единое ранжирование
        // `overloadConversionRank` → `refConversionRule`; унификация не должна отвергать
        // совместимые по единому правилу типы ([fact.owner]/[fact.single-derivation]).
        {
            std::vector<TypeId> pparams;
            collectTemplateParams(reg, p, pparams);
            if (pparams.empty()) {
                return true;
            }
        }
        if (pr != ar) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        if (!unifyTemplateType(reg, reg.store().getPointeeType(p), reg.store().getPointeeType(a), ded)) {
            return false;
        }
        const auto* prd = reg.store().getTypeDataAs<RefTypeData>(p);
        const auto* ard = reg.store().getTypeDataAs<RefTypeData>(a);
        // Отсутствующий узел (fast-path ref-бит) эквивалентен узлу с пустыми осями-модификаторами:
        // `shared<Int32>` битом и `shared<Int32>` структурным узлом — один C++-тип.
        for (std::size_t i = 0; i < kRefModifierAxisCount; ++i) {
            const auto axis = static_cast<RefModifierAxis>(i);
            const TypeId pm = prd != nullptr ? refModifierOf(*prd, axis) : INVALID_TYPE_ID;
            const TypeId am = ard != nullptr ? refModifierOf(*ard, axis) : INVALID_TYPE_ID;
            if (!unifyTemplateType(reg, pm, am, ded)) {
                return false;
            }
        }
        return true;
    }
    // Не-generic параметр: форму проверяет обычное ранжирование (включая числовые конверсии),
    // унификация здесь не должна отвергать совместимые по C++ типы.
    std::vector<TypeId> pparams;
    collectTemplateParams(reg, p, pparams);
    if (pparams.empty()) {
        return true;
    }
    if (identity.sameSemanticType(p, a)) {
        return true;
    }
    // `:Any` — КОНКРЕТНЫЙ тип (`std::any`): для структурного параметра (`Array<T>`,
    // `shared<T>`, ...) это обычное несовпадение форм (NotMatch) — структуру из него вывести
    // нельзя.
    // Pack-expansion: узлы расширяются только в списковых контекстах; здесь допустимо
    // унифицировать только pattern-в-pattern (одинаковая форма).
    if (reg.store().isPackExpansionType(p) || reg.store().isPackExpansionType(a)) {
        if (!reg.store().isPackExpansionType(p) || !reg.store().isPackExpansionType(a)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        return unifyTemplateType(reg, reg.store().packExpansionPattern(p), reg.store().packExpansionPattern(a), ded);
    }
    // Нативные шаблоны (`AsyncTask<Int32>`): ЯЗЫКОВАЯ идентичность (абстрактный шаблон `templateOf`,
    // [target.facts-owner]) + арность + рекурсия по аргументам.
    if (reg.store().isNativeTemplateType(p) && reg.store().isNativeTemplateType(a)) {
        if (reg.store().nativeTemplateOwner(p) != reg.store().nativeTemplateOwner(a)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        const auto& pa = reg.store().nativeTemplateArgs(p);
        const auto& aa = reg.store().nativeTemplateArgs(a);
        if (pa.size() != aa.size()) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        for (size_t i = 0; i < pa.size(); ++i) {
            if (!unifyTemplateType(reg, pa[i], aa[i], ded)) {
                return false;
            }
        }
        return true;
    }

    // Инстанциации record-шаблонов.
    if (reg.store().isRecordType(p) && reg.store().isRecordType(a)) {
        const auto pInst = reg.store().instanceOf(p);
        const auto aInst = reg.store().instanceOf(a);
        if (pInst && aInst) {
            if (!identity.sameSemanticType(pInst->templateOf, aInst->templateOf) || pInst->templateArgs.size() != aInst->templateArgs.size()) {
                ded.status = TemplateDeduction::Status::NotMatch;
                return false;
            }
            for (size_t i = 0; i < pInst->templateArgs.size(); ++i) {
                if (!unifyTemplateType(reg, pInst->templateArgs[i], aInst->templateArgs[i], ded)) {
                    return false;
                }
            }
            return true;
        }
        ded.status = TemplateDeduction::Status::NotMatch;
        return false;
    }
    // Range<Elem>.
    if (reg.store().isRangeType(p) && reg.store().isRangeType(a)) {
        return unifyTemplateType(reg, reg.store().rangeElementType(p), reg.store().rangeElementType(a), ded);
    }
    // Tensor<Elem, shape>: вид хранения (dense/sparse) и shape входят в идентичность типа.
    if (reg.store().isTensorType(p) && reg.store().isTensorType(a)) {
        const auto* pd = reg.store().getTypeDataAs<TensorTypeData>(p);
        const auto* ad = reg.store().getTypeDataAs<TensorTypeData>(a);
        if (pd == nullptr || ad == nullptr || pd->shape != ad->shape || reg.store().isSparseTensorType(p) != reg.store().isSparseTensorType(a)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        return unifyTemplateType(reg, pd->elementType, ad->elementType, ded);
    }
    // Structural tuple: element names and types (types may contain template parameters).
    if (const auto* pt = reg.store().getTypeDataAs<TupleTypeData>(p); pt != nullptr) {
        const auto* at = reg.store().getTypeDataAs<TupleTypeData>(a);
        if (at == nullptr || pt->elements.size() != at->elements.size()) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        for (std::size_t i = 0; i < pt->elements.size(); ++i) {
            if (pt->elements[i].name != at->elements[i].name ||
                !unifyTemplateType(reg, pt->elements[i].type.getTypeId(), at->elements[i].type.getTypeId(), ded)) {
                ded.status = TemplateDeduction::Status::NotMatch;
                return false;
            }
        }
        return true;
    }
    // Функциональные типы.
    if (const auto* pf = reg.store().getTypeDataAs<FunctionTypeData>(p); pf != nullptr) {
        const auto* af = reg.store().getTypeDataAs<FunctionTypeData>(a);
        if (af == nullptr || pf->paramTypes.size() != af->paramTypes.size() || pf->paramPackPosition != af->paramPackPosition) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        // C++-identity: variadic/pack slots compare canonically (aliases and template parameters
        // by position), not by raw TypeId.
        if (!identity.sameSemanticType(pf->variadicType, af->variadicType)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        if (!unifyTemplateType(reg, pf->returnType, af->returnType, ded)) {
            return false;
        }
        for (size_t i = 0; i < pf->paramTypes.size(); ++i) {
            if (!unifyTemplateType(reg, pf->paramTypes[i], af->paramTypes[i], ded)) {
                return false;
            }
        }
        if (pf->paramPackType != INVALID_TYPE_ID || af->paramPackType != INVALID_TYPE_ID) {
            if (pf->paramPackType == INVALID_TYPE_ID || af->paramPackType == INVALID_TYPE_ID) {
                ded.status = TemplateDeduction::Status::NotMatch;
                return false;
            }
            return unifyTemplateType(reg, pf->paramPackType, af->paramPackType, ded);
        }
        return true;
    }
    ded.status = TemplateDeduction::Status::NotMatch;
    return false;
}

/// Фаза ЦЕЛИ вывода: структурная унификация объявленного возврата с ожидаемым типом; привязки
/// помечаются как `targetBoundParams`. Несовпадение формы цели привязок не даёт (конкретный
/// возврат расширяется конверсией при присваивании), нарушение границы — BoundViolation;
/// привязки, затрагивающие pack, пропускаются (pack-позиция привязывается только аргументами).
inline bool applyExpectedReturnDeduction(const TypeReadModel& reg, const FunctionTypeData& fd, bool hasPack, TypeId expectedReturn, TemplateDeduction& ded) {
    if (expectedReturn == INVALID_TYPE_ID || fd.returnType == INVALID_TYPE_ID) {
        return true;
    }
    std::vector<TypeId> packParams;
    if (hasPack) {
        collectTemplateParams(reg, fd.paramPackType, packParams);
    }
    TemplateDeduction target;
    target.freeExtensions = ded.freeExtensions;
    if (unifyTemplateType(reg, fd.returnType, expectedReturn, target)) {
        bool touchesPack = false;
        for (const auto& b : target.bindings) {
            for (const TypeId pp : packParams) {
                if (reg.identity().sameSemanticType(b.param, pp)) {
                    touchesPack = true;
                }
            }
        }
        if (!touchesPack) {
            for (auto& b : target.bindings) {
                const TypeId param = b.param;
                const TypeId bound = b.types.empty() ? INVALID_TYPE_ID : b.types.front();
                const bool isPack = b.isPack;
                if (ded.hasBinding(param)) {
                    continue;
                }
                ded.bindings.push_back(TemplateBinding{param, isPack, std::move(b.types)});
                if (!isPack && bound != INVALID_TYPE_ID) {
                    ded.targetBoundParams.push_back(param);
                }
            }
        }
        return true;
    }
    if (target.status == TemplateDeduction::Status::BoundViolation) {
        ded.status = TemplateDeduction::Status::BoundViolation;
        ded.conflictingParam = target.conflictingParam;
        ded.failureDetail = std::move(target.failureDetail);
        return false;
    }
    return true;
}

/// Все типовые параметры объявленной сигнатуры (параметры + variadic + pack + возврат) обязаны
/// быть выведены: иначе эффективная сигнатура содержала бы T вне шаблона.
[[nodiscard]] inline bool requireAllTemplateParamsBound(const TypeReadModel& reg, TypeId sig, TemplateDeduction& ded) {
    std::vector<TypeId> params;
    collectTemplateParams(reg, sig, params);
    for (const TypeId p : params) {
        if (!ded.hasBinding(p)) {
            ded.status = TemplateDeduction::Status::Unbound;
            ded.conflictingParam = p;
            return false;
        }
    }
    return true;
}

inline bool unifyTemplateSignature(const TypeReadModel& reg, TypeId sig, std::span<const TypeId> argTypes, TemplateDeduction& ded, TypeId expectedReturn,
                                   std::span<const std::uint8_t> deduceSlots) {
    const TypeId s = getUnqualifiedType(sig);
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(s);
    if (fd == nullptr) {
        ded.status = TemplateDeduction::Status::NotMatch;
        return false;
    }
    const auto deduceAt = [&](std::size_t pos) { return deduceSlots.empty() || pos >= deduceSlots.size() || deduceSlots[pos] != 0; };
    const bool hasPack = fd->paramPackType != INVALID_TYPE_ID;
    if (hasPack && fd->variadicType != INVALID_TYPE_ID) {
        ded.status = TemplateDeduction::Status::NotMatch; // C-вариадик и type-pack несовместимы
        return false;
    }
    // Фаза ЦЕЛИ: параметры возврата выводятся из ожидаемого типа (структурно, до аргументной
    // фазы); BoundViolation цели прерывает кандидата.
    if (!applyExpectedReturnDeduction(reg, *fd, hasPack, expectedReturn, ded)) {
        return false;
    }
    // Позиция аргумента: голый типовой параметр, уже связанный ЦЕЛЬЮ, проверяется
    // конвертируемостью значения к связанному типу (числовые расширения/подтипы), а не строгим
    // равенством; параметры внутри конструкторов типов (Vector<T>, Optional<T>, ...) остаются
    // строгими (контейнеры инвариантны).
    const auto unifyArgument = [&](TypeId paramType, TypeId argType) -> bool {
        const TypeId bound = targetBoundBareParamType(reg, ded, paramType);
        if (bound != INVALID_TYPE_ID) {
            if (argType == INVALID_TYPE_ID) {
                return true; // неизвестный аргумент: решает C++-слой, как и для не-generic позиции
            }
            // Унификация проверяет жизнеспособность конверсией значения (`overloadConversionRank`);
            // ранжирование той же позиции идёт `overloadArgumentRank` (тот же ранг + tie-break
            // односимвольного литерала), см. `selectCallCandidate`.
            if (overloadConversionRank(reg, argType, bound) < 0) {
                ded.status = TemplateDeduction::Status::NotMatch;
                ded.conflictingParam = reg.store().identityOf(paramType, TypeIdentityScope::kCanonical);
                return false;
            }
            return true;
        }
        return unifyTemplateType(reg, paramType, argType, ded);
    };
    if (!hasPack) {
        if (!signatureAcceptsArgCount(*fd, argTypes.size())) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        for (size_t i = 0; i < fd->paramTypes.size(); ++i) {
            if (!deduceAt(i)) {
                continue; // default-слот: не участвует в выводе типовых параметров
            }
            if (!unifyArgument(fd->paramTypes[i], argTypes[i])) {
                return false;
            }
        }
        // Дополнительные аргументы C-вариадика проверяет ранжирование (variadicType),
        // включая допустимые числовые конверсии; унификация их не блокирует.
    } else {
        // Поддерживается только trailing pack с простым pattern (TemplateParam).
        const size_t fixed = fd->paramTypes.size();
        if (!signatureAcceptsArgCount(*fd, argTypes.size())) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        for (size_t i = 0; i < fixed; ++i) {
            if (!deduceAt(i)) {
                continue;
            }
            if (!unifyArgument(fd->paramTypes[i], argTypes[i])) {
                return false;
            }
        }
        const TypeId pattern = reg.store().identityOf(fd->paramPackType, TypeIdentityScope::kCanonical);
        // Пакетный параметр паттерна: ровно один типовой параметр в слоте — либо сам параметр
        // (`xs: T...`), либо внутри типового конструктора (zip `xs: Ctor<T>...`).
        std::vector<TypeId> patternParams;
        collectTemplateParams(reg, pattern, patternParams);
        if (patternParams.size() != 1) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        const TypeId packParam = reg.store().identityOf(patternParams.front(), TypeIdentityScope::kCanonical);
        if (!reg.store().isTemplateParamType(packParam)) {
            ded.status = TemplateDeduction::Status::NotMatch;
            return false;
        }
        const bool barePack = (pattern == packParam);
        TemplateBinding* binding = ded.findBinding(packParam);
        if (binding == nullptr) {
            ded.bindings.push_back(TemplateBinding{packParam, true, {}});
            binding = &ded.bindings.back();
        } else if (!binding->isPack) {
            ded.status = TemplateDeduction::Status::Conflict;
            ded.conflictingParam = packParam;
            return false;
        }
        for (size_t i = fixed; i < argTypes.size(); ++i) {
            if (argTypes[i] == INVALID_TYPE_ID) {
                ded.status = TemplateDeduction::Status::Unbound;
                ded.conflictingParam = packParam;
                return false;
            }
            if (barePack) {
                binding->types.push_back(reg.store().identityOf(argTypes[i], TypeIdentityScope::kCanonical));
                continue;
            }
            // Zip-паттерн: вывести пакетный параметр из каждого аргумента (`Ctor<T>` ~ `Ctor<Arg>`).
            TemplateDeduction element;
            element.freeExtensions = ded.freeExtensions;
            if (!unifyTemplateType(reg, pattern, argTypes[i], element)) {
                ded.status = element.status;
                ded.failureDetail = element.failureDetail;
                return false;
            }
            const TemplateBinding* elementBinding = nullptr;
            for (const auto& b : element.bindings) {
                if (b.param == packParam) {
                    elementBinding = &b;
                    break;
                }
            }
            if (elementBinding == nullptr || elementBinding->isPack || elementBinding->types.size() != 1) {
                ded.status = TemplateDeduction::Status::NotMatch;
                return false;
            }
            binding->types.push_back(elementBinding->types.front());
        }
    }
    if (!requireAllTemplateParamsBound(reg, sig, ded)) {
        return false;
    }
    ded.status = TemplateDeduction::Status::Ok;
    return true;
}

/// Вывод типовых параметров generic-ФУНКЦИИ из ЦЕЛЕВОЙ сигнатуры адреса функции:
/// `declaredSig ~ targetSig` (обе — `FunctionTypeData`). После унификации все типовые параметры
/// объявленной сигнатуры обязаны быть связаны; вызывающий затем подставляет привязки и сверяет
/// инстанцированную сигнатуру с целью через `functionValueTypesCompatible` (закрывает не-generic
/// позиции, которые `unifyTemplateType` пропускает, и нормализацию `:Void`/`INVALID`). Типовые
/// паки из целевой сигнатуры не выводятся (форма `:Function<...>` их не выражает).
[[nodiscard]] inline bool deduceTemplateBindingsFromFunctionTarget(const TypeReadModel& reg, TypeId declaredSig, TypeId targetSig, TemplateDeduction& ded) {
    ded = TemplateDeduction{};
    if (declaredSig == INVALID_TYPE_ID || targetSig == INVALID_TYPE_ID) {
        ded.status = TemplateDeduction::Status::NotMatch;
        return false;
    }
    if (!unifyTemplateType(reg, declaredSig, targetSig, ded)) {
        return false;
    }
    if (!requireAllTemplateParamsBound(reg, declaredSig, ded)) {
        return false;
    }
    ded.status = TemplateDeduction::Status::Ok;
    return true;
}

} // namespace trust
