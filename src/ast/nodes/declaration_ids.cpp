#include "ast/declaration_ids.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/slots/slot_engine.hpp"
#include "location/decl_id.hpp"
#include "target/decl_cpp_facts.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace trust {

namespace {

/// Объявление-носитель id ([identity.declaration-determinism]): только `Decl`-классы. Иные узлы объявлениями этой оси не являются.
[[nodiscard]] Decl* declarationOf(AstNodeBase& node) {
    if (node.is<VarDecl>()) {
        return node.as<VarDecl>();
    }
    if (node.is<FuncDecl>()) {
        return node.as<FuncDecl>();
    }
    if (node.is<ClassDecl>()) {
        return node.as<ClassDecl>();
    }
    if (node.is<RecordDecl>()) {
        return node.as<RecordDecl>();
    }
    return nullptr;
}

[[nodiscard]] const Decl* declarationOf(const AstNodeBase& node) {
    if (node.is<VarDecl>()) {
        return node.as<VarDecl>();
    }
    if (node.is<FuncDecl>()) {
        return node.as<FuncDecl>();
    }
    if (node.is<ClassDecl>()) {
        return node.as<ClassDecl>();
    }
    if (node.is<RecordDecl>()) {
        return node.as<RecordDecl>();
    }
    return nullptr;
}

/// Первое объявление-носитель id в поддереве (pre-order): `TypeDecl`-обёртка несёт объявление
/// (`ClassDecl`/`RecordDecl`) ребёнком; alias-`TypeDecl` такого ребёнка не имеет.
[[nodiscard]] const Decl* declarationIn(const AstNodeBase& node) {
    if (const Decl* decl = declarationOf(node)) {
        return decl;
    }
    for (const AstNodePtr& child : node.children()) {
        if (child) {
            if (const Decl* decl = declarationIn(*child)) {
                return decl;
            }
        }
    }
    return nullptr;
}

/// Сборщик ВСЕХ owned-слотов (Traversed + Internal): объявления блока интерфейса и типовых
/// параметров живут в Internal-слотах и в `children()` не попадают. Клон обходит узлы тем же
/// способом (`AstSlotVisitor`), поэтому идентичность назначается всем объявлениям дерева.
/// Единственная точка назначения `DeclId`: идентичность назначается один раз (ICE при подмене).
void assignDeclId(DeclId& slot, DeclId id) {
    EXPECT((!slot.isValid() || slot == id) && "DeclId is immutable: assignDeclarationIds must not reassign an existing identity");
    slot = id;
}

class OwnedChildCollector final : public AstSlotVisitor {
  public:
    void owned(AstNodePtr& slot, SlotWalk) override {
        if (slot) {
            m_nodes.push_back(slot.get());
        }
    }
    void nonOwning(const AstNodeBase*&) override {}
    void nonOwningFunc(const FuncDecl*&) override {}

    std::vector<AstNodeBase*> m_nodes;
};

} // namespace

DeclId declarationIdOf(const AstNodeBase& node) noexcept {
    if (const Decl* decl = declarationOf(node)) {
        return decl->declId();
    }
    // `TypeDecl`-обёртка: у типа с телом идентичность принадлежит `ClassDecl`/`RecordDecl`
    // (одна идентичность на объявление); у alias-обёртки (нет объявления-ребёнка) id живёт на ней.
    if (node.kind() == ParserToken::Kind::TypeDecl) {
        if (const Decl* child = declarationIn(node)) {
            return child->declId();
        }
        return node.as<Binary>()->declId();
    }
    return DeclId{};
}

/// Назначены ли уже id хотя бы одному объявлению модуля (по `ownerHash`). Обход тех же owned-слотов,
/// что и назначение (`forEachSlot`, включая Internal: блок интерфейса/типовые параметры).
[[nodiscard]] bool subtreeHasAssignedId(AstNodeBase& node, std::uint32_t ownerHash) {
    if (const Decl* decl = declarationOf(node); decl != nullptr && decl->declId().isValid() && decl->declId().ownerHash() == ownerHash) {
        return true;
    }
    if (node.kind() == ParserToken::Kind::TypeDecl && declarationIn(node) == nullptr) {
        const DeclId id = node.as<Binary>()->declId();
        if (id.isValid() && id.ownerHash() == ownerHash) {
            return true;
        }
    }
    OwnedChildCollector collector;
    node.forEachSlot(collector);
    for (AstNodeBase* child : collector.m_nodes) {
        if (child != nullptr && subtreeHasAssignedId(*child, ownerHash)) {
            return true;
        }
    }
    return false;
}

bool subtreeHasAnyAssignedId(AstNodeBase& node) {
    if (const Decl* decl = declarationOf(node); decl != nullptr && decl->declId().isValid()) {
        return true;
    }
    if (node.kind() == ParserToken::Kind::TypeDecl && declarationIn(node) == nullptr && node.as<Binary>()->declId().isValid()) {
        return true;
    }
    OwnedChildCollector collector;
    node.forEachSlot(collector);
    for (AstNodeBase* child : collector.m_nodes) {
        if (child != nullptr && subtreeHasAnyAssignedId(*child)) {
            return true;
        }
    }
    return false;
}

bool hasAssignedDeclarationIds(const std::vector<AstNodePtr>& roots) noexcept {
    for (const AstNodePtr& root : roots) {
        if (root && subtreeHasAnyAssignedId(*root)) {
            return true;
        }
    }
    return false;
}

void assignDeclarationIds(const std::vector<AstNodePtr>& roots, std::string_view moduleLogicalName, DeclCppFacts* declFacts, DeclNodeIndex* declIndex) {
    const std::uint32_t ownerHash = declarationOwnerHash(moduleLogicalName);
    // Идемпотентность ([identity.declaration-determinism]): id назначаются ОДИН раз по неизменной AST. Повторный вызов ПОСЛЕ семантики
    // (в дерево уже вставлены синтетические объявления — напр. скрытая временная `_matchN` от `match`)
    // обязан быть no-op: иначе ординалы сдвинулись бы, и таблица `DeclCppFacts` (ключ — `DeclId`), где
    // закреплены экспортные C++-имена, разошлась бы с узлами (потеря/дублирование объявлений).
    for (const AstNodePtr& root : roots) {
        if (root && subtreeHasAssignedId(*root, ownerHash)) {
            return;
        }
    }
    std::uint32_t ordinal = 0;
    // Pre-order (LIFO, дети кладутся в обратном порядке): порядок обхода фиксирован, поэтому повторный
    // вызов даёт те же id (идемпотентность), а порядок загрузки независимых модулей на id не влияет.
    std::vector<AstNodeBase*> stack;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        if (*it) {
            stack.push_back(it->get());
        }
    }
    while (!stack.empty()) {
        AstNodeBase* node = stack.back();
        stack.pop_back();
        if (Decl* decl = declarationOf(*node)) {
            ++ordinal;
            EXPECT(ordinal < kSyntheticDeclOrdinalBase && "module declaration count exceeds synthetic DeclId ordinal range");
            const DeclId id = DeclId::fromParts(ownerHash, ordinal);
            assignDeclId(decl->m_declId, id);
            if (declIndex != nullptr) {
                declIndex->map(id, decl);
            }
            // Пересменка временного носителя C++-имени конвертера в хранилище ([fact.owner]): узел имени НЕ хранит.
            if (declFacts != nullptr && decl->m_pendingNativeCppName.has_value()) {
                declFacts->setCppName(decl->m_declId, std::move(*decl->m_pendingNativeCppName));
                decl->m_pendingNativeCppName.reset();
            }
            // C-ABI-имя символа экспорта (Model B(b)) — отдельный факт (реальное C++-имя сохраняется).
            if (declFacts != nullptr && decl->m_pendingCppAliasName.has_value()) {
                declFacts->setCppAliasName(decl->m_declId, std::move(*decl->m_pendingCppAliasName));
                decl->m_pendingCppAliasName.reset();
            }
        } else if (node->kind() == ParserToken::Kind::TypeDecl && declarationIn(*node) == nullptr) {
            // `TypeDecl` без объявления-ребёнка (alias/`::= <RHS без тела>`) — это САМО объявление
            // ([identity.declaration-determinism]): id живёт на обёртке. Для типа с телом id остаётся у ClassDecl/RecordDecl,
            // чтобы у одного объявления была ровно одна идентичность.
            ++ordinal;
            EXPECT(ordinal < kSyntheticDeclOrdinalBase && "module declaration count exceeds synthetic DeclId ordinal range");
            const DeclId id = DeclId::fromParts(ownerHash, ordinal);
            assignDeclId(node->as<Binary>()->m_declId, id);
            if (declIndex != nullptr) {
                declIndex->map(id, node);
            }
        }
        // Обход ВСЕХ owned-слотов (как клон): объявления блока интерфейса/типовых параметров
        // находятся в Internal-слотах и обязаны получить DeclId ([identity.declaration-determinism]).
        OwnedChildCollector collector;
        node->forEachSlot(collector);
        for (auto it = collector.m_nodes.rbegin(); it != collector.m_nodes.rend(); ++it) {
            stack.push_back(*it);
        }
    }
}

} // namespace trust
