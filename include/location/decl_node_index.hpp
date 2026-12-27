#pragma once

// Индекс «идентичность объявления (DeclId) -> узел-владелец»: ПРОИЗВОДНАЯ проекция, заполняется
// владельцем `DeclId` (assignDeclarationIds). Нужен потребителям, у которых есть только `DeclId`
// (метаданные вызова, целевые факты), а узел AST нужно прочитать: выражения default-аргументов
// остаются собственностью узла-объявления ([fact.owner]), индекс лишь адресует его. Хранилище живёт один
// прогон (владелец — Context), узлы не копируются.

#include "location/decl_id.hpp"

#include <map>

namespace trust {

class AstNodeBase;

class DeclNodeIndex {
  public:
    void map(DeclId id, const AstNodeBase* node) { m_nodes.insert_or_assign(id, node); }

    [[nodiscard]] const AstNodeBase* find(DeclId id) const noexcept {
        const auto it = m_nodes.find(id);
        return it == m_nodes.end() ? nullptr : it->second;
    }

  private:
    std::map<DeclId, const AstNodeBase*> m_nodes;
};

} // namespace trust