#pragma once
// Проверка ГРАНИЦЫ типового параметра (`T:Bound`) на КОНКРЕТНОМ типе-аргументе.
// Граница (bound) задаёт ДОПУСТИМОЕ МНОЖЕСТВО типов параметра — это НЕ только сужение: внутри выражения
// границы `+` РАСШИРЯЕТ множество (объединение веток), `-` СУЖАЕТ его (исключения). Проверка — ЧЛЕНСТВО
// `X ∈ Bound`: аргумент принадлежит множеству, если он подтип ВЕТКИ границы и не попадает ни в одно её
// исключение (для одно-веточной границы это верхняя граница `X <: Root`). Граница хранится в
// `TemplateParamTypeData::bound` (владелец факта — тип-параметр, [fact.owner]) как тип-набор (`TypeSetTypeData`);
// отношение подтипа — единый `isSubtypeOf` (types/type_subtype.hpp).

#include "types/call/comparison_match.hpp"
#include "types/call/operator_registry.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/type_subtype.hpp"
#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"

#include "utils/error.hpp"
#include "utils/operator_spelling.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

namespace bound_detail {

/// Одинаковая ФОРМА сигнатур: те же типы параметров и тот же тип возврата (по identity).
/// Используется структурной границей (`~~`): «метод образца присутствует у кандидата».
[[nodiscard]] inline bool sameSignatureShape(const TypeReadModel& reg, TypeId a, TypeId b) {
    const auto* fa = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(a));
    const auto* fb = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(b));
    if (fa == nullptr || fb == nullptr || fa->paramTypes.size() != fb->paramTypes.size()) {
        return false;
    }
    for (std::size_t i = 0; i < fa->paramTypes.size(); ++i) {
        if (getUnqualifiedType(fa->paramTypes[i]) != getUnqualifiedType(fb->paramTypes[i])) {
            return false;
        }
    }
    return getUnqualifiedType(fa->returnType) == getUnqualifiedType(fb->returnType);
}

/// Режим сравнения ФОРМЫ сигнатуры метода: точный (тождество типов) или совместимый
/// (приведение: возврат ковариантен, параметры контравариантны).
enum class SignatureMatchMode : std::uint8_t { kExact, kCompatible };

/// Совместимость сигнатуры КАНДИДАТА требования `required` с ПРИВЕДЕНИЕМ типов: одинаковое число
/// параметров, требуемый тип параметра ПРИВОДИМ к типу параметра кандидата (контравариантность),
/// возврат кандидата ПРИВОДИМ к требуемому (ковариантность).
[[nodiscard]] inline bool signatureCompatible(const TypeReadModel& reg, TypeId candidate, TypeId required) {
    const auto* fc = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(candidate));
    const auto* fr = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(required));
    if (fc == nullptr || fr == nullptr || fc->paramTypes.size() != fr->paramTypes.size()) {
        return false;
    }
    for (std::size_t i = 0; i < fr->paramTypes.size(); ++i) {
        if (!isSubtypeOf(reg, getUnqualifiedType(fr->paramTypes[i]), getUnqualifiedType(fc->paramTypes[i]))) {
            return false;
        }
    }
    return isSubtypeOf(reg, getUnqualifiedType(fc->returnType), getUnqualifiedType(fr->returnType));
}

} // namespace bound_detail

/// ТРЕБОВАНИЯ образца-КЛАССА: его ПУБЛИЧНЫЕ МЕТОДЫ. Поля НЕ переносятся: интерфейс — это поведение
/// (поля выражаются литеральным образцом `~~ ( n: Int32, )`, где вид члена задан явно).
/// Внутренняя деталь проектора `memberRequirementsOfPattern` (второго входа нет).
namespace bound_detail {
[[nodiscard]] inline std::vector<MemberRequirementTag> memberRequirementsOfClass(const TypeReadModel& reg, TypeId pattern) {
    std::vector<MemberRequirementTag> members;
    const TypeId pat = reg.store().desugaredTypeId(pattern);
    for (const MethodKey& key : reg.methods().methodKeysOf(pat)) {
        const std::optional<MethodRef> info = reg.methods().findMethodInfo(pat, key);
        if (!info.has_value()) {
            continue;
        }
        for (const CallableOverload& entry : info->entries) {
            if (entry.access != Visibility::Public) {
                continue;
            }
            members.push_back(MemberRequirementTag{MemberRequirementKind::kMethod, key.name, entry.signature, key.isConst, key.isStatic});
        }
    }
    return members;
}

/// ТРЕБОВАНИЯ образца-ТИПА по ПОЛЯМ: объявленные поля типа и его баз (наследование). Для не-record
/// типа требований нет (пусто). Проекция «тип -> требования» для полевой семьи (`~~`/`~~~`).
[[nodiscard]] inline std::vector<MemberRequirementTag> fieldRequirementsOfType(const TypeReadModel& reg, TypeId type) {
    std::vector<MemberRequirementTag> reqs;
    const TypeId t = (type == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().identityOf(type, TypeIdentityScope::kCanonical);
    if (t == INVALID_TYPE_ID) {
        return reqs;
    }
    if (const std::vector<TupleElementData>* fields = reg.store().fieldsOf(t)) {
        for (const TupleElementData& f : *fields) {
            if (f.name.empty()) {
                continue;
            }
            reqs.push_back(MemberRequirementTag{MemberRequirementKind::kField, f.name, getUnqualifiedType(f.type.getTypeId())});
        }
    }
    for (const BaseClass& base : reg.store().basesOf(t)) {
        const TypeId bc = (base.type == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().identityOf(base.type, TypeIdentityScope::kCanonical);
        if (bc != INVALID_TYPE_ID && bc != t) {
            for (MemberRequirementTag& r : fieldRequirementsOfType(reg, bc)) {
                reqs.push_back(std::move(r));
            }
        }
    }
    return reqs;
}

} // namespace bound_detail

/// ЕДИНЫЙ проектор «образец -> требования»: ПРЕДМЕТ задаёт ветка/оператор ([fact.owner]/[fact.single-derivation] — одно вычисление
/// требований на все потребители: выражения, границы/наборы, вид границы). Литеральный образец — уже
/// готовый набор требований (`RequirementTypeData`), он возвращается как есть.
/// ЕДИНСТВЕННЫЙ публичный вход к вычислению требований; вид-специфичные функции — внутренние.
[[nodiscard]] inline std::vector<MemberRequirementTag> memberRequirementsOfPattern(const TypeReadModel& reg, TypeId pattern, BoundRelation relation) {
    const TypeId pat = reg.store().desugaredTypeId(pattern);
    if (const auto* requirement = reg.store().getTypeDataAs<RequirementTypeData>(pat)) {
        // Литеральный образец задаёт требования к ПОЛЯМ; интерфейсные глифы принимают только класс-образец.
        EXPECT(relation == BoundRelation::kFields && "a member-list requirement is a field pattern");
        return requirement->shape.members;
    }
    if (relation == BoundRelation::kFields) {
        return bound_detail::fieldRequirementsOfType(reg, pat);
    }
    return bound_detail::memberRequirementsOfClass(reg, pat);
}

namespace bound_detail {

/// Системный интерфейс-core: маркер зарегистрирован ядром `types` ([type.role-in-typeid] — сравнение по TypeId
/// встроенного маркера допустимо). Пользовательские интерфейсы приходят из `.src` и сюда не попадают.
[[nodiscard]] inline bool isSystemInterface(const TypeReadModel& reg, TypeId pattern, std::string_view name) {
    const TypeId marker = reg.store().builtinIdByName(name);
    return marker != INVALID_TYPE_ID && reg.store().desugaredTypeId(pattern) == reg.store().desugaredTypeId(marker);
}

/// Кандидат предоставляет системный оператор: объявленный ЧЛЕН-оператор, INTRINSIC оператор языка
/// (владелец — `comparison_match.hpp`) либо объявленный (member/free) оператор из ТИП-КЛЮЧЕВОГО
/// индекса `MethodTable::providesTypeOperator` (scope-независимо, как lookup реализаций trait).
[[nodiscard]] inline bool candidateSatisfiesOperator(const TypeReadModel& reg, TypeId candidate, std::string_view dunder) {
    if (candidate == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId cand = reg.store().desugaredTypeId(candidate);
    const std::string name{dunder};
    const bool declared = reg.methods().findMethodInfo(cand, MethodKey{name, false, false}).has_value() ||
                          reg.methods().findMethodInfo(cand, MethodKey{name, true, false}).has_value();
    return declared || typeSatisfiesIntrinsicOperator(reg, cand, dunder) || reg.methods().providesTypeOperator(cand, dunder);
}

/// Имя члена — ВОЗМОЖНОСТЬ языка (оператор `_lt_`/`_eq_`, хеш `hash`): у встроенных типов её
/// предоставляет intrinsic-возможность, а не метод `MethodTable` ([type-param.bound-single-clause]). ЕДИНЫЙ предикат имени.
[[nodiscard]] inline bool isCapabilityMemberName(std::string_view name) noexcept {
    return op::isOperatorFunctionName(name) || name == kHashCapabilityMember;
}

/// Кандидат предоставляет член-возможность: групповая классификация встроенных ([type.role-in-typeid]-допустимо,
/// напр. хешируемость) ИЛИ объявленный member/free/intrinsic оператор языка. ЕДИНЫЙ
/// capability-предикат ([type-param.bound-single-clause]); второго правила нет.
[[nodiscard]] inline bool candidateSupportsCapabilityMember(const TypeReadModel& reg, TypeId candidate, std::string_view name) {
    if (candidate == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId cand = reg.store().desugaredTypeId(candidate);
    if (name == kHashCapabilityMember && typeIsBuiltinHashable(reg, cand)) {
        return true;
    }
    return candidateSatisfiesOperator(reg, cand, name);
}

} // namespace bound_detail

/// Кандидат свободной функции/расширения, лексически видимой в области объявления ограниченной
/// сущности ([call.scope-aware-bounds]): сигнатура (получатель — первый параметр) и trust-имя выбранной функции.
struct BoundFreeExtension {
    TypeId signature{INVALID_TYPE_ID};
    std::string qualifiedName;
};

/// Провайдер свободных функций/расширений из лексической области объявления ограниченной
/// сущности ([call.scope-aware-bounds]). `types` остаётся владельцем отношений/требований; кандидатов предоставляет
/// `semantic`, отфильтровывая по допустимой конверсии получателя ([call.single-resolver]).
struct BoundFreeExtensionProvider {
    void* ctx = nullptr;
    std::vector<BoundFreeExtension> (*candidates)(void* ctx, TypeId candidate, std::string_view memberName) = nullptr;
};

namespace bound_detail {

/// Сигнатура свободной функции `freeSig` (получатель — параметр 0) удовлетворяет
/// требованию-методу `required` (без неявного получателя): остальные параметры и возврат.
[[nodiscard]] inline bool freeExtensionRequirementMatch(const TypeReadModel& reg, TypeId freeSig, TypeId required, SignatureMatchMode mode) {
    const TypeId fs = reg.store().desugaredTypeId(freeSig);
    const TypeId rs = reg.store().desugaredTypeId(required);
    const auto* f = reg.store().getTypeDataAs<FunctionTypeData>(fs);
    const auto* r = reg.store().getTypeDataAs<FunctionTypeData>(rs);
    if (f == nullptr || r == nullptr || f->paramTypes.empty() || f->paramTypes.size() - 1 != r->paramTypes.size()) {
        return false;
    }
    if (mode == SignatureMatchMode::kExact) {
        for (std::size_t i = 0; i < r->paramTypes.size(); ++i) {
            if (getUnqualifiedType(f->paramTypes[i + 1]) != getUnqualifiedType(r->paramTypes[i])) {
                return false;
            }
        }
        return getUnqualifiedType(f->returnType) == getUnqualifiedType(r->returnType);
    }
    for (std::size_t i = 0; i < r->paramTypes.size(); ++i) {
        if (!isSubtypeOf(reg, getUnqualifiedType(r->paramTypes[i]), getUnqualifiedType(f->paramTypes[i + 1]))) {
            return false;
        }
    }
    return isSubtypeOf(reg, getUnqualifiedType(f->returnType), getUnqualifiedType(r->returnType));
}

} // namespace bound_detail

/// ПРИЧИНА несоответствия набору ТРЕБОВАНИЙ (`nullopt` — совместим, иначе первое невыполненное).
/// ЕДИНСТВЕННАЯ реализация предиката `~~`. ВИД члена СТРОГИЙ: поле не удовлетворяется одноимённым
/// методом и наоборот — диагностика называет вид и причину.
[[nodiscard]] inline std::optional<std::string> structuralMismatchTo(const TypeReadModel& reg, TypeId candidate, std::span<const MemberRequirementTag> members,
                                                                     std::string_view patternLabel, bound_detail::SignatureMatchMode mode,
                                                                     const BoundFreeExtensionProvider* freeExtensions) {
    const TypeId cand = reg.store().desugaredTypeId(candidate);
    if (cand == INVALID_TYPE_ID) {
        return std::string("invalid type in a structural bound check");
    }
    const std::string candName{reg.printer().typeNameOf(cand)};
    const std::string label{patternLabel};
    for (const MemberRequirementTag& member : members) {
        if (member.kind == MemberRequirementKind::kField) {
            const QualType field = reg.store().findField(cand, member.name);
            if (!field.isValid()) {
                // Строгий вид: одноимённый МЕТОД требование поля не удовлетворяет.
                if (reg.methods().findMethodInfo(cand, MethodKey{member.name, false, false}).has_value()) {
                    return "field '" + member.name + "' is required, but the candidate provides only a method with that name (" + label + ")";
                }
                return "type '" + candName + "' does not contain field '" + member.name + "' required by " + label;
            }
            if (member.type != INVALID_TYPE_ID && getUnqualifiedType(field.getTypeId()) != getUnqualifiedType(member.type)) {
                return "field '" + member.name + "' of type '" + candName + "' has a type incompatible with " + label;
            }
            continue;
        }
        const MethodKey want{member.name, member.isConst, member.isStatic};
        // ЧЛЕН-возможность (оператор `_lt_`/`_eq_`, хеш `hash`): у встроенных типов её даёт
        // intrinsic/групповая классификация (не метод `MethodTable`) — проверяем единым
        // capability-предикатом владельца ([type-param.bound-single-clause]). Объявленный метод/оператор — общий путь ниже.
        if (bound_detail::isCapabilityMemberName(member.name) && bound_detail::candidateSupportsCapabilityMember(reg, cand, member.name)) {
            continue;
        }
        const std::optional<MethodRef> candidateMethod = reg.methods().findMethodInfo(cand, want);
        // `findMethodInfo` может вернуть одноимённый метод с ДРУГОЙ cv/static-формой (fallback).
        // Для ТРЕБОВАНИЯ вид члена строгий: флаги обязаны совпасть точно, иначе член не найден.
        const bool sameShape = candidateMethod.has_value() && candidateMethod->key.isConst == want.isConst && candidateMethod->key.isStatic == want.isStatic;
        bool satisfied = false;
        if (sameShape && member.type != INVALID_TYPE_ID) {
            for (const CallableOverload& entry : candidateMethod->entries) {
                const bool ok = (mode == bound_detail::SignatureMatchMode::kExact) ? bound_detail::sameSignatureShape(reg, entry.signature, member.type)
                                                                                   : bound_detail::signatureCompatible(reg, entry.signature, member.type);
                if (ok) {
                    satisfied = true;
                    break;
                }
            }
        }
        // [call.scope-aware-bounds]: требование-метод может быть обеспечено свободной функцией/расширением, лексически
        // видимой в области объявления ограниченной сущности (получатель — первый параметр).
        if (!satisfied && freeExtensions != nullptr && freeExtensions->candidates != nullptr && member.type != INVALID_TYPE_ID) {
            const std::vector<BoundFreeExtension> free = freeExtensions->candidates(freeExtensions->ctx, cand, member.name);
            for (const BoundFreeExtension& candidate : free) {
                if (bound_detail::freeExtensionRequirementMatch(reg, candidate.signature, member.type, mode)) {
                    satisfied = true;
                    break;
                }
            }
        }
        if (!satisfied) {
            if (candidateMethod.has_value() && !sameShape) {
                return "method '" + member.name + "' is required with other cv/static qualifiers (" + label + ")";
            }
            if (!candidateMethod.has_value() && reg.store().findField(cand, member.name).isValid()) {
                return "method '" + member.name + "' is required, but the candidate provides only a field with that name (" + label + ")";
            }
            return "type '" + candName + "' does not contain method '" + member.name + "' required by " + label;
        }
    }
    return std::nullopt;
}

namespace bound_detail {
/// ПРИЧИНА несоответствия образцу-ТИПУ по ПРЕДМЕТУ ветки/оператора: `kFields` — поля образца,
/// `kIface*` — его публичные методы (см. memberRequirementsOfPattern). ЕДИНСТВЕННЫЙ вход для
/// границ/наборов; выражения используют тот же проектор.
[[nodiscard]] inline std::optional<std::string> structuralMismatch(const TypeReadModel& reg, TypeId candidate, TypeId pattern, BoundRelation relation,
                                                                   SignatureMatchMode mode, const BoundFreeExtensionProvider* freeExtensions) {
    const TypeId pat = reg.store().desugaredTypeId(pattern);
    if (pat == INVALID_TYPE_ID || candidate == INVALID_TYPE_ID) {
        return std::string("invalid type in a structural bound check");
    }
    // СИСТЕМНЫЙ интерфейс-core: требование — наличие intrinsic/объявленного оператора (ядро знает
    // стандартные интерфейсы как встроенные); сравнение — тем же общим путём, без перечисления типов.
    if (isSystemInterface(reg, pat, type_category::IComparable)) {
        if (candidateSatisfiesOperator(reg, candidate, "_lt_")) {
            return std::nullopt;
        }
        return "type '" + std::string(reg.printer().typeNameOf(reg.store().desugaredTypeId(candidate))) +
               "' does not support comparison required by interface 'IComparable'";
    }
    if (isSystemInterface(reg, pat, type_category::IEquatable)) {
        if (candidateSatisfiesOperator(reg, candidate, "_eq_")) {
            return std::nullopt;
        }
        return "type '" + std::string(reg.printer().typeNameOf(reg.store().desugaredTypeId(candidate))) +
               "' does not support equality required by interface 'IEquatable'";
    }
    const std::string patName{reg.printer().typeNameOf(pat)};
    const std::vector<MemberRequirementTag> members = memberRequirementsOfPattern(reg, pat, relation);
    const std::string label = reg.store().getTypeDataAs<RequirementTypeData>(pat) != nullptr ? "the structural pattern" : "structural bound '" + patName + "'";
    return structuralMismatchTo(reg, candidate, members, label, mode, freeExtensions);
}
} // namespace bound_detail

/// Точное соответствие набора ЧЛЕНОВ (строгая форма `~~~`/`<~~`): у кандидата РОВНО тот набор, что
/// объявлен требованиями. Требование «поле без типа» (`type==INVALID`) — wildcard по типу; перегрузки
/// методов учитываются как мультимножество; ВИД члена строгий (поле ≠ метод). Candidate и pattern —
/// ОДИН предмет (поля либо методы) — обеспечивает вызывающий.
[[nodiscard]] inline bool memberSetSatisfiesStrict(const TypeReadModel& reg, std::span<const MemberRequirementTag> candidate,
                                                   std::span<const MemberRequirementTag> pattern) {
    if (candidate.size() != pattern.size()) {
        return false;
    }
    std::vector<bool> used(candidate.size(), false);
    for (const MemberRequirementTag& want : pattern) {
        bool found = false;
        for (std::size_t i = 0; i < candidate.size(); ++i) {
            if (used[i]) {
                continue;
            }
            const MemberRequirementTag& c = candidate[i];
            if (c.kind != want.kind || c.name != want.name || c.isConst != want.isConst || c.isStatic != want.isStatic) {
                continue;
            }
            if (want.type != INVALID_TYPE_ID && getUnqualifiedType(c.type) != getUnqualifiedType(want.type)) {
                continue;
            }
            used[i] = true;
            found = true;
            break;
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

/// Отношение ПРОВЕРКИ (предикат × сила) операторов выражений и `match`. Отличается от
/// `BoundRelation` наличием строгой полевой формы (`~~~`), которая в границах/наборах запрещена.
enum class TypeRelation : std::uint8_t {
    kNominal = 0,
    kFieldsLoose = 1,
    kFieldsStrict = 2,
    kIfaceLoose = 3,
    kIfaceStrict = 4,
};

constexpr bool isFieldsRelation(TypeRelation relation) noexcept {
    return relation == TypeRelation::kFieldsLoose || relation == TypeRelation::kFieldsStrict;
}

constexpr bool isInterfaceRelation(TypeRelation relation) noexcept {
    return relation == TypeRelation::kIfaceLoose || relation == TypeRelation::kIfaceStrict;
}

/// ЕДИНСТВЕННОЕ отображение глифа проверки типа в отношение. Выражения (`BinaryOp`) и `match`
/// (`MatchOp`) передают сюда `binaryOpSpelling`/`matchOpSpelling`; второго switch по операторам нет.
[[nodiscard]] inline TypeRelation typeRelationOfGlyph(std::string_view glyph) {
    if (glyph == spell::kTypeInherits) {
        return TypeRelation::kNominal;
    }
    if (glyph == spell::kTypeFields) {
        return TypeRelation::kFieldsLoose;
    }
    if (glyph == spell::kTypeFieldsStrict) {
        return TypeRelation::kFieldsStrict;
    }
    if (glyph == spell::kTypeIface) {
        return TypeRelation::kIfaceLoose;
    }
    if (glyph == spell::kTypeIfaceStrict) {
        return TypeRelation::kIfaceStrict;
    }
    FAULT("typeRelationOfGlyph: '{}' is not a type-check operator", glyph);
}

/// Результат проверки отношения:
/// - `holds` — статический ответ «предикат выполнен»;
/// - `dynamicTypePossible` — у статического типа может быть производный/native-объект,
///   поэтому отрицательный статический ответ не окончателен;
/// - `runtimeMayDiffer` — `holds == false` и `dynamicTypePossible` (кандидат на рантайм-проверку);
/// - `patternRequirementsEmpty` — образец не требует ни одного члена (вакуумный образец);
/// - `mismatchReason` — первая несогласованная часть (для диагностик/рантайма).
struct TypeRelationCheck {
    bool holds{false};
    bool dynamicTypePossible{false};
    bool runtimeMayDiffer{false};
    bool patternRequirementsEmpty{false};
    std::optional<std::string> mismatchReason;
};

/// Нужна ли РАНТАЙМ-проверка типа: native/builtin C++-классы (их полиморфизм и члены не видны в
/// MethodTable) и trust-классы с @[virtual@]. Для них статический ответ «не подтип» может быть
/// неверным (объект производного типа); статический ответ «подтип» верен всегда.
[[nodiscard]] inline bool needsRuntimeTypeCheck(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canon = reg.store().desugaredTypeId(type);
    if (isRuntimePolymorphicGroup(typeGroupOf(canon)) || reg.store().isNativeTemplateType(canon)) {
        return true;
    }
    for (const MethodKey& key : reg.methods().methodKeysOf(canon)) {
        const std::optional<MethodRef> ref = reg.methods().findMethodInfo(canon, key);
        if (!ref.has_value()) {
            continue;
        }
        for (const CallableOverload& entry : ref->entries) {
            if (entry.isVirtual) {
                return true;
            }
        }
    }
    return false;
}

/// ЕДИНСТВЕННЫЙ предикат отношения по готовому набору ТРЕБОВАНИЙ образца. Нужен и для
/// образца-ТИПА (требования строит `memberRequirementsOfPattern`), и для литерального
/// словаря-образца (`~~ ( n: Int32, )`), где TypeId образца нет. `relation` — только поля/интерфейс.
[[nodiscard]] inline TypeRelationCheck evaluateTypeRelationWithRequirements(const TypeReadModel& reg, TypeId candidate,
                                                                            std::span<const MemberRequirementTag> patternRequirements, TypeRelation relation,
                                                                            std::string_view patternLabel, const BoundFreeExtensionProvider* freeExtensions) {
    TypeRelationCheck out;
    if (candidate == INVALID_TYPE_ID) {
        out.mismatchReason = "invalid type in a type relation check";
        return out;
    }
    EXPECT((isFieldsRelation(relation) || isInterfaceRelation(relation)) && "a member-set relation is required");
    const TypeId cand = reg.store().desugaredTypeId(candidate);
    out.dynamicTypePossible = needsRuntimeTypeCheck(reg, cand);
    out.patternRequirementsEmpty = patternRequirements.empty();
    if (isFieldsRelation(relation)) {
        if (relation == TypeRelation::kFieldsLoose && patternRequirements.empty()) {
            // Пустой образец «нет требований» (`,`-пустой словарь / тип без полей): нестрогая полевая
            // проверка вакуумно истинна для ЛЮБОГО кандидата (в т.ч. не-record и стёртого `Any`).
            out.holds = true;
            return out;
        }
        if (reg.store().fieldsOf(cand) == nullptr) {
            // LHS — не record: пустой строгий образец истинен только для словаря (литеральный путь).
            out.holds = patternRequirements.empty() && typeGroupOf(cand) == Group::kDicts;
            if (!out.holds) {
                out.mismatchReason = "the candidate has no fields (structural field check)";
            }
            return out;
        }
        if (relation == TypeRelation::kFieldsStrict) {
            const std::vector<MemberRequirementTag> have = memberRequirementsOfPattern(reg, cand, BoundRelation::kFields);
            out.holds = memberSetSatisfiesStrict(reg, have, patternRequirements);
            if (!out.holds) {
                out.mismatchReason = "the candidate does not have exactly the required fields";
            }
        } else {
            out.mismatchReason = structuralMismatchTo(reg, cand, patternRequirements, patternLabel, bound_detail::SignatureMatchMode::kExact, freeExtensions);
            out.holds = !out.mismatchReason.has_value();
        }
        return out;
    }
    if (relation == TypeRelation::kIfaceStrict) {
        const std::vector<MemberRequirementTag> have = memberRequirementsOfPattern(reg, cand, BoundRelation::kIfaceStrict);
        out.holds = memberSetSatisfiesStrict(reg, have, patternRequirements);
        if (!out.holds) {
            out.mismatchReason = "the candidate does not have exactly the required methods";
        }
    } else {
        out.mismatchReason = structuralMismatchTo(reg, cand, patternRequirements, patternLabel, bound_detail::SignatureMatchMode::kCompatible, freeExtensions);
        out.holds = !out.mismatchReason.has_value();
    }
    out.runtimeMayDiffer = !out.holds && out.dynamicTypePossible;
    return out;
}

/// ЕДИНСТВЕННОЕ вычисление отношения «кандидат × образец-ТИП» для выражений и `match`.
/// Требования к членам берутся через `memberRequirementsOfPattern` ([fact.owner]/[fact.single-derivation]), подтип — через
/// `isSubtypeOf`; второго правила членства нет.
[[nodiscard]] inline TypeRelationCheck evaluateTypeRelation(const TypeReadModel& reg, TypeId candidate, TypeId pattern, TypeRelation relation,
                                                            const BoundFreeExtensionProvider* freeExtensions) {
    TypeRelationCheck out;
    if (candidate == INVALID_TYPE_ID || pattern == INVALID_TYPE_ID) {
        out.mismatchReason = "invalid type in a type relation check";
        return out;
    }
    const TypeId cand = reg.store().desugaredTypeId(candidate);
    const TypeId pat = reg.store().desugaredTypeId(pattern);
    // Набор-значение (variant): `~` сравнивает АЛЬТЕРНАТИВУ (индекс), а не значение. Образец
    // «совпадает», если он подтип одной из альтернатив; результат зависит от ТЕКУЩЕЙ альтернативы —
    // поэтому проверка рантайм (по индексу, БЕЗ RTTI). Структурные проверки на variant не поддержаны.
    if (typeGroupOf(cand) == Group::kTypeSets) {
        out.dynamicTypePossible = true;
        out.holds = false;
        if (relation != TypeRelation::kNominal) {
            out.mismatchReason = "structural type checks are not supported on a variant value";
            return out;
        }
        if (const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(cand); set != nullptr) {
            for (const TypeSetBranchData& branch : set->branches) {
                if (branch.relation == BoundRelation::kNominal && isSubtypeOf(reg, pat, branch.root)) {
                    out.runtimeMayDiffer = true;
                    return out;
                }
            }
        }
        out.mismatchReason = "type '" + std::string(reg.printer().typeNameOf(pat)) + "' is not an alternative of the variant '" +
                             std::string(reg.printer().typeNameOf(cand)) + "'";
        return out;
    }
    if (relation == TypeRelation::kNominal) {
        out.dynamicTypePossible = needsRuntimeTypeCheck(reg, cand);
        out.holds = isSubtypeOf(reg, cand, pat);
        out.runtimeMayDiffer = !out.holds && out.dynamicTypePossible;
        if (!out.holds) {
            out.mismatchReason =
                "type '" + std::string(reg.printer().typeNameOf(cand)) + "' is not a subtype of '" + std::string(reg.printer().typeNameOf(pat)) + "'";
        }
        return out;
    }
    const std::string name{reg.printer().typeNameOf(pat)};
    if (isFieldsRelation(relation)) {
        const std::vector<MemberRequirementTag> want = memberRequirementsOfPattern(reg, pat, BoundRelation::kFields);
        return evaluateTypeRelationWithRequirements(reg, cand, want, relation, "fields of '" + name + "'", freeExtensions);
    }
    // Интерфейс: требования образца — его публичные МЕТОДЫ; образец задан типом.
    const std::vector<MemberRequirementTag> want = memberRequirementsOfPattern(reg, pat, BoundRelation::kIfaceLoose);
    return evaluateTypeRelationWithRequirements(reg, cand, want, relation, "interface '" + name + "'", freeExtensions);
}

/// ПРИЧИНА нарушения границы параметра: `nullopt` — членство выполнено, иначе описание первого
/// невыполненного предиката (для диагностики вызова). ЕДИНСТВЕННАЯ реализация проверки:
/// `templateParamBoundSatisfied` — это отсутствие причины.
[[nodiscard]] inline std::optional<std::string> boundViolationReason(const TypeReadModel& reg, TypeId param, TypeId arg,
                                                                     const BoundFreeExtensionProvider* freeExtensions) {
    const TypeId p = reg.store().desugaredTypeId(param);
    const auto* tp = reg.store().getTypeDataAs<TemplateParamTypeData>(p);
    // Вызывается ТОЛЬКО для типового параметра (см. unifyTemplateType) — иное состояние контракта.
    EXPECT(tp != nullptr && "boundViolationReason: 'param' must be a template parameter type");
    if (tp->bound == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(tp->bound));
    EXPECT(set != nullptr && "boundViolationReason: bound must be a type set");
    const TypeId a = getUnqualifiedType(arg);
    std::optional<std::string> firstReason;
    for (const TypeSetBranchData& branch : set->branches) {
        // Ветка проверяется по СВОЕМУ отношению: номинал — подтип головного типа,
        // структурная — наличие всех публичных членов образца. ГРУППА `op (X, Y, …)` — конъюнкция:
        // кандидат обязан удовлетворить `root` И все `conjuncts` (тем же отношением) — ALL-pass.
        // Интерфейсная НЕСТРОГАЯ ветка принимает совместимые (приводимые) сигнатуры; прочие — точные.
        const auto mode =
            (branch.relation == BoundRelation::kIfaceLoose) ? bound_detail::SignatureMatchMode::kCompatible : bound_detail::SignatureMatchMode::kExact;
        bool branchSatisfied = true;
        const auto checkPattern = [&](TypeId pattern) {
            if (isStructuralRelation(branch.relation)) {
                if (std::optional<std::string> reason = bound_detail::structuralMismatch(reg, a, pattern, branch.relation, mode, freeExtensions)) {
                    if (!firstReason.has_value()) {
                        firstReason = std::move(reason);
                    }
                    branchSatisfied = false;
                }
            } else if (!isSubtypeOf(reg, a, pattern)) {
                if (!firstReason.has_value()) {
                    firstReason = "type '" + std::string(reg.printer().typeNameOf(a)) + "' is not a member of the type set bound";
                }
                branchSatisfied = false;
            }
        };
        checkPattern(branch.root);
        for (const TypeId conjunct : branch.conjuncts) {
            checkPattern(conjunct);
        }
        if (!branchSatisfied) {
            continue;
        }
        bool excluded = false;
        for (const TypeId e : branch.excluded) {
            if (isSubtypeOf(reg, a, e)) {
                excluded = true;
                if (!firstReason.has_value()) {
                    firstReason = "type '" + std::string(reg.printer().typeNameOf(a)) + "' is excluded from the type set bound";
                }
                break;
            }
        }
        if (!excluded) {
            return std::nullopt;
        }
    }
    return firstReason.value_or(std::string("argument type does not belong to the type set bound"));
}

/// Принимает ли граница параметра `param` конкретный тип `arg` (членство `arg ∈ Bound`). Параметр без
/// границы (INVALID bound) принимает любой тип. `param` — TypeId типового параметра.
[[nodiscard]] inline bool templateParamBoundSatisfied(const TypeReadModel& reg, TypeId param, TypeId arg, const BoundFreeExtensionProvider* freeExtensions) {
    return !boundViolationReason(reg, param, arg, freeExtensions).has_value();
}

/// Итог валидации типовых аргументов объявления шаблона (ЕДИНЫЙ вход для record- и native-шаблонов, [fact.single-derivation]).
struct TemplateArgValidation {
    enum class Kind : std::uint8_t { kOk, kArity, kBound };
    Kind kind = Kind::kOk;
    /// Для kArity — ожидаемое число аргументов (диагностика `SemanticTemplateExpects`).
    std::size_t expected = 0;
    /// Для kBound — причина нарушения границы (диагностика `SemanticArgumentDoesNotSatisfy`).
    std::string detail;
    [[nodiscard]] bool ok() const noexcept { return kind == Kind::kOk; }
};

/// ЕДИНЫЙ вход проверки типовых аргументов в точке инстанциации ([fact.owner]/[fact.single-derivation]): арность (с учётом объявленных
/// дефолтов — непрерывный хвост) и границы (`<T:Bound>`). `params` — объявленные типовые параметры;
/// `defaults` — выровненные дефолты (пусто → дефолтов нет); `hasPackArg` — присутствует pack-аргумент
/// (фиксированная арность не проверяется). Абстрактный аргумент (сам типовой параметр, generic-тело) и
/// НЕ-типовой параметр (value-NTTP) границе не проверяются: граница разрешается при конкретной инстанциации,
/// а value-NTTP границы не несёт. Второй процедуры «арность+границы» быть не должно ([fact.single-derivation]).
[[nodiscard]] inline TemplateArgValidation validateTemplateArgs(const TypeReadModel& reg, std::span<const TypeId> params, std::span<const TypeId> defaults,
                                                                std::span<const TypeId> args, bool hasPackArg,
                                                                const BoundFreeExtensionProvider* freeExtensions) {
    TemplateArgValidation result;
    // Обязательны только ВЕДУЩИЕ параметры (до первого дефолта); дефолты — непрерывный хвост.
    std::size_t requiredArgs = params.size();
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i < defaults.size() && defaults[i] != INVALID_TYPE_ID) {
            requiredArgs = i;
            break;
        }
    }
    if (!params.empty() && !hasPackArg && (args.size() < requiredArgs || args.size() > params.size())) {
        result.kind = TemplateArgValidation::Kind::kArity;
        result.expected = args.size() > params.size() ? params.size() : requiredArgs;
        return result;
    }
    if (params.empty() || hasPackArg) {
        return result;
    }
    for (std::size_t i = 0; i < args.size() && i < params.size(); ++i) {
        if (!reg.store().isTemplateParamType(reg.store().desugaredTypeId(params[i]))) {
            continue; // value-NTTP (`<N:Int32>`) границы не несёт
        }
        if (reg.store().isTemplateParamType(reg.store().desugaredTypeId(args[i]))) {
            continue; // абстрактный аргумент внутри generic-тела: граница проверяется при инстанциации
        }
        if (std::optional<std::string> reason = boundViolationReason(reg, params[i], args[i], freeExtensions)) {
            // Пользовательский функтор (Compare/Hash/KeyEq) в другом аргументе того же шаблона
            // задаёт контракт вместо требования к K (C++-семантика std::map/std::unordered_map):
            // вызов наличием operator() (системное имя `_call_`) снимает bound-проверку ключа.
            bool suppliedFunctor = false;
            for (std::size_t j = 0; j < args.size() && j < params.size(); ++j) {
                if (j == i || args[j] == INVALID_TYPE_ID) {
                    continue;
                }
                const TypeId cand = reg.store().desugaredTypeId(args[j]);
                if (reg.methods().findMethodInfo(cand, op::callFunctionName()).has_value()) {
                    suppliedFunctor = true;
                    break;
                }
            }
            if (suppliedFunctor) {
                continue;
            }
            result.kind = TemplateArgValidation::Kind::kBound;
            result.detail = std::move(*reason);
            return result;
        }
    }
    return result;
}

/// Типовой параметр, члены которого недоступны напрямую: несколько веток-ОБЪЕДИНЕНИЙ либо
/// единственная ветка с конъюнкцией (группа `op (X, Y, …)`) — единого источника членов нет, поэтому
/// доступ к членам через такую границу запрещён (для диагностик доступа).
[[nodiscard]] inline bool isUnionBoundParam(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const auto* tp = reg.store().getTypeDataAs<TemplateParamTypeData>(reg.store().desugaredTypeId(type));
    if (tp == nullptr || tp->bound == INVALID_TYPE_ID) {
        return false;
    }
    const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(tp->bound));
    if (set == nullptr) {
        return false;
    }
    return set->branches.size() > 1 || (set->branches.size() == 1 && !set->branches.front().conjuncts.empty());
}

/// Тип, от имени которого доступны ЧЛЕНЫ типового параметра (`<T:Base> x.v()`): для параметра с
/// одно-веточной границей — головной тип ветки (граница-класс); иначе (нет границы, много-веточный
/// набор) — сам тип. Это ВИД только для ПОИСКА членов/операторов: статический тип значения остаётся
/// параметром (кодоген эмитит `x.v()`, а не приведение к классу).
[[nodiscard]] inline TypeId boundViewOf(const TypeReadModel& reg, TypeId type) {
    if (type == INVALID_TYPE_ID) {
        return type;
    }
    const auto* tp = reg.store().getTypeDataAs<TemplateParamTypeData>(reg.store().desugaredTypeId(type));
    if (tp == nullptr || tp->bound == INVALID_TYPE_ID) {
        return type;
    }
    const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(tp->bound));
    if (set == nullptr || set->branches.size() != 1) {
        return type; // несколько цепочек: единого класса-границы для поиска членов нет
    }
    const TypeSetBranchData& branch = set->branches.front();
    if (!branch.conjuncts.empty()) {
        return type; // группа-конъюнкция: единого источника членов нет (ALL-pass по нескольким образцам)
    }
    if (isStructuralRelation(branch.relation)) {
        // Литеральный образец-ТРЕБОВАНИЕ (`<T ~~ ( n: Int32, )>`): вид — само требование (поиск ПОЛЕЙ).
        if (reg.store().getTypeDataAs<RequirementTypeData>(reg.store().desugaredTypeId(branch.root)) != nullptr) {
            return branch.root;
        }
        // Структурная граница-КЛАСС: требования берутся по ПРЕДМЕТУ ветки (поля/методы). Если требований
        // нет, вид на образец дал бы доступ к членам, которых тип-аргумент не обязан иметь (trust принял
        // бы, C++ — нет); валидатор такой образец отвергает.
        return memberRequirementsOfPattern(reg, branch.root, branch.relation).empty() ? type : branch.root;
    }
    return branch.root;
}

} // namespace trust
