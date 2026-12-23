// Access-policy capabilities (types zone): единый владелец состава политик доступа и их свойств.
// Потребители (semantic/thread_check, function_attrs, converter) читают capability только здесь.
#pragma once

#include "types/type_id.hpp"

#include <cstdint>
#include <optional>

namespace trust {

class TypeStore;

/// ЕДИНЫЙ перечень встроенных политик: имя типа, Data-код identity, threadSafe, singleThread.
/// Из него строятся и capability-таблица, и регистрация builtin-политик (один источник набора).
#define TRUST_ACCESS_POLICY_TABLE(X) \
    X(AccessMutex, 1, true, false)   \
    X(AccessRwMutex, 2, true, false) \
    X(AccessSingleThread, 3, false, true)

/// Capability политики доступа (единый владелец факта).
struct AccessPolicyCapability {
    bool threadSafe;
    bool singleThread;
};

/// Capability политики; `nullopt` — не политика доступа (INVALID/не тот вид типа).
[[nodiscard]] std::optional<AccessPolicyCapability> accessPolicyCapabilityOf(const TypeStore& store, TypeId policy);

/// Единый предикат «является политикой доступа» (для валидации/реестра).
[[nodiscard]] bool isAccessPolicyTypeOf(const TypeStore& store, TypeId policy);

/// Политика обеспечивает межпоточную синхронизацию доступа.
[[nodiscard]] bool isThreadSafeAccessPolicy(const TypeStore& store, TypeId policy);

/// Политика ограничивает объект одним потоком.
[[nodiscard]] bool isSingleThreadAccessPolicy(const TypeStore& store, TypeId policy);

/// Эффективный механизм замка ссылки: класс реализации (`refImplOf`), иначе политика доступа.
/// Для plain-ссылок — INVALID_TYPE_ID. ЕДИНЫЙ владелец факта ([fact.owner]/[fact.single-derivation]): на его совпадении основана
/// ковариантность синхронизированных ссылок.
[[nodiscard]] TypeId effectiveLockOf(const TypeStore& store, TypeId refType);

} // namespace trust
