#pragma once

// Общее определение TypeId/QualType для компилятора (`types/type_id.hpp`) и рантайма
// (`stdlib/builtin/dict.hpp`, `trust/args.hpp`, `stdlib/builtin/range.hpp`): одно определение, один layout.
// Заголовок самодостаточен: рантайм-типы значений не зависят от дерева компилятора
// (utils/diag/registry). Компилятор подключает этот же файл как `runtime/trust/type_state.hpp`,
// поэтому include-путь компилятора не расширяется, а прочие переопределяемые runtime-заголовки
// остаются ему не видны.
// Одно 64-битное значение имеет ДВЕ интерпретации:
//   TypeId    — identity-value: TypeKind (upper 32) | registry_index (lower 24 bits);
//   QualType — qualifier-view ТОГО ЖЕ raw: identity + qualifier-байт (bits 24..31: const/inferred).
// Identity — БИТЫ БЕЗ qualifier-байта, поэтому operator==/operator<=>/std::hash<TypeId> сравнивают и
// хешируют ТОЛЬКО identity: qualified значение равно своей identity-проекции и не создаёт
// второй ключ в контейнере. raw() — полное сырое представление (граница контракта/
// диагностика), НЕ значение для сравнения типов.

#include <cassert>
#include <cstdint>
#include <functional>
#include <type_traits>
#if __cplusplus >= 202002L
#include <compare>
#include <concepts>
#endif

namespace trust {

/// Контракт представления ([representation.versioned-with-compiler]): раскладка и семантика TypeId/QualType/TypeKind и
/// поставляемых рантайм-заголовков. Идентичность контракта — версия компилятора:
/// межверсионной совместимости не поддерживается, артефакты/кеши действительны только
/// для создавшего их компилятора.
/// TypeKind — упакованные характеристики типа (битовая структура — types/type/TYPE.md).
/// Единственный источник алиаса: `types/typekind.hpp` включает этот заголовок, а не объявляет
/// собственный `TypeKind` (иначе layout мог бы разойтись между компилятором и рантаймом).
using TypeKind = std::uint32_t;

// Единственный источник перечня `Group` (генерирует enum; макрос локален для
// этого заголовка).
// Числовые значения — часть контракта представления ([representation.versioned-with-compiler]): менять их можно только
// вместе с версией компилятора. Порядок строк = порядок значений (значения явные).
#define TRUST_GROUP_LIST(X)                                                              \
    X(kAuto, 0)               /* Sentinel «тип не выведен» / default решётки (Data=0) */ \
    X(kVoid, 1)               /* Void(Data=1), None(Data=2) */                           \
    X(kLogical, 2)            /* Bool(Data=1) */                                         \
    X(kIntegers, 3)           /* 8,16,32,64 */                                           \
    X(kUnsigned, 4)           /* 8,16,32,64 */                                           \
    X(kNumbers, 5)            /* 16,32,64 */                                             \
    X(kBFloat, 6)             /* 16 */                                                   \
    X(kComplex, 7)            /* 32,64 */                                                \
    X(kArbitraryPrecision, 8) /* Rational(Data=1), BigInteger(Data=2) */                 \
    X(kDicts, 11)             /* 1 */                                                    \
    X(kTensors, 12)                                                                      \
    X(kContainers, 13)                                                                   \
    X(kStructured, 14)                                                                   \
    X(kCallable, 15)                                                                     \
    X(kClasses, 16)                                                                      \
    X(kRanges, 17)                                                                       \
    X(kIterators, 18)                                                                    \
    X(kDateTime, 19)                                                                     \
    X(kAsync, 20)                                                                        \
    X(kSync, 21)                                                                         \
    X(kExceptions, 22)                                                                   \
    X(kNative, 23)                                                                       \
    X(kEllipsis, 24)                                                                     \
    X(kArithmetics, 25)                                                                  \
    X(kTemplateParam, 26)                                                                \
    X(kReftype, 27)                                                                      \
    X(kEnums, 28)                                                                        \
    X(kVariants, 29)                                                                     \
    X(kAccessPolicy, 31)                                                                 \
    X(kNativeClass, 32)   /* forward-объявление нативного класса */                      \
    X(kDeleterPolicy, 33) /* встроенные deleter-типы ресурсов */                         \
    X(kStructs, 34)       /* пользовательские Struct-типы */                             \
    X(kClassDefs, 35)     /* пользовательские Class-типы */                              \
    X(kPackExpansion, 36)                                                                \
    X(kAny, 37)           /* верхний тип (std::any), Data=0 */                           \
    X(kTypeSets, 38)      /* набор допустимых типов, Data=1 */                           \
    X(kRequirements, 39)  /* ТРЕБОВАНИЕ к членам, Data=1: не тип значения */             \
    X(kChars, 42)         /* все символьные типы; Data = код семейства, НЕ ширина */     \
    X(kStrings, 43)       /* все строковые типы; Data = код семейства */                 \
    X(kTemplateValue, 44) /* УЗЕЛ-ЗНАЧЕНИЕ аргумента шаблона (не тип значения), Data=1 */

enum class Group : std::uint8_t {
#define TRUST_GROUP_ENUM(name, value) name = value,
    TRUST_GROUP_LIST(TRUST_GROUP_ENUM)
#undef TRUST_GROUP_ENUM
};

#undef TRUST_GROUP_LIST

/// Последнее значение группы: перечень только дополняется В КОНЕЦ (новые коды > 41).
static_assert(static_cast<std::uint8_t>(Group::kStrings) == 43, "Group codes changed: a representation change requires a compiler version bump");
static_assert(static_cast<std::uint8_t>(Group::kTemplateValue) == 44, "Group codes changed: a representation change requires a compiler version bump");

constexpr std::uint32_t kTypeKindGroupShift = 0;
constexpr std::uint32_t kTypeKindGroupMask = 0x000000FFu;
constexpr std::uint32_t kTypeKindDataShift = 8;
constexpr std::uint32_t kTypeKindDataMask = 0x0000FF00u;
constexpr std::uint32_t kTypeKindRefTypeShift = 16;
constexpr std::uint32_t kTypeKindRefTypeMask = 0x000F0000u;
constexpr std::uint32_t kTypeKindClassShift = 20;
constexpr std::uint32_t kTypeKindClassMask = 0x00300000u;
constexpr std::uint32_t kTypeKindSizeUnitShift = 22;
constexpr std::uint32_t kTypeKindSizeUnitMask = 0x00400000u;
constexpr std::uint32_t kTypeKindBuiltinFlagShift = 23;
constexpr std::uint32_t kTypeKindBuiltinFlagMask = 0x00800000u;
constexpr std::uint32_t kTypeKindTrustFlagShift = 24;
constexpr std::uint32_t kTypeKindTrustFlagMask = 0x01000000u;
constexpr std::uint32_t kTypeKindAttrsFlagShift = 25;
constexpr std::uint32_t kTypeKindAttrsFlagMask = 0x02000000u;
// Низкоуровневый const pointee (как `const T*` в C++): ЧАСТЬ identity типа (в верхней половине
// TypeKind), в отличие от top-level `kConstFlag` в qualifier-байте. Стоит на узле ссылки и означает
// «pointee этой ссылки низкоуровнево const». Участвует в operator==/TypeKey/интернировании.
constexpr std::uint32_t kTypeKindPointeeConstFlagShift = 26;
constexpr std::uint32_t kTypeKindPointeeConstFlagMask = 0x04000000u;
// kTemplateFlag (bit 27) — ОРТОГОНАЛЬНЫЙ признак «тип является объявлением/инстансом шаблона»
// (несёт `templateOf`/`templateArgs`), НЕЗАВИСИМЫЙ от `Group` (категории значения). Позволяет
// совмещать «шаблонность» с категорией значения: напр. `Str<Elem>` — одновременно `Group::kStrings`
// (fast-path `:Any`, семейство, литералы) И инстанс шаблона (единый шаблонный маршрут резолва/
// кодогена). Ставится на абстрактный шаблон и на его инстанциации.
constexpr std::uint32_t kTypeKindTemplateFlagShift = 27;
constexpr std::uint32_t kTypeKindTemplateFlagMask = 0x08000000u;
// Хелперы ортогонального признака «шаблонность» — часть контракта представления (компилятор и
// рантайм читают один бит).
constexpr bool hasTemplateFlag(TypeKind k) noexcept {
    return (k & kTypeKindTemplateFlagMask) != 0;
}
constexpr TypeKind setTemplateFlag(TypeKind k) noexcept {
    return static_cast<TypeKind>(k | kTypeKindTemplateFlagMask);
}

/// Класс жизненного цикла C++-представления (биты 20-21 TypeKind). Часть общего контракта
/// представления: компилятор и рантайм обязаны видеть одни значения.
enum class TypeClass : std::uint8_t {
    kTrivial = 0,     // trivially copyable/relocatable
    kRelocatable = 1, // relocatable (move = memcpy)
    kNonTrivial = 2,  // non-trivial copy/move
    kPolymorphic = 3, // virtual (polymorphic)
};

/// Вид ссылки (ось представления, биты 16–19 TypeKind, [representation.versioned-with-compiler]). Числовые значения — контракт
/// представления компилятора и рантайма; семантика имён/свойств — в `types/typekind.hpp`.
/// Значение поля `0` означает «ссылки нет» (вид значения) и НЕ является значением перечисления:
/// у типа-значения вида ссылки нет (как в C++: значение — не категория ссылки).
enum class RefType : std::uint8_t {
    kShared = 1, ///< совместное владение
    kWeak = 2,   ///< слабая (не владеющая) ссылка
    kUnique = 3, ///< исключительное владение (move-only)
    kPtr = 4,    ///< сырой указатель
    kMptr = 5,   ///< указатель на член
    kRef = 6,    ///< ссылка
    kRref = 7    ///< rvalue-ссылка
};
static_assert(static_cast<std::uint8_t>(RefType::kShared) == 1 && static_cast<std::uint8_t>(RefType::kRref) == 7,
              "RefType codes changed: a representation change requires a compiler version bump");

/// Коды семейств символов/строк (Data групп kChars/kStrings). ЕДИНСТВЕННЫЙ источник:
/// компиляторная seed-регистрация, рантайм-теги и тесты читают эти константы.
inline constexpr std::uint8_t kStringFamilyChar = 1;
inline constexpr std::uint8_t kStringFamilyChar8 = 2;
inline constexpr std::uint8_t kStringFamilyChar16 = 3;
inline constexpr std::uint8_t kStringFamilyChar32 = 4;
inline constexpr std::uint8_t kStringFamilyWChar = 5;
inline constexpr std::uint8_t kStringFamilyTChar = 6;
static_assert(kStringFamilyTChar == 6, "string family codes changed: a representation change requires a compiler version bump");

/// ЕДИНСТВЕННЫЙ перечень ФИКСИРОВАННЫХ семейств: C++-элемент, код семейства, C++-алиас.
/// Из него строятся C++-алиасы рантайма (`string_support.hpp`) и C++-spelling кодогена
/// (`transpiler/type/cpp_type_renderer.hpp`) — второго списка семейств нет ([fact.owner]).
/// TChar (код 6) сюда не входит: его C++-элемент задаёт provider-модуль программы.
#define TRUST_STRING_FAMILY_TABLE(X)            \
    X(char, kStringFamilyChar, StrChar)         \
    X(char8_t, kStringFamilyChar8, StrChar8)    \
    X(char16_t, kStringFamilyChar16, StrChar16) \
    X(char32_t, kStringFamilyChar32, StrChar32) \
    X(wchar_t, kStringFamilyWChar, StrWChar)

/// Битовая проекция TypeClass (биты 20-21). Единственная точка сдвига класса.
constexpr std::uint32_t typeClassBits(TypeClass typeClass) noexcept {
    return static_cast<std::uint32_t>(typeClass) << kTypeKindClassShift;
}

/// Собрать БАЗОВЫЙ TypeKind из Group + Data (без TypeClass/BuiltinFlag). Используется тестами и
/// служебными base-kind; для identity встроенного типа обязателен `makeBuiltinTypeKind`.
constexpr TypeKind makeGroupTypeKind(Group group, std::uint8_t data) noexcept {
    return static_cast<TypeKind>((static_cast<std::uint32_t>(group) << kTypeKindGroupShift) | (static_cast<std::uint32_t>(data) << kTypeKindDataShift));
}

/// Собрать TypeKind встроенного типа: Group + Data + TypeClass + BuiltinFlag.
/// ОДИН путь кодирования builtin-kind для компиляторной seed-регистрации и рантайм-тегов:
/// иначе один и тот же встроенный тип получил бы разные identity на стороне компилятора и рантайма.
constexpr TypeKind makeBuiltinTypeKind(Group group, std::uint8_t data, TypeClass typeClass) noexcept {
    return static_cast<TypeKind>(makeGroupTypeKind(group, data) | typeClassBits(typeClass) | kTypeKindBuiltinFlagMask);
}

/// Канонические kind для встроенных типов, которые создаёт сам рантайм.
inline constexpr TypeKind kAnyTypeKind = makeBuiltinTypeKind(Group::kAny, 0, TypeClass::kNonTrivial);
inline constexpr TypeKind kStrCharTypeKind = setTemplateFlag(makeBuiltinTypeKind(Group::kStrings, kStringFamilyChar, TypeClass::kNonTrivial));

/// registry_index занимает lower bits 0..23 (24 бита); байт 24–31 — qualifier-байт (const/inferred) QualType.
constexpr std::uint32_t kTypeIndexBits = 24;
constexpr std::uint32_t kTypeIndexMask = (1u << kTypeIndexBits) - 1;
constexpr std::uint32_t kMaxTypeIndex = kTypeIndexMask;

/// Флаг «тип выведен автоматически» (из литерала / inferred-переменной): ортогональный
/// квалификатор QualType, НЕ часть ключа интернирования. Интерпретация принадлежит QualType.
constexpr std::uint64_t kInferredFlag = 0x80000000ULL; // bit 31 нижней (registry_index) половины

/// Флаг «константность» type-level (`@[const@]`, `:Array^`): квалификатор QualType,
/// identity-view (TypeId) его игнорирует.
constexpr std::uint64_t kConstFlag = 0x40000000ULL; // bit 30 нижней половины raw

/// Маска qualifier-байта (биты 24–31), снимаемая при переходе к identity (TypeId).
/// QualType хранит identity + const/inferred; flow-факты (DA) — в CFG/dataflow-проходе.
constexpr std::uint64_t kQualifierMask = 0xFF000000ULL;

static_assert(kTypeIndexBits == 24, "TypeId: registry_index must be exactly 24 bits");
static_assert((static_cast<std::uint64_t>(kMaxTypeIndex) & kQualifierMask) == 0, "TypeId: registry_index overlaps the qualifier byte");
static_assert((static_cast<std::uint64_t>(kMaxTypeIndex) | kQualifierMask) == 0xFFFFFFFFULL, "TypeId: lower half must consist of index + qualifier byte");
static_assert((kConstFlag & kInferredFlag) == 0, "TypeId: kConstFlag and kInferredFlag must be disjoint");
static_assert((kConstFlag & kQualifierMask) == kConstFlag, "TypeId: kConstFlag must live in the qualifier byte");
static_assert((kInferredFlag & kQualifierMask) == kInferredFlag, "TypeId: kInferredFlag must live in the qualifier byte");

// Класс с приватным raw-представлением: снаружи доступны fromRaw()/fromParts()/raw()/isValid()
// и сравнения. Это не даёт случайно смешать TypeId с uint64_t/индексом и централизует разбор бит.
class TypeId {
  public:
    constexpr TypeId() noexcept = default; // invalid

    /// Полное сырое представление (в т.ч. с qualifier-битами). Используется на границе контракта
    /// (сгенерированный C++), диагностики и тестов; как ключ сравнения — только identity-проекция.
    static constexpr TypeId fromRaw(std::uint64_t raw) noexcept { return TypeId{raw}; }

    /// Identity-конструктор: kind + registry_index (qualifier-биты нулевые). Проверка диапазона —
    /// assert (в release вырезается); компилятор дополнительно валидирует вход через EXPECT.
    static constexpr TypeId fromParts(TypeKind kind, std::uint32_t registry_index) noexcept {
        assert(registry_index <= kMaxTypeIndex && "TypeId::fromParts: registry_index exceeds 24 bits");
        return TypeId{(static_cast<std::uint64_t>(kind) << 32) | registry_index};
    }
    /// Identity-конструктор без слота реестра (встроенные типы рантайма: kind уникален).
    static constexpr TypeId fromKind(TypeKind kind) noexcept { return fromParts(kind, 0); }

    [[nodiscard]] constexpr std::uint64_t raw() const noexcept { return m_raw; }

    /// Валидность определяется ТОЛЬКО identity-битами: qualifier-биты на неё не влияют
    /// (`fromRaw(kConstFlag)` остаётся invalid).
    [[nodiscard]] constexpr bool isValid() const noexcept { return (m_raw & ~kQualifierMask) != 0; }

    friend constexpr bool operator==(TypeId a, TypeId b) noexcept { return (a.m_raw & ~kQualifierMask) == (b.m_raw & ~kQualifierMask); }
#if __cplusplus >= 202002L
    friend constexpr std::strong_ordering operator<=>(TypeId a, TypeId b) noexcept { return (a.m_raw & ~kQualifierMask) <=> (b.m_raw & ~kQualifierMask); }
#else
    // C++17-совместимая замена `<=>` (порядок по identity-битам).
    friend constexpr bool operator!=(TypeId a, TypeId b) noexcept { return !(a == b); }
    friend constexpr bool operator<(TypeId a, TypeId b) noexcept { return (a.m_raw & ~kQualifierMask) < (b.m_raw & ~kQualifierMask); }
    friend constexpr bool operator>(TypeId a, TypeId b) noexcept { return b < a; }
    friend constexpr bool operator<=(TypeId a, TypeId b) noexcept { return !(b < a); }
    friend constexpr bool operator>=(TypeId a, TypeId b) noexcept { return !(a < b); }
#endif

  private:
    explicit constexpr TypeId(std::uint64_t raw) noexcept
    : m_raw(raw) {}
    std::uint64_t m_raw = 0;
};

inline constexpr TypeId INVALID_TYPE_ID{};

/// Identity-проекция: снимает ВСЕ qualifier-биты (сравнения, интернирование, emit).
constexpr TypeId getUnqualifiedType(TypeId id) noexcept {
    return TypeId::fromRaw(id.raw() & ~kQualifierMask);
}
/// Истина, если TypeId не несёт type-qualifier-битов (чистая identity).
constexpr bool isUnqualifiedType(TypeId id) noexcept {
    return (id.raw() & kQualifierMask) == 0;
}

constexpr TypeKind getTypeKind(TypeId id) noexcept {
    return static_cast<TypeKind>(id.raw() >> 32);
}

constexpr std::uint32_t getRegistryIndex(TypeId id) noexcept {
    // registry_index — identity-биты 0..23; qualifier-байт (24–31) в индекс не входит.
    return static_cast<std::uint32_t>(id.raw() & kTypeIndexMask);
}

/// Тип-состояние типизированного места/выражения (type-state).
/// qualifier-view того же raw: kind (32) | registry_index (24) | state (bits 24–31).
/// Это НЕ статический тип и НЕ ключ: identity — `getTypeId()` (снимает qualifier-байт).
/// НЕТ operator==/std::hash: для identity сравнивайте `getTypeId()`, для полного raw — `raw()`.
class QualType {
  public:
    constexpr QualType() noexcept = default; // invalid

    /// Конструктор из identity: TypeId по контракту не несёт квалификаторов, поэтому
    /// результат НЕквалифицирован. Квалификаторы задаются явно (`withConst`/`withInferred`).
    static constexpr QualType fromTypeId(TypeId id) noexcept { return QualType{getUnqualifiedType(id).raw()}; }
    /// Полное сырое представление (граница контракта: сгенерированный C++ передаёт QualType целиком).
    static constexpr QualType fromRaw(std::uint64_t raw) noexcept { return QualType{raw}; }

    [[nodiscard]] constexpr TypeId getTypeId() const noexcept { return getUnqualifiedType(TypeId::fromRaw(m_raw)); }
    [[nodiscard]] constexpr std::uint64_t raw() const noexcept { return m_raw; }

    /// Валидность identity; qualifier-биты на неё не влияют.
    [[nodiscard]] constexpr bool isValid() const noexcept { return getTypeId().isValid(); }

    [[nodiscard]] constexpr bool isConst() const noexcept { return (m_raw & kConstFlag) != 0; }
    [[nodiscard]] constexpr bool isInferred() const noexcept { return (m_raw & kInferredFlag) != 0; }

    [[nodiscard]] constexpr QualType withConst() const noexcept { return QualType{m_raw | kConstFlag}; }
    [[nodiscard]] constexpr QualType withInferred() const noexcept { return QualType{m_raw | kInferredFlag}; }
    [[nodiscard]] constexpr QualType withoutInferred() const noexcept { return QualType{m_raw & ~kInferredFlag}; }

    /// Заменить TypeKind, сохранив identity-индекс и qualifierы.
    [[nodiscard]] constexpr QualType withKind(TypeKind kind) const noexcept {
        return QualType{(static_cast<std::uint64_t>(kind) << 32) | static_cast<std::uint32_t>(m_raw)};
    }
    /// Заменить identity, сохранив qualifierы получателя.
    [[nodiscard]] constexpr QualType withIdentity(TypeId id) const noexcept { return QualType{getUnqualifiedType(id).raw() | (m_raw & kQualifierMask)}; }

  private:
    explicit constexpr QualType(std::uint64_t raw) noexcept
    : m_raw(raw) {}
    std::uint64_t m_raw = 0;
};

/// TypeKind состояния (симметрично `getTypeKind(TypeId)`); нужен рантайму для декодирования.
constexpr TypeKind kindOf(QualType state) noexcept {
    return getTypeKind(state.getTypeId());
}

} // namespace trust

static_assert(sizeof(trust::TypeId) == 8, "TypeId must stay an 8-byte value");
static_assert(alignof(trust::TypeId) == 8, "TypeId must stay 8-byte aligned");
static_assert(std::is_trivially_copyable<trust::TypeId>::value, "TypeId must be trivially copyable");
static_assert(std::is_standard_layout<trust::TypeId>::value, "TypeId must be standard layout");
static_assert(sizeof(trust::QualType) == 8, "QualType must stay an 8-byte value");
static_assert(alignof(trust::QualType) == 8, "QualType must stay 8-byte aligned");
static_assert(std::is_trivially_copyable<trust::QualType>::value, "QualType must be trivially copyable");
static_assert(std::is_standard_layout<trust::QualType>::value, "QualType must be standard layout");
// Контракт модели: state НЕ является identity-ключом, а два view не смешиваются неявно.
#if __cplusplus >= 202002L
static_assert(!std::equality_comparable<trust::QualType>, "QualType must not be an equality key; compare getTypeId()");
#endif
static_assert(!std::is_convertible<trust::TypeId, trust::QualType>::value, "TypeId->QualType conversion must be explicit (QualType::fromTypeId)");
static_assert(!std::is_convertible<trust::QualType, trust::TypeId>::value, "QualType->TypeId conversion must be explicit (getTypeId())");

template <>
struct std::hash<trust::TypeId> {
    // Must match operator== (identity): qualifier-биты не входят в значение TypeId-ключа.
    size_t operator()(trust::TypeId id) const noexcept { return std::hash<std::uint64_t>{}(trust::getUnqualifiedType(id).raw()); }
};
