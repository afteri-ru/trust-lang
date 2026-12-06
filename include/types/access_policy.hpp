// Access-policy capabilities (types zone): единственный путь чтения свойства политики доступа.
// Политики `AccessMutex`/`AccessRwMutex` обеспечивают межпоточную синхронизацию;
// `AccessSingleThread` — нет (объект только в своём потоке). Свойство принадлежит `types`;
// semantic (thread_check) читает его только через эти аксессоры (R1/R2, REFType.md §13).
#pragma once

#include "types/type_id.hpp"

namespace trust {

class TypeStore;

/// Политика доступа ссылочного типа (`RefTypeData::accessPolicyType`); `INVALID_TYPE_ID` —
/// политики нет либо тип не является ссылочным. Единственный путь чтения этой части ссылки.
[[nodiscard]] TypeId accessPolicyOf(const TypeStore& store, TypeId refType);

/// Политика обеспечивает межпоточную синхронизацию доступа (AccessMutex/AccessRwMutex).
/// INVALID/неизвестная политика — false (политики нет).
[[nodiscard]] bool isThreadSafeAccessPolicy(const TypeStore& store, TypeId policy);

/// Политика ограничивает объект одним потоком (AccessSingleThread).
[[nodiscard]] bool isSingleThreadAccessPolicy(const TypeStore& store, TypeId policy);

/// Эффективный механизм замка ссылки: класс реализации (implType), иначе политика доступа
/// (accessPolicyType). Для plain-ссылок (нет ни того, ни другого) — INVALID_TYPE_ID. ЕДИНЫЙ
/// владелец факта «механизм замка» (R1/R2); на его совпадении основана ковариантность
/// синхронизированных ссылок.
[[nodiscard]] TypeId effectiveLockOf(const TypeStore& store, TypeId refType);

} // namespace trust
