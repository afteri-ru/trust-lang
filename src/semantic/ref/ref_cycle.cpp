// Реализация анализатора рекурсивных/циклических ссылок в полях классов (см. ref_cycle.hpp).
#include "semantic/ref/ref_cycle.hpp"
#include "semantic/diag.hpp"
#include "session/context.hpp"
#include "diag/diag.hpp"
#include "location/decl_node_index.hpp"
#include "types/group.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_data.hpp"
#include "types/registry/reference_contract_of.hpp"
#include "types/type_system.hpp"
#include "utils/graph.hpp"

#include <algorithm>
#include <optional>
#include <set>

namespace trust {

RefCycleHook::RefCycleHook(AnalysisContext& actx)
: m_actx(actx) {
}

void RefCycleHook::finalize() {
    const TypeReadModel reg = m_actx.ctx().readTypes();
    // Корни - все именованные пользовательские record-типы (обычные и абстрактные шаблоны).
    std::vector<TypeId> roots;
    reg.forEachType([&](const StorageKey& key, std::string_view display, bool user) {
        (void)display;
        if (!user) {
            return;
        }
        if (auto id = reg.findType(key); id.has_value() && reg.store().isRecordType(*id)) {
            roots.push_back(*id);
        }
    });
    // Все достижимые узлы графа (устойчиво к циклам).
    std::vector<TypeId> nodes;
    {
        std::set<TypeId> seen;
        std::vector<TypeId> work(roots.begin(), roots.end());
        while (!work.empty()) {
            const TypeId id = work.back();
            work.pop_back();
            if (!seen.insert(id).second) {
                continue;
            }
            nodes.push_back(id);
            for (const Edge& e : edgesOf(id)) {
                work.push_back(e.target);
            }
        }
    }
    const int n = static_cast<int>(nodes.size());
    std::map<TypeId, int> indexOf;
    for (int i = 0; i < n; ++i) {
        indexOf.emplace(nodes[static_cast<size_t>(i)], i);
    }
    // Рёбра по индексам, раздельно по видам (для анализа трёх подмножеств).
    std::vector<std::vector<int>> adjAll(static_cast<size_t>(n));
    std::vector<std::vector<int>> adjInline(static_cast<size_t>(n));
    std::vector<std::vector<int>> adjUnique(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        for (const Edge& e : edgesOf(nodes[static_cast<size_t>(i)])) {
            const int w = indexOf.at(e.target);
            adjAll[static_cast<size_t>(i)].push_back(w);
            if (e.kind == EdgeKind::Inline) {
                adjInline[static_cast<size_t>(i)].push_back(w);
            } else if (e.kind == EdgeKind::UniquePtr) {
                adjUnique[static_cast<size_t>(i)].push_back(w);
            }
        }
    }
    const auto reportScc = [&](const std::vector<int>& comp, semantic::DiagId diag, const char* msg) {
        std::vector<TypeId> ids;
        ids.reserve(comp.size());
        for (const int v : comp) {
            ids.push_back(nodes[static_cast<size_t>(v)]);
        }
        std::sort(ids.begin(), ids.end());
        std::string list;
        MapperRange range{};
        for (const TypeId t : ids) {
            if (!list.empty()) {
                list += ", ";
            }
            list += typeName(t);
            if (range.isInvalid()) {
                range = reg.store().getTypeSourceRange(t);
            }
        }
        m_actx.ctx().report(range, diag, "{}: {}", msg, list);
    };
    // (1) shared: shared-ребро внутри SCC полного графа лежит на цикле -> refcount-утечка.
    // Диагностика выдаётся на КАЖДОЕ owning-поле-участника цикла (свой диапазон поля), поэтому:
    //   * self-цикл (SCC из 1) -> 1 диагностика (1 локальное подавление);
    //   * перекрёстный/длинный цикл (SCC из N) -> N диагностик (подавлять надо каждый участник).
    // Порядок диагностик — по диапазонам объявлений (begin->end), [determinism.reproducibility].
    {
        const auto sccs = trust::utils::stronglyConnectedComponents(n, adjAll);
        std::vector<int> compOf(static_cast<size_t>(n), -1);
        for (int c = 0; c < static_cast<int>(sccs.size()); ++c) {
            for (const int v : sccs[static_cast<size_t>(c)]) {
                compOf[static_cast<size_t>(v)] = c;
            }
        }
        struct SharedDiag {
            MapperRange range;
            std::string message;
        };
        std::vector<SharedDiag> pending;
        for (int c = 0; c < static_cast<int>(sccs.size()); ++c) {
            const std::vector<int>& comp = sccs[static_cast<size_t>(c)];
            // Участники цикла для текста (стабильный порядок — по имени типа).
            std::vector<TypeId> members;
            members.reserve(comp.size());
            for (const int v : comp) {
                members.push_back(nodes[static_cast<size_t>(v)]);
            }
            std::sort(members.begin(), members.end(), [&](TypeId a, TypeId b) { return typeName(a) < typeName(b); });
            std::string list;
            for (const TypeId t : members) {
                if (!list.empty()) {
                    list += ", ";
                }
                list += typeName(t);
            }
            // Каждое owning-поле участника SCC, чья shared-цель в том же SCC, — отдельная диагностика.
            for (const int v : comp) {
                const TypeId u = nodes[static_cast<size_t>(v)];
                for (const Edge& e : edgesOf(u)) {
                    if (e.kind != EdgeKind::Shared && e.kind != EdgeKind::Intrusive) {
                        continue;
                    }
                    const auto tit = indexOf.find(e.target);
                    if (tit == indexOf.end() || compOf[static_cast<size_t>(tit->second)] != c) {
                        continue;
                    }
                    MapperRange range = reg.store().getTypeSourceRange(u);
                    if (e.fieldDecl.isValid()) {
                        const DeclNodeIndex& decl_nodes = m_actx.ctx().declNodes();
                        const AstNodeBase* fnode = decl_nodes.find(e.fieldDecl);
                        if (fnode != nullptr) {
                            const MapperRange fieldRange = fnode->range();
                            if (!fieldRange.isInvalid()) {
                                range = fieldRange;
                            }
                        }
                    }
                    std::string msg = "recursive strong (shared) reference cycle in class fields (ownership loop; break it with 'weak'): " + list +
                                      "; silence with -Wrecursive-shared=ignore or locally at module/block level (not inside the class body): "
                                      "@_OPTION_PUSH_; @_OPTION_(\"recursive-shared\",\"ignore\"); ... @_OPTION_POP_ (risk: ownership leak)";
                    if (e.kind == EdgeKind::Intrusive) {
                        msg = "recursive strong (intrusive) reference cycle in class fields (ownership loop; use a non-owning reference or "
                              "break it explicitly): " +
                              list;
                    }
                    pending.push_back({range, std::move(msg)});
                }
            }
        }
        std::sort(pending.begin(), pending.end(), [](const SharedDiag& a, const SharedDiag& b) {
            if (a.range < b.range) {
                return true;
            }
            if (b.range < a.range) {
                return false;
            }
            return a.message < b.message;
        });
        for (const SharedDiag& p : pending) {
            m_actx.ctx().report(p.range, semantic::DiagId::RecursiveShared, "{}", p.message);
        }
    }
    // (2) value: цикл ТОЛЬКО из inline-рёбер (вложение по значению) -> бесконечный размер.
    {
        const auto sccs = trust::utils::stronglyConnectedComponents(n, adjInline);
        for (const auto& comp : sccs) {
            const int v = comp.front();
            const auto& outs = adjInline[static_cast<size_t>(v)];
            const bool selfLoop = comp.size() == 1 && std::find(outs.begin(), outs.end(), v) != outs.end();
            if (comp.size() >= 2 || selfLoop) {
                reportScc(comp, semantic::DiagId::RecursiveValue, "recursive value containment in class fields (the type would have infinite size)");
            }
        }
    }
    // (3) unique: цикл ТОЛЬКО из unique-указательных рёбер с >=2 типами = взаимное монопольное
    //     владение (неконструируемо). Self-loop unique-указателя - легальный owned-список (size 1).
    {
        const auto sccs = trust::utils::stronglyConnectedComponents(n, adjUnique);
        for (const auto& comp : sccs) {
            if (comp.size() >= 2) {
                reportScc(comp, semantic::DiagId::RecursiveUnique,
                          "mutually exclusive ('unique') ownership cycle in class fields (exclusive ownership cannot be mutual)");
            }
        }
    }
}

const std::vector<RefCycleHook::Edge>& RefCycleHook::edgesOf(TypeId rec) {
    if (auto it = m_adj.find(rec); it != m_adj.end()) {
        return it->second;
    }
    const TypeReadModel reg = m_actx.ctx().readTypes();
    std::vector<Edge> out;
    if (const std::vector<TupleElementData>* fields = reg.store().fieldsOf(rec)) {
        for (const auto& f : *fields) {
            collectHolds(f.type.getTypeId(), EdgeKind::Inline, out, f.type.isConst(), f.declId);
        }
    }
    for (const BaseClass& b : reg.store().basesOf(rec)) {
        collectHolds(b.type, EdgeKind::Inline, out);
    }
    // Self-инстанциация абстрактного шаблона: поле `shared<Box<T>>` внутри `Box` ссылается на
    // инстанциацию с templateOf == rec. Это ребро НА САМ шаблон (поля инстанциации на момент
    // анализа тела ещё не заполнены, и её собственные рёбра недостоверны).
    for (auto& e : out) {
        const auto inst = reg.store().instanceOf(e.target);
        if (inst && inst->templateOf == rec) {
            e.target = rec;
        }
    }
    return m_adj.emplace(rec, std::move(out)).first->second;
}

void RefCycleHook::collectHolds(TypeId type, EdgeKind kind, std::vector<Edge>& out, bool isConst, DeclId origin) const {
    if (type == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel reg = m_actx.ctx().readTypes();
    const TypeId t = getUnqualifiedType(type);
    // Единый контракт ссылки: встроенный вид ИЛИ импортируемый шаблон с `@[ref_contract]`
    // (напр. `IntrusivePtr`) — один и тот же анализ гарантий ([fact.owner]/[fact.single-derivation]).
    const std::optional<ReferenceContract> contract = resolveReferenceContract(t, reg, m_actx.registry().annotations());
    if (contract.has_value() && contract->isReference()) {
        EdgeKind nk = kind;
        switch (contract->ownership) {
        case RefOwnership::kShared:
            nk = EdgeKind::Shared;
            break;
        case RefOwnership::kIntrusive:
            nk = EdgeKind::Intrusive;
            break;
        case RefOwnership::kUnique:
            // `unique<T[,D]>` = std::unique_ptr (указательное владение), а не inline-вложение.
            if (kind != EdgeKind::Shared && kind != EdgeKind::Intrusive) {
                nk = EdgeKind::UniquePtr;
            }
            break;
        case RefOwnership::kWeak:
        case RefOwnership::kRawPtr:
        case RefOwnership::kNativeRef:
        case RefOwnership::kMemberPtr:
        case RefOwnership::kValue:
            return; // невладеющее/наблюдающее - владельческого/размерного цикла не создаёт
        }
        collectHolds(referencePointeeOf(t, reg), nk, out, false, origin);
        return;
    }
    // value-вложение.
    if (reg.store().isRecordType(t)) {
        out.push_back(Edge{t, kind, origin});
        return;
    }
    if (reg.store().isArrayType(t)) {
        // `:Array` (mutable) → std::vector: элементы в heap, inline-размер НЕ растёт → HeapInline.
        // `:Array^` (const) → std::array: элементы inline (участвуют в размере).
        const bool inlineElems = isConst;
        const EdgeKind ek = inlineElems ? kind : (kind == EdgeKind::Inline ? EdgeKind::HeapInline : kind);
        collectHolds(reg.store().arrayElementType(t), ek, out, false, origin);
        return;
    }
    if (reg.store().isRangeType(t)) {
        // `:Range` - невладеющий view (не содержит элементы) → владельческого/размерного цикла нет.
        return;
    }
    if (isTupleType(t, reg)) {
        if (const auto* td = reg.store().getTypeDataAs<TupleTypeData>(t); td != nullptr) {
            for (const auto& el : td->elements) {
                collectHolds(el.type.getTypeId(), kind, out, false, origin);
            }
        }
        return;
    }
    if (reg.store().isNativeTemplateType(t)) {
        // Нативный контейнер по значению (`std::pair<Node, ...>`): типовые аргументы - вложены.
        for (const TypeId a : reg.store().nativeTemplateArgs(t)) {
            collectHolds(a, kind, out, false, origin);
        }
        return;
    }
    // Function/Dict/Any/... - record-тип владельчески не вложен.
}

std::string RefCycleHook::typeName(TypeId id) const {
    return m_actx.ctx().readTypes().printer().typeNameOf(id);
}

} // namespace trust
