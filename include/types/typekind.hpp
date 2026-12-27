#pragma once

#include "utils/error.hpp"
#include "trust/type_state.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace trust {

// ИНВАРИАНТ (двухосевая модель): RefType смешивает две независимые оси - ВЛАДЕНИЕ временем
// жизни (shared/weak/unique) и ДОСТУП к объекту (сырые `ref`/`ptr` против охраняемого доступа
// guarded-ссылки). Охраняемый доступ задаётся осями контракта (`RefAccessMode::kGuarded` /
// `RefGuardKind::kLocker`, `reference_contract.hpp`), а не видом ссылки: охранник — библиотечный
// тип (`trust::Locker<T>`). Сырые ссылки (ptr/ref/rref) и эксклюзивное владение локера
// не имеют (другая идеология - прямой доступ без guard'а). Null-безопасность - отдельная ось
// (контракт типа), а не guard-объект.
// ИНВАРИАНТ (одноуровневое пересечение в операторе): многоуровневая ссылочность как ТИП
// разрешена (каждый уровень - отдельно объявленный тип, напр. `shared<ptr<T>>`), НО
// пересечение нескольких уровней в ОДНОМ операторе/инструкции запрещено: каждый уровень
// обрабатывается отдельной операцией над отдельным типом (сначала один, потом следующий).
// Цепочечного `**` в одном выражении нет.

// `TypeKind` и сдвиги/маски битовых полей объявлены в общем заголовке контракта
// представления
// (`runtime/trust/type_state.hpp`); здесь повторных определений нет.
//   [0-7] Group | [8-15] Data | [16-19] RefType | [20-21] TypeClass | [22] SizeUnit |
//   [23] BuiltinFlag | [24] TrustFlag | [25] HasAttrsFlag | [26] PointeeConstFlag |
//   [27] TemplateFlag | [28-31] reserved
// HasAttrsFlag: признак «тип несёт атрибуты» (привязка к типу в реестре). Используется как
// fast-path-сигнал при сравнении типов: если у ОБОИХ типов флага нет, сравнение по TypeId
// (без реестра); если флаг есть хоть у одного - требуется доступ к TypeSystem
// (TypeSystem::typesEqual). Аналогичен kTrustFlag (семантический дифференциатор).

enum class SizeUnit : std::uint8_t {
    kBits = 0, // Data - в битах
    kBytes = 1 // Data - в байтах
};

constexpr TypeKind setBuiltinFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k | kTypeKindBuiltinFlagMask);
}

constexpr TypeKind clearBuiltinFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k & ~kTypeKindBuiltinFlagMask);
}
constexpr bool hasTrustFlag(TypeKind k) noexcept {
    return (k & kTypeKindTrustFlagMask) != 0;
}
constexpr TypeKind setTrustFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k | kTypeKindTrustFlagMask);
}
// HasAttrsFlag - признак «тип несёт атрибуты» (быстрый путь при сравнении типов).
constexpr bool hasAttrsFlag(TypeKind k) noexcept {
    return (k & kTypeKindAttrsFlagMask) != 0;
}
constexpr TypeKind setAttrsFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k | kTypeKindAttrsFlagMask);
}
// PointeeConstFlag (bit 26) — низкоуровневый const pointee (`const T*`): ЧАСТЬ identity (верхняя
// половина TypeKind), в отличие от top-level kConstFlag. Ставится на узел ссылки.
constexpr bool hasPointeeConstFlag(TypeKind k) noexcept {
    return (k & kTypeKindPointeeConstFlagMask) != 0;
}
constexpr TypeKind setPointeeConstFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k | kTypeKindPointeeConstFlagMask);
}
constexpr TypeKind clearPointeeConstFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k & ~kTypeKindPointeeConstFlagMask);
}

// X-macro: единый источник мнемонических имён вида ссылки (RefType): `(kind, имя, значение)`.
// Значения enum — в контракте представления (`trust/type_state.hpp`); C++-имена обёрток —
// целевые факты (`target::builtinRefCppSeed`, `TypeCppFacts`), в языковой модели их нет ([target.facts-owner]).
#define TRUST_REF_TYPE_TYPES(X) \
    X(kShared, "shared", 1)     \
    X(kWeak, "weak", 2)         \
    X(kUnique, "unique", 3)     \
    X(kPtr, "ptr", 4)           \
    X(kMptr, "mptr", 5)         \
    X(kRef, "ref", 6)           \
    X(kRref, "rref", 7)

// Недопустимое значение enum — внутренняя ошибка (FAULT), не строка-заглушка.
[[nodiscard]] inline std::string_view refTypeName(RefType r) {
    switch (r) {
#define TRUST_REF_TYPE_GEN_NAME(kind, name, value) \
    case RefType::kind:                            \
        return name;
        TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_GEN_NAME)
#undef TRUST_REF_TYPE_GEN_NAME
    }
    FAULT("unknown RefType value {}", static_cast<int>(r));
}

/// Диагностическая метка вида ссылки типа: имя вида либо "value" (вида ссылки нет).
[[nodiscard]] inline std::string_view refKindLabel(std::optional<RefType> r) {
    return r.has_value() ? refTypeName(*r) : std::string_view("value");
}

// Обратный маппинг строки → RefType. Неизвестное имя → std::nullopt (вызывающая
// сторона обязана выдать диагностику, см. AGENTS п.5: без тихого fallback).
[[nodiscard]] inline std::optional<RefType> refTypeFromString(std::string_view s) noexcept {
#define TRUST_REF_TYPE_GEN_MAP(kind, name, value) {name, RefType::kind},
    static constexpr std::pair<std::string_view, RefType> kRefTypeMap[] = {TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_GEN_MAP)};
#undef TRUST_REF_TYPE_GEN_MAP
    for (const auto& [n, k] : kRefTypeMap) {
        if (s == n) {
            return k;
        }
    }
    return std::nullopt;
}

// ЕДИНЫЙ источник отображения СИМВОЛИЧЕСКОГО маркера ссылочного типа (позиция декларации/типа)
// на вид ссылки (RefType). Маркер - текст ref-оператора, начинающийся с `&` (`&` → ref `T&`,
// `&!` → unique, `&*` → shared, `&?` → weak); вид ссылки задаётся У ТИПА (`x : &!Int32`) или
// у ПЕРЕМЕННОЙ при опущенном типе (`&! x := 5`). Маркеры композиционируются: `x : &* &! Int32`.
// В ВЫРАЖЕНИИ `&` - оператор address-of/reference (`T&`), `&?` - weak-наблюдатель ТОЛЬКО из shared,
// `*` - разыменование (см. syntax/grammar/SYNTAX.md). Зависимое представление задаётся только
// аннотацией `@[dependent@]`.
// Мнемоника: `&!` (`!` - «эксклюзивно») = эксклюзивное владение, `&*` (`*` - «много») =
// совместное владение, `&?` (`?` - «может истечь») = слабый наблюдатель.
//   ВАЖНО: короткие маркеры допустимы ТОЛЬКО внутри модуля; на границе API (экспортируемые
//   имена) используется исключительно явный атрибут @[reftype("...")@].
// Нативные (сырые) C++ виды `ptr`/`ref`/`rref` задаются ТОЛЬКО явным атрибутом
// `@[reftype("ptr"|"ref"|"rref")@]`. В выражении `&`/`*` - операторы.
// Добавление вида ссылки, имеющего маркер, - одна строка в таблице TRUST_REF_TYPE_SIGILS.
#define TRUST_REF_TYPE_SIGILS(X) \
    X(kUnique, "&!")             \
    X(kShared, "&*")             \
    X(kWeak, "&?")               \
    X(kRef, "&")
// Неизвестный маркер → std::nullopt (вызывающая сторона обязана выдать диагностику).
[[nodiscard]] inline std::optional<RefType> refTypeFromTypeSigil(std::string_view sigil) noexcept {
#define TRUST_REF_TYPE_SIGIL_GEN_MAP(kind, sigil_text) {sigil_text, RefType::kind},
    static constexpr std::pair<std::string_view, RefType> kRefTypeSigilMap[] = {TRUST_REF_TYPE_SIGILS(TRUST_REF_TYPE_SIGIL_GEN_MAP)};
#undef TRUST_REF_TYPE_SIGIL_GEN_MAP
    for (const auto& [s, k] : kRefTypeSigilMap) {
        if (sigil == s) {
            return k;
        }
    }
    return std::nullopt;
}

/// Маркер вида ссылки с необязательным суффиксом `^` (иммутабельность = КОНСТАНТНОСТЬ ЦЕЛИ).
/// `&!`→unique, `&*`→shared, `&?`→weak, `&`→ссылка `T&` (`ref`, REFType.md §15.3); `^`-форма
/// (`&*^`, `&!^`, `&?^`) даёт `const=true` (pointee получает const). Единственный разборщик
/// `^`-суффиксных маркеров (второй перечень запрещён).
struct RefSigil {
    RefType kind;
    bool isConst;
};
[[nodiscard]] inline std::optional<RefSigil> refSigilOf(std::string_view sigil) noexcept {
    bool isConst = false;
    if (!sigil.empty() && sigil.back() == '^') {
        isConst = true;
        sigil.remove_suffix(1);
    }
    const auto kind = refTypeFromTypeSigil(sigil);
    if (!kind.has_value()) {
        return std::nullopt;
    }
    return RefSigil{*kind, isConst};
}
/// Ось владения временем жизни (контракт ссылки). Единственный перечень осей — X-macro ниже:
/// строка задаёт имя для `@[ref_contract(<ownership>)@]`, ось-класс `RefAxis` и группировку видов.
enum class RefAxis : uint8_t {
    Value = 0,  ///< вида ссылки нет (значение)
    Shared = 1, ///< совместное владение (shared-ось; weak строится из shared)
    Unique = 2, ///< эксклюзивное владение (unique-ось)
    Native = 3, ///< невладеющие view: сырые ptr/ref/rref и указатель на член mptr
};

#define TRUST_REF_OWNERSHIP_TABLE(X) \
    X(kValue, "value", Value)        \
    X(kUnique, "unique", Unique)     \
    X(kShared, "shared", Shared)     \
    X(kWeak, "weak", Shared)         \
    X(kRawPtr, "raw", Native)        \
    X(kNativeRef, "ref", Native)     \
    X(kMemberPtr, "member", Native)  \
    X(kIntrusive, "intrusive", Native)

/// Ось владения временем жизни ссылочного вида/контракта (единственный перечень — таблица выше).
enum class RefOwnership : std::uint8_t {
#define TRUST_REF_OWNERSHIP_ENUM(kind, name, axis) kind,
    TRUST_REF_OWNERSHIP_TABLE(TRUST_REF_OWNERSHIP_ENUM)
#undef TRUST_REF_OWNERSHIP_ENUM
};

[[nodiscard]] constexpr RefAxis refAxisOf(RefOwnership o) noexcept {
    switch (o) {
#define TRUST_REF_OWNERSHIP_AXIS_CASE(kind, name, axis) \
    case RefOwnership::kind:                            \
        return RefAxis::axis;
        TRUST_REF_OWNERSHIP_TABLE(TRUST_REF_OWNERSHIP_AXIS_CASE)
#undef TRUST_REF_OWNERSHIP_AXIS_CASE
    }
    std::unreachable();
}

/// Единственная проекция `RefType → RefOwnership` (второй классификации видов нет).
#define TRUST_REF_TYPE_OWNERSHIPS(X) \
    X(kShared, kShared)              \
    X(kWeak, kWeak)                  \
    X(kUnique, kUnique)              \
    X(kPtr, kRawPtr)                 \
    X(kMptr, kMemberPtr)             \
    X(kRef, kNativeRef)              \
    X(kRref, kNativeRef)

[[nodiscard]] constexpr RefOwnership refOwnershipOf(RefType r) noexcept {
    switch (r) {
#define TRUST_REF_TYPE_OWNERSHIP_CASE(kind, ownership) \
    case RefType::kind:                                \
        return RefOwnership::ownership;
        TRUST_REF_TYPE_OWNERSHIPS(TRUST_REF_TYPE_OWNERSHIP_CASE)
#undef TRUST_REF_TYPE_OWNERSHIP_CASE
    }
    std::unreachable(); // switch покрывает все значения RefType
}

/// Ось вида ссылки (производная от владения): `Value` — для типа без вида.
[[nodiscard]] constexpr RefAxis refAxisOf(RefType r) noexcept {
    return refAxisOf(refOwnershipOf(r));
}

/// Разбор имени оси владения для `@[ref_contract(...)@]`; неизвестное → nullopt (без fallback).
[[nodiscard]] inline std::optional<RefOwnership> refOwnershipFromString(std::string_view name) noexcept {
#define TRUST_REF_OWNERSHIP_FROM_STRING_GEN(kind, text, axis) {text, RefOwnership::kind},
    static constexpr std::pair<std::string_view, RefOwnership> kOwnershipMap[] = {TRUST_REF_OWNERSHIP_TABLE(TRUST_REF_OWNERSHIP_FROM_STRING_GEN)};
#undef TRUST_REF_OWNERSHIP_FROM_STRING_GEN
    for (const auto& [text, ownership] : kOwnershipMap) {
        if (name == text) {
            return ownership;
        }
    }
    return std::nullopt;
}

/// true для НЕВЛАДЕЮЩИХ view: сырые ptr/ref/rref (mptr — отдельная форма, не view).
[[nodiscard]] constexpr bool isViewRefKind(RefType r) noexcept {
    const RefOwnership o = refOwnershipOf(r);
    return o == RefOwnership::kRawPtr || o == RefOwnership::kNativeRef;
}

/// `ref` (`T&`) — нативная lvalue-ссылка C++; `rref` (`T&&`) сюда НЕ входит (rvalue-привязка).
[[nodiscard]] constexpr bool isLvalueNativeRefKind(RefType r) noexcept {
    return r == RefType::kRef;
}

/// true для видов, чей C++-носитель — тривиальный объектный тип (сырой/member-указатель):
/// допустимы как POD-член; владеющие обёртки и ссылки нетривиальны.
[[nodiscard]] constexpr bool isTrivialRefKind(RefType r) noexcept {
    const RefOwnership o = refOwnershipOf(r);
    return o == RefOwnership::kRawPtr || o == RefOwnership::kMemberPtr;
}

/// true для УМНЫХ (владеющих) видов: оси Shared/Unique.
[[nodiscard]] constexpr bool isSmartRefKind(RefType r) noexcept {
    const RefOwnership o = refOwnershipOf(r);
    return o == RefOwnership::kShared || o == RefOwnership::kWeak || o == RefOwnership::kUnique;
}

/// true для видов, имеющих КОРОТКИЙ символический маркер (`&`/`&!`/`&*`/`&?`). Единственный
/// источник — таблица `TRUST_REF_TYPE_SIGILS` (второй перечень маркеров запрещён). На границе API
/// (экспортируемые имена) короткие маркеры запрещены: только явный `@[reftype("...")@]`.
[[nodiscard]] constexpr bool hasShortRefMarker(RefType r) noexcept {
    constexpr RefType kSigilKinds[] = {
#define TRUST_REF_TYPE_SIGIL_KIND(kind, sigil) RefType::kind,
        TRUST_REF_TYPE_SIGILS(TRUST_REF_TYPE_SIGIL_KIND)
#undef TRUST_REF_TYPE_SIGIL_KIND
    };
    for (const RefType k : kSigilKinds) {
        if (k == r) {
            return true;
        }
    }
    return false;
}

/// Совместимость ЗАЯВЛЕННОГО вида (атрибут/маркер) с ФАКТИЧЕСКИМ видом носителя:
/// носитель без вида (`nullopt`) совместим с любым (вид будет применён); иначе виды обязаны совпадать.
[[nodiscard]] constexpr bool refKindCompatible(RefType declared, std::optional<RefType> actual) noexcept {
    return !actual.has_value() || *actual == declared;
}

// Все виды `RefType` поддержаны семантикой и кодогенерацией; неизвестное имя вида отвергает
// `refTypeFromString` (без тихого fallback).

constexpr TypeKind makeTypeKind(Group group, uint8_t data, TypeClass tc = TypeClass::kTrivial, std::optional<RefType> ref = std::nullopt,
                                SizeUnit su = SizeUnit::kBits) noexcept {
    const auto base = static_cast<uint32_t>(makeGroupTypeKind(group, data));
    const uint32_t refBits = ref.has_value() ? (static_cast<uint32_t>(*ref) << kTypeKindRefTypeShift) : 0u;
    const auto raw = base | refBits | typeClassBits(tc) | (static_cast<uint32_t>(su) << kTypeKindSizeUnitShift);
    return static_cast<TypeKind>(raw);
}

constexpr Group typeGroupOf(TypeKind k) noexcept {
    return static_cast<Group>(static_cast<uint32_t>(k) & kTypeKindGroupMask);
}

constexpr uint8_t typeDataOf(TypeKind k) noexcept {
    return static_cast<uint8_t>((static_cast<uint32_t>(k) & kTypeKindDataMask) >> kTypeKindDataShift);
}

/// Вид ссылки типа. Поле `0` — «ссылки нет» (`std::nullopt`); коды вне перечисления — внутренняя
/// ошибка представления (FAULT, fail-closed). Единый источник обратного маппинга кода — X-macro.
[[nodiscard]] constexpr std::optional<RefType> typeRefOf(TypeKind k) noexcept {
    const auto code = (static_cast<uint32_t>(k) & kTypeKindRefTypeMask) >> kTypeKindRefTypeShift;
    if (code == 0) {
        return std::nullopt; // вида ссылки нет: значение
    }
#define TRUST_REF_TYPE_FROM_CODE(kind, name, value)   \
    if (code == static_cast<uint32_t>(RefType::kind)) \
        return RefType::kind;
    TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_FROM_CODE)
#undef TRUST_REF_TYPE_FROM_CODE
    FAULT("invalid RefType code {} in TypeKind", code);
}

constexpr TypeClass typeClassOf(TypeKind k) noexcept {
    return static_cast<TypeClass>((static_cast<uint32_t>(k) & kTypeKindClassMask) >> kTypeKindClassShift);
}

constexpr SizeUnit typeSizeUnitOf(TypeKind k) noexcept {
    return static_cast<SizeUnit>((static_cast<uint32_t>(k) & kTypeKindSizeUnitMask) >> kTypeKindSizeUnitShift);
}

/// Заменить вид ссылки типа; `std::nullopt` — снять вид (тип-значение).
constexpr TypeKind withRefType(TypeKind k, std::optional<RefType> ref) noexcept {
    const uint32_t refBits = ref.has_value() ? (static_cast<uint32_t>(*ref) << kTypeKindRefTypeShift) : 0u;
    auto raw = (static_cast<uint32_t>(k) & ~kTypeKindRefTypeMask) | refBits;
    return static_cast<TypeKind>(raw);
}

// Data != 0 → builtin concrete type (can be stored as value)
constexpr bool isBuiltinConcrete(TypeKind k) noexcept {
    return typeDataOf(k) != 0;
}

} // namespace trust