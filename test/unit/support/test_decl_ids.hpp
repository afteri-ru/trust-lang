#pragma once

// Тестовая поддержка ручных AST: DeclId обязан быть назначен владельцем представления ([identity.declaration-determinism]/[call.single-entity-and-axes])
// до семантики; в проде это делает загрузчик/конвертер, в юнит-тестах — этот помощник.

#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "semantic/core/pass_runner.hpp"
#include "location/decl_id.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace trust {
namespace test {

/// Назначить DeclId ручному тестовому AST, если они ещё не назначены (идемпотентно по
/// существующим id: дерево с любым назначенным DeclId не переразмечается).
inline void ensureTestDeclarationIds(std::vector<AstNodePtr>& nodes, std::string_view module) {
    if (hasAssignedDeclarationIds(nodes)) {
        return;
    }
    assignDeclarationIds(nodes, module);
}

/// Семантический прогон ручного тестового AST: гарантирует идентичности объявлений до анализа.
inline bool runTestSemantic(SemanticPassRunner& runner, std::vector<AstNodePtr>& nodes, std::string_view module, bool resetRegistry = true) {
    ensureTestDeclarationIds(nodes, module);
    return runner.run(nodes, resetRegistry);
}

/// Уникальная валидная идентичность вызываемой сущности для программных тестовых регистраций
/// (`MethodTable::addMethod`); детерминирована последо­вательностью в процессе.
[[nodiscard]] inline DeclId nextTestCallableId() {
    static std::uint32_t next = 0;
    return syntheticDeclId(declarationOwnerHash("\\unit-test-callable"), "callable." + std::to_string(++next));
}

} // namespace test
} // namespace trust
