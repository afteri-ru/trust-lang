#pragma once

// Runtime-метаданные типа для динамических интерфейсных проверок (`<~`/`<~~`).
// Владелец контракта представления: `runtime`; производитель дескрипторов — кодоген (`transpiler`).
// Дескриптор содержит ТОЛЬКО методы (полей нет: структурные проверки — compile-time).
// Идентичность — `TypeId`; имя метода — ключ поиска, не identity. Регистрация — статическая
// (сгенерированные объекты `RuntimeTypeRegistration`), поиск — по TypeId и по `std::type_info`.
//
// Ограничения (проектное решение):
//   - только C++-бэкенд; дескрипторы эмитируются для номинальных record/class-типов;
//   - native/generic-инстансы без дескриптора дают ЯВНУЮ runtime-ошибку (не `false`);
//   - динамической диспетчеризации нет — только проверка наличия/совместимости методов.

#include "type_state.hpp"
#include "any.hpp"

#include <any>
#include <cstddef>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <vector>

namespace trust {

/// Метод в рантайм-таблице: имя/cv/static + ФЛАТНАЯ сигнатура (TypeId параметров и возврата).
/// `params` — статический массив, сгенерированный кодогеном; `paramCount` — его длина.
struct RuntimeMethodInfo {
    const char* name{nullptr};
    bool isConst{false};
    bool isStatic{false};
    const TypeId* params{nullptr};
    std::size_t paramCount{0};
    TypeId returnType{INVALID_TYPE_ID};
};

/// Дескриптор рантайм-типа. `cppType` — адрес `typeid` сгенерированного C++-типа (nullptr у
/// типов без C++-представления); `bases` — ПРЯМЫЕ базы (TypeId), для рантайм-подтипа.
struct RuntimeTypeInfo {
    TypeId type{INVALID_TYPE_ID};
    const char* name{nullptr}; ///< каноническое trust-имя (nullptr при выключенном `-freflection`)
    const std::type_info* cppType{nullptr};
    const RuntimeMethodInfo* methods{nullptr};
    std::size_t methodCount{0};
    const TypeId* bases{nullptr};
    std::size_t baseCount{0};

    /// Сравнение по identity типа (`.type`): `:$0 == :$0` сравнивает типы объектов.
    [[nodiscard]] bool operator==(const RuntimeTypeInfo& other) const noexcept { return getUnqualifiedType(type) == getUnqualifiedType(other.type); }
    [[nodiscard]] bool operator!=(const RuntimeTypeInfo& other) const noexcept { return !(*this == other); }
};

namespace runtime_type_detail {

struct Registry {
    std::mutex mutex;
    std::vector<const RuntimeTypeInfo*> types;
};

/// Function-local static: регистрация из статических инициализаторов безопасна (registry
/// создаётся при первом обращении, порядок TU-инициализаций не важен).
[[nodiscard]] inline Registry& registry() {
    static Registry value;
    return value;
}

} // namespace runtime_type_detail

/// Регистрация дескриптора. Повторная регистрация того же `TypeId` — ошибка.
inline void registerRuntimeType(const RuntimeTypeInfo* info) {
    if (info == nullptr || !info->type.isValid()) {
        throw std::runtime_error("trust::registerRuntimeType: invalid descriptor");
    }
    auto& reg = runtime_type_detail::registry();
    const std::lock_guard<std::mutex> lock(reg.mutex);
    for (const RuntimeTypeInfo* existing : reg.types) {
        if (existing->type == info->type) {
            throw std::runtime_error("trust::registerRuntimeType: duplicate TypeId");
        }
        if (info->name != nullptr && existing->name != nullptr && std::string_view(info->name) == std::string_view(existing->name)) {
            throw std::runtime_error("trust::registerRuntimeType: duplicate runtime type name");
        }
    }
    reg.types.push_back(info);
}

/// Поиск дескриптора по identity типа. `nullptr` — тип не имеет сгенерированных метаданных.
[[nodiscard]] inline const RuntimeTypeInfo* runtimeTypeInfoById(TypeId type) {
    auto& reg = runtime_type_detail::registry();
    const std::lock_guard<std::mutex> lock(reg.mutex);
    for (const RuntimeTypeInfo* info : reg.types) {
        if (info->type == type) {
            return info;
        }
    }
    return nullptr;
}

/// Поиск дескриптора по C++ `type_info` (динамический тип значения).
[[nodiscard]] inline const RuntimeTypeInfo* runtimeTypeInfoByTypeInfo(const std::type_info& cppType) {
    auto& reg = runtime_type_detail::registry();
    const std::lock_guard<std::mutex> lock(reg.mutex);
    for (const RuntimeTypeInfo* info : reg.types) {
        if (info->cppType != nullptr && *info->cppType == cppType) {
            return info;
        }
    }
    return nullptr;
}

/// Динамический дескриптор типа значения (`:$0` → `trust::runtimeTypeInfoOf(typeid(*this))`).
/// Отсутствие дескриптора у типа — ЯВНАЯ ошибка (не тихий nullptr/false): метаданные должны быть
/// сгенерированы кодогеном (нужда `RuntimeMetadataNeed::kDescriptor`).
[[nodiscard]] inline const RuntimeTypeInfo& runtimeTypeInfoOf(const std::type_info& cppType) {
    const RuntimeTypeInfo* info = runtimeTypeInfoByTypeInfo(cppType);
    if (info == nullptr) {
        throw std::runtime_error("trust::runtimeTypeInfoOf: no runtime type descriptor for the dynamic type");
    }
    return *info;
}

namespace runtime_type_detail {

constexpr Group groupOf(TypeKind kind) noexcept {
    return static_cast<Group>((kind >> kTypeKindGroupShift) & kTypeKindGroupMask);
}
constexpr std::uint8_t dataOf(TypeKind kind) noexcept {
    // Маска применяется ДО сдвига (как в компиляторной `typeDataOf`): иначе байт Data (биты 8..15)
    // терялся бы при сведении к uint8_t, и любая пара одной группы считалась бы подтипом.
    return static_cast<std::uint8_t>((kind & kTypeKindDataMask) >> kTypeKindDataShift);
}

} // namespace runtime_type_detail

/// Поиск дескриптора по каноническому trust-имени (opt-in `-freflection`).
[[nodiscard]] inline const RuntimeTypeInfo* runtimeTypeInfoByName(std::string_view name) {
    auto& reg = runtime_type_detail::registry();
    const std::lock_guard<std::mutex> lock(reg.mutex);
    for (const RuntimeTypeInfo* info : reg.types) {
        if (info->name != nullptr && name == info->name) {
            return info;
        }
    }
    return nullptr;
}
/// дескриптора. Отсутствие дескриптора у номинального типа — явная ошибка (не `false`).
[[nodiscard]] inline bool runtimeSubtype(TypeId sub, TypeId root) {
    const TypeId s = getUnqualifiedType(sub);
    const TypeId r = getUnqualifiedType(root);
    if (s == r) {
        return true;
    }
    if (!s.isValid() || !r.isValid()) {
        return false;
    }
    const TypeKind sk = getTypeKind(s);
    const TypeKind rk = getTypeKind(r);
    const Group sg = runtime_type_detail::groupOf(sk);
    const Group rg = runtime_type_detail::groupOf(rk);
    if (sg == rg && (sg == Group::kIntegers || sg == Group::kUnsigned || sg == Group::kNumbers)) {
        const std::uint8_t sd = runtime_type_detail::dataOf(sk);
        const std::uint8_t rd = runtime_type_detail::dataOf(rk);
        if (rd == 0) {
            return true;
        }
        if (sd == 0) {
            return false;
        }
        return sd <= rd;
    }
    const RuntimeTypeInfo* info = runtimeTypeInfoById(s);
    if (info == nullptr) {
        throw std::runtime_error("trust::runtimeSubtype: no runtime type descriptor for the candidate subtype");
    }
    for (std::size_t i = 0; i < info->baseCount; ++i) {
        if (runtimeSubtype(info->bases[i], r)) {
            return true;
        }
    }
    return false;
}

/// Совместимость сигнатуры кандидата с ТРЕБУЕМОЙ: параметры контравариантны, возврат ковариантен.
[[nodiscard]] inline bool runtimeSignatureCompatible(const RuntimeMethodInfo& candidate, const RuntimeMethodInfo& required) {
    if (candidate.paramCount != required.paramCount) {
        return false;
    }
    for (std::size_t i = 0; i < required.paramCount; ++i) {
        if (!runtimeSubtype(required.params[i], candidate.params[i])) {
            return false;
        }
    }
    return runtimeSubtype(candidate.returnType, required.returnType);
}

/// Точная форма сигнатуры (строгая `<~~`): типы параметров/возврата совпадают по identity.
[[nodiscard]] inline bool runtimeSignatureExact(const RuntimeMethodInfo& candidate, const RuntimeMethodInfo& required) {
    if (candidate.paramCount != required.paramCount || getUnqualifiedType(candidate.returnType) != getUnqualifiedType(required.returnType)) {
        return false;
    }
    for (std::size_t i = 0; i < required.paramCount; ++i) {
        if (getUnqualifiedType(candidate.params[i]) != getUnqualifiedType(required.params[i])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline bool runtimeMethodMatches(const RuntimeMethodInfo& candidate, const RuntimeMethodInfo& required, bool strict) {
    if (candidate.name == nullptr || required.name == nullptr) {
        return false;
    }
    if (std::string_view(candidate.name) != required.name || candidate.isConst != required.isConst || candidate.isStatic != required.isStatic) {
        return false;
    }
    return strict ? runtimeSignatureExact(candidate, required) : runtimeSignatureCompatible(candidate, required);
}

/// Проверка метода-набора: `strict` — ровно тот набор (мультимножество), иначе — все required
/// присутствуют (лишние кандидаты допустимы). Отсутствие дескриптора образца — ошибка метаданных.
[[nodiscard]] inline bool runtimeInterfaceMatches(const RuntimeTypeInfo* candidate, const RuntimeTypeInfo* pattern, bool strict) {
    if (candidate == nullptr || pattern == nullptr) {
        throw std::runtime_error("trust::interfaceMatches: missing runtime type descriptor");
    }
    if (strict && candidate->methodCount != pattern->methodCount) {
        return false;
    }
    std::vector<bool> used(candidate->methodCount, false);
    for (std::size_t i = 0; i < pattern->methodCount; ++i) {
        const RuntimeMethodInfo& required = pattern->methods[i];
        bool found = false;
        for (std::size_t j = 0; j < candidate->methodCount; ++j) {
            if (!used[j] && runtimeMethodMatches(candidate->methods[j], required, strict)) {
                used[j] = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

/// Динамическая проверка интерфейса для значения/ссылки: динамический тип — `typeid(value)`
/// (для полиморфной ссылки сохраняется фактический тип; value-срез даёт статический тип).
template <class V>
[[nodiscard]] inline bool interfaceMatches(const V& value, TypeId pattern, bool strict) {
    const RuntimeTypeInfo* patternInfo = runtimeTypeInfoById(pattern);
    if (patternInfo == nullptr) {
        throw std::runtime_error("trust::interfaceMatches: no runtime descriptor for the interface pattern");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(typeid(value));
    if (candidate == nullptr) {
        throw std::runtime_error("trust::interfaceMatches: no runtime descriptor for the dynamic value type");
    }
    return runtimeInterfaceMatches(candidate, patternInfo, strict);
}

/// `:Any`-значение: динамический тип — `std::any::type()`.
[[nodiscard]] inline bool interfaceMatches(const std::any& value, TypeId pattern, bool strict) {
    if (!value.has_value()) {
        return false;
    }
    const RuntimeTypeInfo* patternInfo = runtimeTypeInfoById(pattern);
    if (patternInfo == nullptr) {
        throw std::runtime_error("trust::interfaceMatches: no runtime descriptor for the interface pattern");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(value.type());
    if (candidate == nullptr) {
        throw std::runtime_error("trust::interfaceMatches: no runtime descriptor for the dynamic Any type");
    }
    return runtimeInterfaceMatches(candidate, patternInfo, strict);
}

/// `~` по имени типа из строки: дескриптор цели — по canonical name; кандидат — по
/// динамическому `typeid` (для полиморфной ссылки) / `std::any::type()`.
[[nodiscard]] inline bool nominalMatches(const RuntimeTypeInfo* candidate, const RuntimeTypeInfo* target) {
    if (candidate == nullptr || target == nullptr) {
        throw std::runtime_error("trust::nominalMatches: missing runtime type descriptor");
    }
    return runtimeSubtype(candidate->type, target->type);
}

template <class V>
[[nodiscard]] inline bool nominalMatches(const V& value, std::string_view name) {
    const RuntimeTypeInfo* target = runtimeTypeInfoByName(name);
    if (target == nullptr) {
        throw std::runtime_error("trust::nominalMatches: unknown runtime type name");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(typeid(value));
    if (candidate == nullptr) {
        throw std::runtime_error("trust::nominalMatches: no runtime descriptor for the dynamic value type");
    }
    return nominalMatches(candidate, target);
}

[[nodiscard]] inline bool nominalMatches(const std::any& value, std::string_view name) {
    if (!value.has_value()) {
        return false;
    }
    const RuntimeTypeInfo* target = runtimeTypeInfoByName(name);
    if (target == nullptr) {
        throw std::runtime_error("trust::nominalMatches: unknown runtime type name");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(value.type());
    if (candidate == nullptr) {
        throw std::runtime_error("trust::nominalMatches: no runtime descriptor for the dynamic Any type");
    }
    return nominalMatches(candidate, target);
}

/// `<~`/`<~~` по имени интерфейса из строки: pattern-дескриптор — по name-index.
template <class V>
[[nodiscard]] inline bool interfaceMatchesByName(const V& value, std::string_view name, bool strict) {
    const RuntimeTypeInfo* pattern = runtimeTypeInfoByName(name);
    if (pattern == nullptr) {
        throw std::runtime_error("trust::interfaceMatchesByName: unknown interface type name");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(typeid(value));
    if (candidate == nullptr) {
        throw std::runtime_error("trust::interfaceMatchesByName: no runtime descriptor for the dynamic value type");
    }
    return runtimeInterfaceMatches(candidate, pattern, strict);
}

[[nodiscard]] inline bool interfaceMatchesByName(const std::any& value, std::string_view name, bool strict) {
    if (!value.has_value()) {
        return false;
    }
    const RuntimeTypeInfo* pattern = runtimeTypeInfoByName(name);
    if (pattern == nullptr) {
        throw std::runtime_error("trust::interfaceMatchesByName: unknown interface type name");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(value.type());
    if (candidate == nullptr) {
        throw std::runtime_error("trust::interfaceMatchesByName: no runtime descriptor for the dynamic Any type");
    }
    return runtimeInterfaceMatches(candidate, pattern, strict);
}

/// Точное `typeid`-совпадение для `std::any`-значения (builtin/nominal без подтипового дескриптора).
/// Строковые классы хранят ОБОБЩЁННУЮ форму (std::string/std::u8string/std::u16string/std::u32string/
/// std::wstring), поэтому производный сгенерируемый тип (`Str<Elem, Alloc>` и его aliases) сопоставляется
/// со своей базовой строкой — иначе `~` на стёртом теге ложно не срабатывал бы.
template <class T>
[[nodiscard]] inline bool anyTypeMatches(const std::any& value) {
    if (!value.has_value()) {
        return false;
    }
    if (value.type() == typeid(T)) {
        return true;
    }
    using DT = std::decay_t<T>;
    if constexpr (std::is_base_of_v<std::string, DT>) {
        return value.type() == typeid(std::string);
    } else if constexpr (std::is_base_of_v<std::wstring, DT>) {
        return value.type() == typeid(std::wstring);
    }
#if defined(__cpp_char8_t)
    else if constexpr (std::is_base_of_v<std::u8string, DT>) {
        return value.type() == typeid(std::u8string);
    }
#endif
    else if constexpr (std::is_base_of_v<std::u16string, DT>) {
        return value.type() == typeid(std::u16string);
    } else if constexpr (std::is_base_of_v<std::u32string, DT>) {
        return value.type() == typeid(std::u32string);
    }
    return false;
}

/// `~` по TypeId для `std::any`: рантайм-подтип через дескрипторы номинальных типов.
[[nodiscard]] inline bool nominalMatches(const std::any& value, TypeId target) {
    if (!value.has_value()) {
        return false;
    }
    const RuntimeTypeInfo* targetInfo = runtimeTypeInfoById(target);
    if (targetInfo == nullptr) {
        throw std::runtime_error("trust::nominalMatches: no runtime descriptor for the target type");
    }
    const RuntimeTypeInfo* candidate = runtimeTypeInfoByTypeInfo(value.type());
    if (candidate == nullptr) {
        throw std::runtime_error("trust::nominalMatches: no runtime descriptor for the dynamic Any type");
    }
    return nominalMatches(candidate, targetInfo);
}

/// Объект статической регистрации дескриптора в сгенерированном коде.
struct RuntimeTypeRegistration {
    explicit RuntimeTypeRegistration(const RuntimeTypeInfo* info) { registerRuntimeType(info); }
};

// --- Перегрузки динамических проверок для носителя (`:Any`) ---
// Носитель хранит ТОЧНЫЙ trust-тег значения (его ставит кодоген при конструировании) — `~` идёт по
// тегу; стёртый тег (`Group::kAny`: trust-тип значения не зафиксирован) проверяется по ДИНАМИЧЕСКОМУ
// C++-типу значения: носитель проецируется в std::any естественного типа (toAny).

/// `~` для ЗАПИСАННОГО trust-тега: то же отношение, что у статической проверки (`isSubtypeOf`) —
/// равенство identity, ширина внутри числовой группы, базы record через дескрипторы. Нечисловой
/// тег без runtime-дескриптора (например, `shared<Box>` vs `Box`) подтипом не является — это
/// несовпадение тега (ответ `false`), а не ошибка.
[[nodiscard]] inline bool anyTagMatchesType(TypeId tag, TypeId target) {
    const TypeId sub = getUnqualifiedType(tag);
    const TypeId root = getUnqualifiedType(target);
    if (!sub.isValid() || !root.isValid()) {
        return false;
    }
    if (sub == root) {
        return true;
    }
    const TypeKind sk = getTypeKind(sub);
    const TypeKind rk = getTypeKind(root);
    const Group sg = runtime_type_detail::groupOf(sk);
    const Group rg = runtime_type_detail::groupOf(rk);
    const bool numeric = sg == rg && (sg == Group::kIntegers || sg == Group::kUnsigned || sg == Group::kNumbers);
    if (!numeric && runtimeTypeInfoById(sub) == nullptr) {
        return false;
    }
    return runtimeSubtype(sub, root);
}

template <class T>
[[nodiscard]] inline bool anyTypeMatches(const Any& value, TypeId target) {
    if (!value.hasValue()) {
        return false;
    }
    if (value.group() == Group::kAny) {
        return anyTypeMatches<T>(value.toAny());
    }
    return anyTagMatchesType(value.type.getTypeId(), target);
}
/// Точное (`typeid`-identity) совпадение записанного trust-тега для `~~>`/`~~>?`: равенство
/// identity тега цели (без подтипа/ширины). Для СТЁРТОГО тега (`Group::kAny`) — точное совпадение
/// C++-типа значения.
template <class T>
[[nodiscard]] inline bool anyTypeMatchesExactly(const Any& value, TypeId target) {
    if (!value.hasValue()) {
        return false;
    }
    if (value.group() == Group::kAny) {
        return anyTypeMatches<T>(value.toAny());
    }
    const TypeId sub = getUnqualifiedType(value.type.getTypeId());
    const TypeId root = getUnqualifiedType(target);
    return sub.isValid() && root.isValid() && sub == root;
}

template <class T>
[[nodiscard]] inline bool anyTypeMatches(const Any& value) {
    return anyTypeMatches<T>(value.toAny());
}

[[nodiscard]] inline bool nominalMatches(const Any& value, TypeId target) {
    return nominalMatches(value.toAny(), target);
}

[[nodiscard]] inline bool nominalMatches(const Any& value, std::string_view name) {
    return nominalMatches(value.toAny(), name);
}

[[nodiscard]] inline bool interfaceMatchesByName(const Any& value, std::string_view name, bool strict) {
    return interfaceMatchesByName(value.toAny(), name, strict);
}

[[nodiscard]] inline bool interfaceMatches(const Any& value, TypeId pattern, bool strict) {
    return interfaceMatches(value.toAny(), pattern, strict);
}

} // namespace trust