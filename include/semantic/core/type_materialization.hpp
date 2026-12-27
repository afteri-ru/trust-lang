#pragma once

// ЕДИНЫЙ вход материализации факта «идентификатор обозначает тип» (`IdentName::resolvedTypeId`,
// D4/[fact.single-derivation]): факт записывается РОВНО ОДИН раз; повтор с той же identity — идемпотентен, с иной —
// ICE (`EXPECT`). Потребители (type_resolver, decl-анализаторы, typer) пишут только через этот путь.

#include "ast/ident_name.hpp"
#include "types/type_id.hpp"
#include "utils/error.hpp"

namespace trust {

inline void materializeResolvedTypeId(const IdentName& node, TypeId typeId) {
    EXPECT(typeId != INVALID_TYPE_ID && "resolvedTypeId materialization requires a valid TypeId");
    EXPECT((node.resolvedTypeId == INVALID_TYPE_ID || node.resolvedTypeId == typeId) && "resolvedTypeId is materialized once and immutable afterwards");
    node.resolvedTypeId = typeId; // поле `mutable`: факт пишется логически-const сервисами
}

} // namespace trust
