#pragma once

// Встроенные вызываемые операции без набора пользовательских перегрузок: их идентичность —
// детерминированный синтетический `DeclId` из единого каталога `analysis/builtin_catalog.hpp`
// (intrinsic, runtime-символы, в т.ч. формат-функции `formatPrintf`/`formatDynamic`, tensor-методы,
// `std::format`) либо структурный `DeclId` (call-operator типа значения, конструкция альтернативы
// `:Variant`; ключ детерминирован `FunctionIdentity`). Вид операции хранится в записи `Callable`
// (единый реестр `types`, [call.single-entity-and-axes]); отдельной таблицы-второго-владельца нет.

#include "analysis/builtin_catalog.hpp"
#include "location/decl_id.hpp"
#include "types/func/fn_identity.hpp"
#include "utils/error.hpp"

namespace trust {

/// `CallableId` call-operator'а типа значения (`:Function<...>` → `std::function::operator()`):
/// детерминирован структурным кодом сигнатуры (`FunctionIdentity::canonicalCode`), не `TypeId` ([fact.identity]/[determinism.reproducibility]).
[[nodiscard]] inline DeclId builtinCallOperatorDeclId(const FunctionIdentity& identity, TypeId signatureType) {
    EXPECT(signatureType != INVALID_TYPE_ID && "builtinCallOperatorDeclId: function signature is required");
    if (signatureType == INVALID_TYPE_ID) {
        return DeclId{};
    }
    return syntheticDeclId(builtinSyntheticOwnerHash(), "call.operator:" + identity.canonicalCode(signatureType));
}

/// `CallableId` конструкции альтернативы `:Variant` (`Shape.Member(args)`): детерминирован структурным
/// кодом типа-варианта и именем члена-альтернативы (не `TypeId`), [fact.identity]/[determinism.reproducibility]/[call.single-entity-and-axes].
[[nodiscard]] inline DeclId builtinVariantAlternativeDeclId(const FunctionIdentity& identity, TypeId variantType, std::string_view member) {
    EXPECT(variantType != INVALID_TYPE_ID && !member.empty() && "builtinVariantAlternativeDeclId: variant type and member are required");
    if (variantType == INVALID_TYPE_ID || member.empty()) {
        return DeclId{};
    }
    return syntheticDeclId(builtinSyntheticOwnerHash(), "variant.alternative:" + identity.canonicalCode(variantType) + "::" + std::string(member));
}

} // namespace trust
