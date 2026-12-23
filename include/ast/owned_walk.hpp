#pragma once

// ЕДИНЫЙ семантический обход owned-слотов узла (Traversed + Internal) — владелец политики обхода.
// `children()` намеренно видит только Traversed («синтаксические» дети); контракты (`m_trust`,
// `TrustContract::m_expr`, `TrustElem::m_args`) и прочие Internal-слоты в него НЕ входят, хотя
// участвуют в семантике и кодогенерации. Потребители анализа, которым нужен ПОЛНЫЙ состав узла,
// используют этот обход, а не собственные списки исключений (иначе часть дерева теряется).

#include "ast/slots/slot_engine.hpp"
#include "ast/token_base.hpp"

#include <cstddef>
#include <vector>

namespace trust {

namespace detail {

/// Собирает ВСЕ владеемые слоты (любой SlotWalk); невладеющие ссылки не входят.
class OwnedNodeCollector final : public AstSlotVisitor {
  public:
    explicit OwnedNodeCollector(std::vector<AstNodePtr*>& out)
    : m_out(out) {}

    void owned(AstNodePtr& slot, SlotWalk /*walk*/) override {
        if (slot != nullptr) {
            m_out.push_back(&slot);
        }
    }
    void nonOwning(const AstNodeBase*&) override {}
    void nonOwningFunc(const FuncDecl*&) override {}

  private:
    std::vector<AstNodePtr*>& m_out;
};

} // namespace detail

/// Pre-order обход узла и всех его owned-потомков (включая Internal/m_trust).
template <typename Fn>
void walkOwnedNodes(const AstNodeBase& node, Fn& fn) {
    fn(node);
    std::vector<AstNodePtr*> slots;
    detail::OwnedNodeCollector collector(slots);
    const_cast<AstNodeBase&>(node).forEachSlot(collector);
    for (AstNodePtr* slot : slots) {
        if (slot != nullptr && *slot != nullptr) {
            walkOwnedNodes(**slot, fn);
        }
    }
}

template <typename Fn>
void walkOwnedNodes(const AstNodeBase& node, Fn&& fn) {
    Fn local = fn;
    walkOwnedNodes(node, local);
}

/// Обход списка корней тем же правилом (порядок сохраняется — [determinism.reproducibility]).
template <typename Fn>
void walkOwnedRoots(const std::vector<AstNodePtr>& roots, Fn&& fn) {
    for (const AstNodePtr& root : roots) {
        if (root != nullptr) {
            walkOwnedNodes(*root, fn);
        }
    }
}

} // namespace trust