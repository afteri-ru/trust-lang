#pragma once

#include "utils/error.hpp"
#include "trust/type_state.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

namespace trust {

// ИНВАРИАНТ (двухосевая модель): RefType смешивает две независимые оси - ВЛАДЕНИЕ временем
// жизни (value/shared/weak/unique) и ДОСТУП к объекту (сырой `&`/`*` против охраняемого
// `locker`). `kLocker` - охраняемый доступ ТОЛЬКО к reference-wrapper (trust::Shared/Weak,
// результат lock()/lock_const()); сырые ссылки (ptr/ref/rref) и эксклюзивное владение локера
// не имеют (другая идеология - прямой доступ без guard'а). Null-безопасность - отдельная ось
// (контракт типа), а не guard-объект.
// ИНВАРИАНТ (одноуровневое пересечение в операторе): многоуровневая ссылочность как ТИП
// разрешена (каждый уровень - отдельно объявленный тип, напр. `Locker<Locker<T>>`), НО
// пересечение нескольких уровней в ОДНОМ операторе/инструкции запрещено: каждый уровень
// обрабатывается отдельной операцией над отдельным типом (сначала один, потом следующий).
// Цепочечного `**`/`ref.lock().lock()` в одном выражении нет.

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

// X-macro: единый источник для вида ссылки (RefType). Каждая запись несёт:
//   (kind, мнемоническое имя, значение бита, C++-имя шаблона-обёртки).
// Мнемоническое имя используется в `@[reftype("...")@]` и диагностике; C++-имя обёртки
// (trust::Shared / trust::Weak / trust::Locker / trust::Unique) - в кодогенерации
// (CppTypeRenderer / TypeNameResolver::wrapRefKind), чтобы НЕ хардкодить имя класса вручную.
// Для не-обёрточных видов (value/ptr/mptr/ref/rref/ptrptr) C++-имя шаблона пустое.
#define TRUST_REF_TYPE_TYPES(X)              \
    X(kValue, "value", 0, /*cpp*/ "")        \
    X(kShared, "shared", 1, "trust::Shared") \
    X(kWeak, "weak", 2, "trust::Weak")       \
    X(kUnique, "unique", 3, "trust::Unique") \
    X(kPtr, "ptr", 4, /*cpp*/ "")            \
    X(kMptr, "mptr", 5, /*cpp*/ "")          \
    X(kRef, "ref", 6, /*cpp*/ "")            \
    X(kRref, "rref", 7, /*cpp*/ "")          \
    X(kPtrPtr, "ptrptr", 8, /*cpp*/ "")      \
    X(kLocker, "locker", 9, "trust::Locker") \
    X(kDependent, "dependent", 10, /*cpp*/ "")

enum class RefType : uint8_t {
#define TRUST_REF_TYPE_GEN_ENUM(kind, name, value, cpp) kind = value,
    TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_GEN_ENUM)
#undef TRUST_REF_TYPE_GEN_ENUM
};

// Недопустимое значение enum — внутренняя ошибка (FAULT), не строка-заглушка.
[[nodiscard]] inline std::string_view refTypeName(RefType r) {
    switch (r) {
#define TRUST_REF_TYPE_GEN_NAME(kind, name, value, cpp) \
    case RefType::kind:                                 \
        return name;
        TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_GEN_NAME)
#undef TRUST_REF_TYPE_GEN_NAME
    }
    FAULT("unknown RefType value {}", static_cast<int>(r));
}

// Пустая строка — валидный результат для value/ptr/ref/...; недопустимое значение — FAULT.
[[nodiscard]] inline std::string_view refTypeCppTemplateName(RefType r) {
    switch (r) {
#define TRUST_REF_TYPE_GEN_CPP(kind, name, value, cpp) \
    case RefType::kind:                                \
        return cpp;
        TRUST_REF_TYPE_TYPES(TRUST_REF_TYPE_GEN_CPP)
#undef TRUST_REF_TYPE_GEN_CPP
    }
    FAULT("unknown RefType value {}", static_cast<int>(r));
}

// Обратный маппинг строки → RefType. Неизвестное имя → std::nullopt (вызывающая
// сторона обязана выдать диагностику, см. AGENTS п.5: без тихого fallback).
[[nodiscard]] inline std::optional<RefType> refTypeFromString(std::string_view s) noexcept {
#define TRUST_REF_TYPE_GEN_MAP(kind, name, value, cpp) {name, RefType::kind},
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
// на вид ссылки (RefType). Маркер - текст ref-оператора, который всегда начинается с `&`
// (`&!` → unique, `&*` → shared, `&?` → weak); вид ссылки задаётся У ТИПА (`x : &!Int32`) или
// у ПЕРЕМЕННОЙ при опущенном типе (`&! x := 5`). Одиночный `&` здесь - МАРКЕР вида `dependent`
// (`x : &Int32` / `& x := ...`); в ВЫРАЖЕНИИ `&` - оператор address-of/borrow (`dependent` из
// любого lvalue, включая shared-хендл), `&?` - weak-наблюдатель ТОЛЬКО из shared, `*` - разыменование
// (см. syntax/grammar/SYNTAX.md).
// Мнемоника: `&!` (`!` - «эксклюзивно») = эксклюзивное владение, `&*` (`*` - «много») =
// совместное владение, `&?` (`?` - «может истечь») = слабый наблюдатель.
//   ВАЖНО: короткие маркеры допустимы ТОЛЬКО внутри модуля; на границе API (экспортируемые
//   имена) используется исключительно явный атрибут @[reftype("...")@].
// Нативные (сырые) C++ виды `ptr`/`ref` (переходная ось совместимости) задаются ТОЛЬКО явным
// атрибутом `@[reftype("ptr"|"ref")@]`; краткая символьная нотация `%&`/`%*` УДАЛЕНА. В выражении
// `&`/`*` - операторы (см. syntax/grammar/SYNTAX.md).
// Добавление вида ссылки, имеющего маркер, - одна строка в таблице TRUST_REF_TYPE_SIGILS.
#define TRUST_REF_TYPE_SIGILS(X) \
    X(kUnique, "&!")             \
    X(kShared, "&*")             \
    X(kWeak, "&?")               \
    X(kDependent, "&")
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
/// `&!`→unique, `&*`→shared, `&?`→weak, `&`→dependent (REFType.md §15.3); `^`-форма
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
/// true для НАТИВНЫХ (сырых C++) видов: `ptr`/`ref`/`rref`/`ptrptr`.
/// `dependent` — безопасный символический заём (`&`), НЕ сырой вид: он не входит в Native-контракт
/// (NR1–NR4) и не даёт `-Wnative-ref`; см. `isViewRefKind`.
[[nodiscard]] constexpr bool isNativeRefKind(RefType r) noexcept {
    return r == RefType::kPtr || r == RefType::kRef || r == RefType::kRref || r == RefType::kPtrPtr;
}

/// true для НЕВЛАДЕЮЩИХ view: нативные сырые (`ptr`/`ref`/`rref`/`ptrptr`) + безопасный `dependent`.
/// Единый предикат для «этот вид адресует чужие данные, а не владеет ими».
[[nodiscard]] constexpr bool isViewRefKind(RefType r) noexcept {
    return isNativeRefKind(r) || r == RefType::kDependent;
}

/// true для УМНЫХ (владеющих/охраняемых) видов ссылки: `shared`/`weak`/`unique`/`locker`.
[[nodiscard]] constexpr bool isSmartRefKind(RefType r) noexcept {
    return r == RefType::kShared || r == RefType::kWeak || r == RefType::kUnique || r == RefType::kLocker;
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
/// носитель без вида (`kValue`) совместим с любым (вид будет применён); иначе виды обязаны совпадать.
[[nodiscard]] constexpr bool refKindCompatible(RefType declared, RefType actual) noexcept {
    return actual == RefType::kValue || actual == declared;
}

// Все виды `RefType` поддержаны семантикой и кодогенерацией; неизвестное имя вида отвергает
// `refTypeFromString` (без тихого fallback).

// RefType смешивает две независимые оси: ВЛАДЕНИЕ временем жизни (Value/Shared/Unique) и
// ДОСТУП к объекту (Native — сырой `&`/`*`; Locker — охраняемый). Ось — единая точка для
// проверок совместимости (value-vs-reference, копирование/move, swap).
enum class RefAxis : uint8_t {
    Value = 0,  ///< владение значением (без ссылки)
    Shared = 1, ///< совместное владение (shared-ось; weak строится из shared)
    Unique = 2, ///< эксклюзивное владение (unique-ось)
    Native = 3, ///< невладеющие view: сырые ptr/ref/rref/ptrptr, mptr и безопасный dependent
    Locker = 4, ///< охраняемый доступ к reference-wrapper (результат lock())
};

[[nodiscard]] constexpr RefAxis refAxisOf(RefType r) noexcept {
    switch (r) {
    case RefType::kValue:
        return RefAxis::Value;
    case RefType::kShared:
    case RefType::kWeak:
        return RefAxis::Shared;
    case RefType::kUnique:
        return RefAxis::Unique;
    case RefType::kPtr:
    case RefType::kMptr:
    case RefType::kRef:
    case RefType::kRref:
    case RefType::kPtrPtr:
    case RefType::kDependent:
        return RefAxis::Native;
    case RefType::kLocker:
        return RefAxis::Locker;
    }
    std::unreachable(); // switch покрывает все значения RefType
}

constexpr TypeKind makeTypeKind(Group group, uint8_t data, TypeClass tc = TypeClass::kTrivial, RefType ref = RefType::kValue,
                                SizeUnit su = SizeUnit::kBits) noexcept {
    const auto base = static_cast<uint32_t>(makeGroupTypeKind(group, data));
    const auto raw = base | (static_cast<uint32_t>(ref) << kTypeKindRefTypeShift) | typeClassBits(tc) | (static_cast<uint32_t>(su) << kTypeKindSizeUnitShift);
    return static_cast<TypeKind>(raw);
}

constexpr Group typeGroupOf(TypeKind k) noexcept {
    return static_cast<Group>(static_cast<uint32_t>(k) & kTypeKindGroupMask);
}

constexpr uint8_t typeDataOf(TypeKind k) noexcept {
    return static_cast<uint8_t>((static_cast<uint32_t>(k) & kTypeKindDataMask) >> kTypeKindDataShift);
}

constexpr RefType typeRefOf(TypeKind k) noexcept {
    return static_cast<RefType>((static_cast<uint32_t>(k) & kTypeKindRefTypeMask) >> kTypeKindRefTypeShift);
}

constexpr TypeClass typeClassOf(TypeKind k) noexcept {
    return static_cast<TypeClass>((static_cast<uint32_t>(k) & kTypeKindClassMask) >> kTypeKindClassShift);
}

constexpr SizeUnit typeSizeUnitOf(TypeKind k) noexcept {
    return static_cast<SizeUnit>((static_cast<uint32_t>(k) & kTypeKindSizeUnitMask) >> kTypeKindSizeUnitShift);
}

constexpr TypeKind withRefType(TypeKind k, RefType ref) noexcept {
    auto raw = (static_cast<uint32_t>(k) & ~kTypeKindRefTypeMask) | (static_cast<uint32_t>(ref) << kTypeKindRefTypeShift);
    return static_cast<TypeKind>(raw);
}

// Data != 0 → builtin concrete type (can be stored as value)
constexpr bool isBuiltinConcrete(TypeKind k) noexcept {
    return typeDataOf(k) != 0;
}

} // namespace trust