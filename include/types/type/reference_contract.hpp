#pragma once

// Единый контракт ссылочного вида ([fact.owner]/[fact.single-derivation]/[reference.operation-contract]): оси ownership / access(режим) / guard / capability.
// Встроенные RefType проецируются в контракт (`referenceContractOf`); импортируемые шаблоны/классы
// объявляют оси атрибутом `@[ref_contract(...)]` в `.src`; разрешение — `reference_contract_of.hpp`.

#include "types/type/ref_operation.hpp"
#include "types/typekind.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace trust {

/// Ось доступа/синхронизации: одна ось; класс доступа задаёт и механизм, и capability.
enum class RefAccessMode : std::uint8_t {
    kNone = 0, ///< без синхронизации (plain значение/ссылка)
    kGuarded,  ///< доступ только через охранник (guarded-ссылка)
};

/// Форма охраняемого доступа (тип результата захвата).
enum class RefGuardKind : std::uint8_t {
    kNone = 0,
    kLocker, ///< `lock()`/`lock_const()` возвращает `Locker`
};

/// Capability-биты контракта ссылки (единый набор именованных свойств).
enum RefCapability : std::uint32_t {
    kCapNone = 0,
    kCapReference = 1u << 0,        ///< является ссылочным видом (не value)
    kCapDeref = 1u << 1,            ///< разыменование `*` допустимо
    kCapCheckedDeref = 1u << 2,     ///< разыменование проверяется в рантайме (null/expired)
    kCapCopyToValue = 1u << 3,      ///< неявная копия значения pointee в value
    kCapMoveOnly = 1u << 4,         ///< владелец только переносится (копия запрещена)
    kCapStrongOwner = 1u << 5,      ///< сильное владение (ребро cycle-анализа)
    kCapObserver = 1u << 6,         ///< слабый наблюдатель (не владеет)
    kCapObserveWeak = 1u << 7,      ///< из значения можно построить weak-наблюдатель (`&?`)
    kCapView = 1u << 8,             ///< невладеющее представление (lifetime-анализ)
    kCapCovariant = 1u << 9,        ///< ковариантный upcast по pointee
    kCapReset = 1u << 10,           ///< сброс `= _` освобождает владение (`.reset()`)
    kCapIntrusive = 1u << 11,       ///< intrusive-владение
    kCapBorrow = 1u << 12,          ///< производное представление (инвалидация/время жизни)
    kCapAddressOfLvalue = 1u << 13, ///< `& expr` (заём lvalue) допустим
    kCapMemberAccess = 1u << 14,    ///< прямой доступ к члену без `*` (`ref.member`)
    kCapInitTracking = 1u << 15,    ///< DA: сброс `= _` сохраняет место инициализированным
};

/// Контракт ссылки: единственное описание поведения ссылочного типа.
struct ReferenceContract {
    RefOwnership ownership = RefOwnership::kValue;
    RefAccessMode access = RefAccessMode::kNone;
    RefGuardKind guard = RefGuardKind::kNone;
    std::uint32_t capabilities = kCapNone;

    [[nodiscard]] constexpr bool has(RefCapability cap) const noexcept { return (capabilities & static_cast<std::uint32_t>(cap)) != 0; }
    [[nodiscard]] constexpr bool isReference() const noexcept { return has(kCapReference); }
    /// Сильное владение или наблюдение (shared/weak/unique и owning-контракты).
    [[nodiscard]] constexpr bool isManaged() const noexcept { return has(kCapStrongOwner) || has(kCapObserver); }
};

namespace detail {

/// Проекция правил операций в capability-биты контракта: единственный путь вывода capability
/// ([fact.owner]/[fact.single-derivation]); `ruleOf` — ячейка таблицы `операция → правило` (вид ссылки либо тип-значение).
template <typename RuleOf>
[[nodiscard]] inline std::uint32_t referenceCapabilities(RuleOf&& ruleOf, RefOwnership ownership, bool reference, bool view) noexcept {
    std::uint32_t caps = kCapNone;
    if (reference) {
        caps |= kCapReference;
    }
    if (view) {
        caps |= kCapView;
    }
    if (ruleOf(RefOperation::kDeref).allowed) {
        caps |= kCapDeref;
        caps |= kCapCheckedDeref;
    }
    if (ruleOf(RefOperation::kCopyToValue).allowed) {
        caps |= kCapCopyToValue;
    }
    if (ruleOf(RefOperation::kCovariantUpcast).allowed) {
        caps |= kCapCovariant;
    }
    if (ruleOf(RefOperation::kReset).lowering == RefOpLowering::kResetHandle) {
        caps |= kCapReset;
    }
    if (ruleOf(RefOperation::kObserveWeak).allowed) {
        caps |= kCapObserveWeak;
    }
    if (ruleOf(RefOperation::kAddressOfLvalue).allowed) {
        caps |= kCapAddressOfLvalue;
    }
    if (ruleOf(RefOperation::kMemberAccess).allowed) {
        caps |= kCapMemberAccess;
    }
    if (ruleOf(RefOperation::kInitTracking).allowed) {
        caps |= kCapInitTracking;
    }
    if (ownership == RefOwnership::kUnique) {
        caps |= kCapMoveOnly;
    }
    if (ownership == RefOwnership::kShared || ownership == RefOwnership::kUnique) {
        caps |= kCapStrongOwner;
    }
    if (ownership == RefOwnership::kWeak) {
        caps |= kCapObserver;
    }
    return caps;
}

} // namespace detail

/// Проекция встроенного вида `RefType` в контракт. Capability выводятся из единой таблицы
/// `RefType × RefOperation` ([reference.operation-contract]): второй перечень свойств не хранится.
[[nodiscard]] inline ReferenceContract referenceContractOf(RefType kind) noexcept {
    ReferenceContract contract;
    contract.ownership = refOwnershipOf(kind);
    contract.capabilities = detail::referenceCapabilities([kind](RefOperation op) { return refOperationRule(kind, op); }, contract.ownership,
                                                          /*reference=*/true, isViewRefKind(kind));
    return contract;
}

/// Контракт ТИПА-ЗНАЧЕНИЯ (вида ссылки нет): capability выводятся из строки value единой
/// таблицы `RefType × операция` (`refOperationRule(std::nullopt, op)`).
[[nodiscard]] inline ReferenceContract valueReferenceContract() noexcept {
    ReferenceContract contract;
    contract.ownership = RefOwnership::kValue;
    contract.capabilities = detail::referenceCapabilities([](RefOperation op) { return refOperationRule(std::nullopt, op); }, contract.ownership,
                                                          /*reference=*/false, /*view=*/false);
    return contract;
}

/// Имя оси доступа для `.src`-декларации `@[ref_contract(<ownership>[, <access>[, <guard>]])@]`.
[[nodiscard]] inline std::optional<RefAccessMode> refAccessModeFromString(std::string_view name) noexcept {
    if (name == "none") {
        return RefAccessMode::kNone;
    }
    if (name == "guarded") {
        return RefAccessMode::kGuarded;
    }
    return std::nullopt;
}

/// Имя оси охраняемого доступа для `.src`-декларации контракта.
[[nodiscard]] inline std::optional<RefGuardKind> refGuardKindFromString(std::string_view name) noexcept {
    if (name == "none") {
        return RefGuardKind::kNone;
    }
    if (name == "locker") {
        return RefGuardKind::kLocker;
    }
    return std::nullopt;
}

/// Контракт по осям — для импортируемых шаблонов/классов, объявивших контракт в `.src`.
/// Capability встроенных видов берутся из `referenceContractOf` (единая таблица операций, [reference.operation-contract]).
[[nodiscard]] inline ReferenceContract referenceContractForAxes(RefOwnership ownership, RefAccessMode access, RefGuardKind guard) noexcept {
    ReferenceContract contract;
    switch (ownership) {
    case RefOwnership::kValue:
        contract = valueReferenceContract();
        break;
    case RefOwnership::kUnique:
        contract = referenceContractOf(RefType::kUnique);
        break;
    case RefOwnership::kShared:
        contract = referenceContractOf(RefType::kShared);
        break;
    case RefOwnership::kWeak:
        contract = referenceContractOf(RefType::kWeak);
        break;
    case RefOwnership::kRawPtr:
        contract = referenceContractOf(RefType::kPtr);
        break;
    case RefOwnership::kNativeRef:
        contract = referenceContractOf(RefType::kRef);
        break;
    case RefOwnership::kMemberPtr:
        contract = referenceContractOf(RefType::kMptr);
        break;
    case RefOwnership::kIntrusive:
        // У intrusive нет встроенного `RefType` — capability задаются здесь (единственный владелец).
        contract.capabilities = static_cast<std::uint32_t>(kCapReference) | static_cast<std::uint32_t>(kCapDeref) |
                                static_cast<std::uint32_t>(kCapCheckedDeref) | static_cast<std::uint32_t>(kCapStrongOwner) |
                                static_cast<std::uint32_t>(kCapCovariant) | static_cast<std::uint32_t>(kCapReset) |
                                static_cast<std::uint32_t>(kCapAddressOfLvalue) | static_cast<std::uint32_t>(kCapIntrusive);
        break;
    }
    contract.ownership = ownership;
    contract.access = access;
    contract.guard = guard;
    return contract;
}

} // namespace trust
