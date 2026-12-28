// Flow-sensitive анализ инвалидации производных представлений (см.
// include/semantic/ref/dependent_flow.hpp). CFG + forward may-анализ живости + backward liveness.

#include "semantic/ref/dependent_flow.hpp"
#include "semantic/core/local_name.hpp"

#include "ir/cfg.hpp"
#include "ir/dataflow.hpp"
#include "ir/place_root.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/ident_name.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "semantic/diag.hpp"
#include "semantic/core/type_predicates.hpp"
#include "session/context.hpp"
#include "types/registry/dependent_type.hpp"
#include "types/registry/reference_contract_of.hpp"
#include "types/type_system.hpp"
#include "types/type/method_key.hpp"
#include "types/type/ref_type.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include "utils/utils.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace trust::semantic {
namespace {

using flow::ControlFlowGraph;
using flow::Direction;
using flow::FlowBlock;

/// Владеющая/наблюдающая/охраняемая ссылка: копия из разыменования — значение, не представление.
[[nodiscard]] bool isOwningReferenceType(TypeId id, const Context& ctx) {
    if (id == INVALID_TYPE_ID) {
        return false;
    }
    const std::optional<ReferenceContract> contract = resolveReferenceContract(id, ctx.readTypes(), ctx.types().annotations());
    return contract.has_value() && (contract->isManaged() || contract->guard != RefGuardKind::kNone);
}

/// Одинаковая сигнатура ПАРАМЕТРОВ двух методов (return-тип игнорируется: const/non-const
/// перегрузки пары различаются именно возвращаемым cv-квалифицированным типом).
[[nodiscard]] bool sameParamSignature(const TypeReadModel& reg, TypeId a, TypeId b) {
    const auto* fa = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(a));
    const auto* fb = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(b));
    if (fa == nullptr || fb == nullptr) {
        return false;
    }
    const auto sameType = [&](TypeId x, TypeId y) {
        if (x == y) {
            return true;
        }
        return x != INVALID_TYPE_ID && y != INVALID_TYPE_ID && reg.store().desugaredTypeId(x) == reg.store().desugaredTypeId(y);
    };
    if (fa->paramTypes.size() != fb->paramTypes.size() || fa->paramPackPosition != fb->paramPackPosition || !sameType(fa->variadicType, fb->variadicType) ||
        !sameType(fa->paramPackType, fb->paramPackType)) {
        return false;
    }
    for (std::size_t i = 0; i < fa->paramTypes.size(); ++i) {
        if (!sameType(fa->paramTypes[i], fb->paramTypes[i])) {
            return false;
        }
    }
    return true;
}

/// Регион времени жизни (порядок: scope < thread < program).
enum class Region : std::uint8_t { Scope = 0, Thread = 1, Program = 2 };

[[nodiscard]] std::string_view regionName(Region r) {
    switch (r) {
    case Region::Scope:
        return "scope";
    case Region::Thread:
        return "thread";
    case Region::Program:
        return "program";
    }
    FAULT("unknown lifetime region value {}", static_cast<int>(r));
}

/// Одно производное представление (view).
struct Instance {
    const AstNodeBase* place = nullptr;  ///< место представления (VarDecl / цель присваивания) = точка рождения
    const AstNodeBase* source = nullptr; ///< корневое место источника
    const AstNodeBase* scope = nullptr;  ///< скоуп рождения (kill на ScopeExit)
    bool weak = false;                   ///< weak-наблюдатель (иначе @[dependent@])
};

/// Факты одной функции/лямбды, собранные статически по AST.
struct FnScan {
    std::vector<Instance> inst;
    std::map<const AstNodeBase*, std::vector<int>> byPlace;  ///< view place -> instances
    std::map<const AstNodeBase*, std::vector<int>> rebindAt; ///< AssignOp -> instance
    struct CallReceiver {
        const AstNodeBase* receiver = nullptr;
        bool release = false;
    };
    std::map<const AstNodeBase*, CallReceiver> callReceiver;    ///< CallExpr -> получатель не-const вызова
    std::map<const AstNodeBase*, RefType> declKind;             ///< source kind (shared/unique/...)
    std::map<const AstNodeBase*, Region> declRegion;            ///< место -> регион
    std::map<const AstNodeBase*, const AstNodeBase*> declScope; ///< VarDecl/параметр -> скоуп объявления (nullptr — верх функции)
    /// Места, содержащие ref-захватывающую лямбду (литерал или копия) — нужны для escape
    /// при копировании/возврате/передаче, где RHS уже не FuncDecl.
    std::set<const AstNodeBase*> lambdaViews;
    std::map<const AstNodeBase*, std::vector<const AstNodeBase*>> escapeOnWrite;       ///< AssignOp -> утёкшие view places
    std::map<const AstNodeBase*, const AstNodeBase*> returnView;                       ///< JumpStmt(return) -> view place
    std::map<const AstNodeBase*, std::vector<const AstNodeBase*>> returnDependent;     ///< JumpStmt(return) -> local sources
    std::map<const AstNodeBase*, std::vector<const AstNodeBase*>> returnMutableGlobal; ///< JumpStmt(return) -> mutable global sources
    /// Сайты побега лямбды со ссылочными захватами (передача значением/возврат литерала).
    std::vector<const AstNodeBase*> escapeLambda;
    /// Вид возвращаемого типа функции (`dependent` = неэскейпящее представление).
    bool returnBorrow = false;
};

struct ViewBits {
    using State = std::vector<std::uint8_t>;
};

/// Backward liveness: «представление используется позже на некотором пути».
struct Liveness {
    using State = ViewBits::State;
    static constexpr Direction direction = Direction::Backward;

    const FnScan& fs;
    std::size_t count;

    [[nodiscard]] State boundary() const { return State(count, 0); }
    [[nodiscard]] State bottom() const { return boundary(); }
    [[nodiscard]] State unreachableState() const { return boundary(); }

    [[nodiscard]] bool join(State& dst, const State& src) const {
        bool changed = false;
        for (std::size_t i = 0; i < count; ++i) {
            if (src[i] != 0 && dst[i] == 0) {
                dst[i] = 1;
                changed = true;
            }
        }
        return changed;
    }

    [[nodiscard]] State transferElement(const MirInstruction& e, State state) const {
        const auto clearPlace = [&](const AstNodeBase* place) {
            for (std::size_t i = 0; i < count; ++i) {
                if (fs.inst[i].place == place) {
                    state[i] = 0;
                }
            }
        };
        switch (e.kind) {
        case MirOp::Read:
            for (std::size_t i = 0; i < count; ++i) {
                if (fs.inst[i].place == e.place) {
                    state[i] = 1;
                }
            }
            break;
        case MirOp::Declare:
        case MirOp::Write:
        case MirOp::Move:
        case MirOp::InitDone:
            // def представления (перепривязка/сброс). Мутация источника НЕ является def:
            // последующее использование уже инвалидированного представления должно остаться
            // видимым для liveness (иначе "используется после мутации" теряется).
            clearPlace(e.place);
            break;
        case MirOp::ScopeExit:
            for (std::size_t i = 0; i < count; ++i) {
                if (fs.inst[i].scope == e.scope) {
                    state[i] = 0;
                }
            }
            break;
        case MirOp::Call:
        case MirOp::Assert:
        case MirOp::Invariant:
        case MirOp::Terminator:
            // Контракт/вызов не переопределяют представления: чтения условия контракта
            // учтены отдельными Read-элементами.
            break;
        }
        return state;
    }
};

/// Диагностика, отложенная до сходимости (ключ дедупликации).
struct DiagKey {
    const AstNodeBase* site = nullptr;
    DiagId id = DiagId::DependentOwnerMutated;
    const AstNodeBase* view = nullptr;

    friend bool operator<(const DiagKey& a, const DiagKey& b) {
        const std::less<const AstNodeBase*> less;
        if (a.site != b.site) {
            return less(a.site, b.site);
        }
        if (a.id != b.id) {
            return static_cast<int>(a.id) < static_cast<int>(b.id);
        }
        return less(a.view, b.view);
    }
};

} // namespace

struct Forward;

class Analyzer {
  public:
    Analyzer(Context& ctx, const flow::MirModule& mir)
    : m_ctx(ctx)
    , m_attrs(ctx.attrs())
    , m_mir(mir) {}

    void run();

  private:
    Context& m_ctx;
    const AttrPool& m_attrs;
    const flow::MirModule& m_mir;

    std::vector<const FuncDecl*> m_functions;
    std::map<const FuncDecl*, FnScan> m_scans;
    /// Текущая цепочка ScopeBlock при сканировании функции (ancestor scopes).
    std::vector<const AstNodeBase*> m_scanScopes;
    mutable std::set<DiagKey> m_reported;

    void scanFunction(const FuncDecl& fn);
    void scanNode(const AstNodePtr& node, FnScan& fs, const AstNodeBase* scope);

    [[nodiscard]] bool varHasDependentAttr(const VarDecl& var) const;
    [[nodiscard]] bool varIsDependentView(const VarDecl& var) const;
    /// Единое вычисление: значение-выражение является производным представлением.
    [[nodiscard]] bool isViewExpr(const AstNodeBase* expr, const FnScan& fs) const;
    /// Единое вычисление: корневые места-источники представления, в которое вычисляется выражение.
    [[nodiscard]] std::vector<const AstNodeBase*> sourcePlacesOf(const AstNodeBase* expr, const FnScan& fs) const;
    [[nodiscard]] std::vector<const AstNodeBase*> sourcePlacesFromArgs(const CallExpr& call, const FnScan& fs) const;
    [[nodiscard]] bool methodCallIsDependent(const Binary& memberAccess, const CallExpr& call) const;
    [[nodiscard]] bool methodCallIsRelease(const Binary& memberAccess, const CallExpr& call) const;
    [[nodiscard]] bool calleeIsDependent(const AstNodeBase* callee) const;
    [[nodiscard]] bool isViewTypeId(TypeId id) const;
    /// Тип получателя member-access (`obj.m()`): из материализованного type-state операнда.
    [[nodiscard]] static TypeId receiverTypeOf(const Binary& memberAccess) noexcept;
    /// Регион источника: локальная переменная (Scope) vs module-level (Program).
    [[nodiscard]] bool sourceIsLocalPlace(const AstNodeBase* source) const;
    [[nodiscard]] bool sourceIsMutableGlobal(const AstNodeBase* source) const;
    /// true — вызов метода `obj.m(...)` мутирует получателя: не-const вызов БЕЗ аналогичного
    /// const-метода (то же имя и сигнатура параметров). Пара const/non-const (напр. `data^()`/
    /// `data()`) источник НЕ мутирует — не-const форма лишь даёт изменяемый доступ.
    [[nodiscard]] bool callMutatesReceiver(const Binary& memberAccess, const CallExpr& call) const;
    [[nodiscard]] bool hasAnalogousConstMethod(const Binary& memberAccess, std::string_view name) const;
    [[nodiscard]] bool isViewPlace(const FnScan& fs, const AstNodeBase* decl) const;
    [[nodiscard]] static std::string normalizeMethodName(std::string_view name);
    [[nodiscard]] Region regionOfVar(const VarDecl& var) const;

    [[nodiscard]] static const AstNodeBase* resolveSource(const FnScan& fs, const AstNodeBase* place);
    void addInstance(FnScan& fs, const AstNodeBase* place, const AstNodeBase* source, const AstNodeBase* scope, bool weak);
    void addDependentInstances(FnScan& fs, const AstNodeBase* place, const std::vector<const AstNodeBase*>& sources, const AstNodeBase* scope,
                               bool weak = false);
    /// Захваты по ссылке — представления на источники: место — переменная/цель хранения лямбды.
    void addRefLambdaViews(FnScan& fs, const AstNodeBase* place, const FuncDecl& lambda, const AstNodeBase* scope);
    /// Побег лямбды со ссылочными захватами (передача значением/возврат литерала).
    void addLambdaEscape(FnScan& fs, const AstNodeBase* site);
    /// true — цель присваивания живёт ДОЛЬШЕ текущего скоупа создания лямбды
    /// (параметр/переменная внешнего скоупа либо не-локальное/модульное место).
    [[nodiscard]] bool assignmentTargetOutlives(const FnScan& fs, const AstNodeBase* target, const AstNodeBase* scope) const;
    void analyzeFunction(const FuncDecl& fn, const ControlFlowGraph& cfg);
    void checkLifetime(const VarDecl& var, std::optional<RefType> kind);

    [[nodiscard]] bool markReported(const AstNodeBase* site, DiagId id, const AstNodeBase* view) const {
        return m_reported.insert(DiagKey{site, id, view}).second;
    }

    void reportMoved(const AstNodeBase* site, const AstNodeBase* view, const std::string& source) const {
        if (markReported(site, DiagId::DependentOwnerMoved, view)) {
            m_ctx.report(site->range(), DiagId::DependentOwnerMoved, "cannot move/swap source '{}' while a derived view is alive", source);
        }
    }
    void reportMutated(const AstNodeBase* site, const AstNodeBase* view, const std::string& source) const {
        if (markReported(site, DiagId::DependentOwnerMutated, view)) {
            m_ctx.report(site->range(), DiagId::DependentOwnerMutated, "cannot mutate source '{}' while a derived view is alive", source);
        }
    }
    void reportDependent(const AstNodeBase* site, const AstNodeBase* view, const std::string& source, const std::string& dep) const {
        if (markReported(site, DiagId::Dependent, view)) {
            m_ctx.report(site->range(), DiagId::Dependent,
                         "cannot change the owner '{}' while dependent variable(s) '{}' are alive; release the borrow first (e.g. '{} = _;')", source, dep,
                         dep);
        }
    }
    void reportRegion(const AstNodeBase* site, const AstNodeBase* view, const std::string& viewName, Region viewRegion, const std::string& source,
                      Region sourceRegion) const {
        if (markReported(site, DiagId::DependentRegionMismatch, view)) {
            m_ctx.report(site->range(), DiagId::DependentRegionMismatch, "derived view '{}' (region '{}') outlives its source '{}' (region '{}')", viewName,
                         regionName(viewRegion), source, regionName(sourceRegion));
        }
    }
    void reportLifetime(const AstNodeBase* site, const AstNodeBase* view, const std::string& viewName, Region own, const std::string& area) const {
        if (markReported(site, DiagId::DependentRegionMismatch, view)) {
            m_ctx.report(site->range(), DiagId::DependentRegionMismatch, "derived view '{}' (region '{}') exceeds its declared lifetime area '{}'", viewName,
                         regionName(own), area);
        }
    }
    void reportEscapeStored(const AstNodeBase* site, const AstNodeBase* view, const std::string& source) const {
        if (markReported(site, DiagId::DependentEscape, view)) {
            m_ctx.report(site->range(), DiagId::DependentEscape, "derived view escapes its scope (stored into a non-view place); source '{}'", source);
        }
    }
    void reportEscapeReturned(const AstNodeBase* site, const AstNodeBase* view, const std::string& source) const {
        if (markReported(site, DiagId::DependentEscape, view)) {
            m_ctx.report(site->range(), DiagId::DependentEscape, "derived view '{}' escapes its scope (returned); source '{}'",
                         bareLocalName(requiredText(*view)), source);
        }
    }
    /// Возврат ВЫРАЖЕНИЯ-представления (без промежуточного места), напр. `return :std::string_view(local)`.
    void reportEscapeReturnedExpr(const AstNodeBase* site, const std::string& source) const {
        if (markReported(site, DiagId::DependentEscape, nullptr)) {
            m_ctx.report(site->range(), DiagId::DependentEscape, "derived view escapes its scope (returned); source '{}'", source);
        }
    }
    /// Возврат view, указывающего в изменяемый глобальный источник: объявите его const (`^`) или
    /// `@[comptime@]`, либо не выносите view за пределы выражения.
    void reportEscapeMutableGlobal(const AstNodeBase* site, const std::string& source) const {
        if (markReported(site, DiagId::DependentEscape, nullptr)) {
            m_ctx.report(site->range(), DiagId::DependentEscape,
                         "derived view escapes its scope (returned); source '{}' is a mutable global — declare it const ('{}^') or '@[comptime@]'", source,
                         source);
        }
    }

    friend struct Forward;
};

std::string Analyzer::normalizeMethodName(std::string_view name) {
    std::string r(name);
    if (!r.empty() && r[0] == '.') {
        r.erase(0, 1);
    }
    if (utils::isConstName(r)) {
        r.pop_back();
    }
    return r;
}

bool Analyzer::varHasDependentAttr(const VarDecl& var) const {
    return hasDependentAnnotation(var, var.m_type ? var.m_type->as_attr() : nullptr, m_attrs);
}

namespace {

/// Значение элемента контейнерного литерала/аргумента: снимает обёртки CallArgument/ElementMember/
/// именованного `name = value` (AssignOp).
[[nodiscard]] const AstNodeBase* unwrapElementValue(const AstNodeBase* node) {
    while (node != nullptr) {
        if (node->is<CallArgument>()) {
            node = ast::callArgumentValueOf(node);
            continue;
        }
        if (node->is<ElementMember>()) {
            node = node->as<ElementMember>()->m_value.get();
            continue;
        }
        if (node->kind() == ParserToken::Kind::AssignOp) {
            const auto* binary = node->as<Binary>();
            if (binary == nullptr || binary->m_right == nullptr) {
                return nullptr;
            }
            node = binary->m_right.get();
            continue;
        }
        return node;
    }
    return nullptr;
}

} // namespace

namespace {
bool lambdaHasRefCapture(const FuncDecl& lambda);
} // namespace

bool Analyzer::isViewTypeId(TypeId id) const {
    return isDependentViewType(id, m_ctx.readTypes(), m_ctx.types().annotations());
}

TypeId Analyzer::receiverTypeOf(const Binary& memberAccess) noexcept {
    return memberAccess.m_left != nullptr ? ast::materializedValueType(*memberAccess.m_left).getTypeId() : INVALID_TYPE_ID;
}

bool Analyzer::varIsDependentView(const VarDecl& var) const {
    if (varHasDependentAttr(var)) {
        return true;
    }
    const TypeId vt = var.inferredType.getTypeId();
    return vt != INVALID_TYPE_ID && isViewTypeId(vt);
}

bool Analyzer::calleeIsDependent(const AstNodeBase* callee) const {
    if (callee == nullptr || callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const auto* ident = callee->as<IdentName>();
    if (ident == nullptr || ident->resolvedDecl == nullptr) {
        return false;
    }
    return m_ctx.types().annotations().isDependentFunction(declarationIdOf(*ident->resolvedDecl));
}

bool Analyzer::methodCallIsDependent(const Binary& memberAccess, const CallExpr& call) const {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const TypeId receiver = receiverTypeOf(memberAccess);
    if (receiver == INVALID_TYPE_ID) {
        return false;
    }
    const TypeReadModel reg = m_ctx.readTypes();
    const auto& facts = m_ctx.types().annotations();
    const std::string name = normalizeMethodName(requiredText(*call.m_callee));
    const auto methodRef = reg.methods().findMethodInfo(receiver, name);
    if (methodRef.has_value()) {
        for (const CallableOverload& entry : methodRef->entries) {
            if (facts.isDependentFunction(entry.decl)) {
                return true;
            }
        }
    }
    // Возвращаемая ссылка/view зависимого класса — представление, зависимое от получателя.
    // `resultState` — авторитетный type-state вызова; `resultType` зеркалит тип-цель, пока state не материализован.
    TypeId result = call.resultState.getTypeId();
    if (result == INVALID_TYPE_ID) {
        result = memberAccess.resultType.getTypeId();
    }
    if (result != INVALID_TYPE_ID && isDependentTypeContract(receiver, reg, facts) && isViewValueType(result, reg, facts)) {
        return true;
    }
    return false;
}

bool Analyzer::methodCallIsRelease(const Binary& memberAccess, const CallExpr& call) const {
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const TypeId receiver = receiverTypeOf(memberAccess);
    if (receiver == INVALID_TYPE_ID) {
        return false;
    }
    const TypeReadModel reg = m_ctx.readTypes();
    const std::string name = normalizeMethodName(requiredText(*call.m_callee));
    const auto methodRef = reg.methods().findMethodInfo(receiver, name);
    if (!methodRef.has_value()) {
        return false;
    }
    const auto& facts = m_ctx.types().annotations();
    for (const CallableOverload& entry : methodRef->entries) {
        if (facts.isReleaseMethod(entry.decl)) {
            return true;
        }
    }
    return false;
}

bool Analyzer::isViewExpr(const AstNodeBase* expr, const FnScan& fs) const {
    if (expr == nullptr) {
        return false;
    }
    if (expr->is<FuncDecl>()) {
        return lambdaHasRefCapture(*expr->as<FuncDecl>());
    }
    // Владеющая копия из `*ref` (weak-upgrade `*w` → shared, `*unique`, `*shared` → значение)
    // НЕ является представлением: это значение/владеющая обёртка (DEPENDENT_CHECKER §5).
    if (expr->is<RefTakeExpr>()) {
        const TypeId taken = ast::materializedValueType(*expr).getTypeId();
        if (taken != INVALID_TYPE_ID && isOwningReferenceType(taken, m_ctx)) {
            return false;
        }
    }
    if (expr->is<DictLiteralNode>()) {
        const auto& dl = *expr->as<DictLiteralNode>();
        if (isViewTypeId(ast::materializedValueType(dl).getTypeId())) {
            return true;
        }
        for (const AstNodePtr& element : dl.m_body) {
            const AstNodeBase* value = unwrapElementValue(element.get());
            if (value != nullptr && isViewExpr(value, fs)) {
                return true;
            }
        }
        return false;
    }
    const AstNodeBase* place = flow::placeRoot(expr);
    if (place != nullptr && fs.byPlace.contains(place)) {
        return true;
    }
    if (expr->kind() == ParserToken::Kind::MemberAccess) {
        const auto& binary = *expr->as<Binary>();
        if (binary.m_right != nullptr) {
            if (binary.m_right->kind() == ParserToken::Kind::CallExpr && methodCallIsDependent(binary, *binary.m_right->as<CallExpr>())) {
                return true;
            }
            const TypeId memberResult = ast::materializedValueType(*binary.m_right).getTypeId();
            if (memberResult != INVALID_TYPE_ID && isViewTypeId(memberResult)) {
                return true;
            }
        }
    }
    if (expr->kind() == ParserToken::Kind::CallExpr) {
        if (calleeIsDependent(expr->as<CallExpr>()->m_callee.get())) {
            return true;
        }
    }
    const TypeId type = ast::materializedValueType(*expr).getTypeId();
    if (type != INVALID_TYPE_ID && isViewTypeId(type)) {
        return true;
    }
    if (expr->kind() == ParserToken::Kind::ArrayAccess) {
        // Срез Array/строка `a[i..j]` → невладеющий std::span (если тип результата не материализован).
        const auto& binary = *expr->as<Binary>();
        const AstNodeBase* index = !binary.m_indices.empty() ? binary.m_indices.front().get() : binary.m_right.get();
        if (index != nullptr && index->kind() == ParserToken::Kind::RangeExpr) {
            const TypeId container = binary.lhsType.getTypeId();
            const bool tensor = container != INVALID_TYPE_ID && m_ctx.readTypes().store().isTensorType(m_ctx.readTypes().store().desugaredTypeId(container));
            return !tensor;
        }
    }
    return false;
}

bool Analyzer::hasAnalogousConstMethod(const Binary& memberAccess, std::string_view name) const {
    const TypeId receiver = receiverTypeOf(memberAccess);
    if (receiver == INVALID_TYPE_ID) {
        return false;
    }
    const TypeReadModel reg = m_ctx.readTypes();
    const auto nonConst = reg.methods().findMethodInfo(receiver, trustMethodKey(std::string(name), /*isConst=*/false));
    const auto constRef = reg.methods().findMethodInfo(receiver, trustMethodKey(std::string(name), /*isConst=*/true));
    if (!nonConst.has_value() || nonConst->key.isConst || !constRef.has_value() || !constRef->key.isConst) {
        return false;
    }
    for (const CallableOverload& nc : nonConst->entries) {
        for (const CallableOverload& c : constRef->entries) {
            if (sameParamSignature(reg, nc.signature, c.signature)) {
                return true;
            }
        }
    }
    return false;
}

bool Analyzer::callMutatesReceiver(const Binary& memberAccess, const CallExpr& call) const {
    // Явный признак const-вызова на самом узле (`obj.method^()`).
    if (call.has_attr(m_attrs, attr::Const)) {
        return false;
    }
    if (!call.m_callee) {
        return false;
    }
    const std::string rawName(requiredText(*call.m_callee));
    if (rawName.find('^') != std::string::npos) {
        return false;
    }
    // Объявленный const-метод вызывается обычным именем (без `^`): константность берём из
    // таблицы методов ПОЛУЧАТЕЛЯ (тип получателя материализован семантикой).
    if (memberAccess.m_left != nullptr && isConstReceiver(ast::materializedValueType(*memberAccess.m_left))) {
        return false; // const-получатель не мутируется (выбор const-перегрузки — см. method_call_typer)
    }
    const TypeId receiver = receiverTypeOf(memberAccess);
    if (receiver == INVALID_TYPE_ID) {
        return true; // тип получателя неизвестен — консервативно считаем вызов мутацией
    }
    const std::string name(rawName.front() == '.' ? rawName.substr(1) : rawName);
    const auto ref = m_ctx.readTypes().methods().findMethodInfo(receiver, name);
    if (ref.has_value() && ref->key.isConst) {
        return false;
    }
    // Не-const метод с аналогичным const-методом (const/non-const пара, напр. `data() const` и
    // `data()`) — не мутация источника: изменяемый доступ контролируется @[dependent@]-view.
    return !hasAnalogousConstMethod(memberAccess, name);
}

bool Analyzer::isViewPlace(const FnScan& fs, const AstNodeBase* decl) const {
    return decl != nullptr && fs.byPlace.count(decl) != 0;
}

std::vector<const AstNodeBase*> Analyzer::sourcePlacesFromArgs(const CallExpr& call, const FnScan& fs) const {
    std::vector<const AstNodeBase*> out;
    if (!call.m_args) {
        return out;
    }
    const auto addSource = [&out](const AstNodeBase* source) {
        if (source != nullptr && std::find(out.begin(), out.end(), source) == out.end()) {
            out.push_back(source);
        }
    };
    for (const AstNodePtr& arg : *call.m_args) {
        const AstNodeBase* value = unwrapElementValue(arg.get());
        if (value == nullptr) {
            continue;
        }
        if (isViewExpr(value, fs)) {
            for (const AstNodeBase* source : sourcePlacesOf(value, fs)) {
                addSource(source);
            }
            continue;
        }
        const AstNodeBase* place = flow::placeRoot(value);
        if (place == nullptr) {
            continue;
        }
        const auto it = fs.byPlace.find(place);
        if (it != fs.byPlace.end() && !it->second.empty()) {
            for (const int idx : it->second) {
                addSource(fs.inst[static_cast<std::size_t>(idx)].source);
            }
        } else {
            addSource(place);
        }
    }
    return out;
}

std::vector<const AstNodeBase*> Analyzer::sourcePlacesOf(const AstNodeBase* expr, const FnScan& fs) const {
    std::vector<const AstNodeBase*> out;
    expr = unwrapElementValue(expr);
    if (expr == nullptr) {
        return out;
    }
    const auto add = [&out](const AstNodeBase* place) {
        if (place != nullptr && std::find(out.begin(), out.end(), place) == out.end()) {
            out.push_back(place);
        }
    };
    const auto addPlaceSources = [&](const AstNodeBase* place) {
        if (place == nullptr) {
            return;
        }
        const auto it = fs.byPlace.find(place);
        if (it != fs.byPlace.end() && !it->second.empty()) {
            for (const int idx : it->second) {
                add(fs.inst[static_cast<std::size_t>(idx)].source);
            }
            return;
        }
        add(place);
    };
    if (expr->kind() == ParserToken::Kind::Ident) {
        addPlaceSources(flow::placeRoot(expr));
        return out;
    }
    if (expr->kind() == ParserToken::Kind::MemberAccess) {
        const auto& binary = *expr->as<Binary>();
        if (binary.m_right != nullptr && binary.m_right->kind() == ParserToken::Kind::CallExpr && isViewExpr(expr, fs)) {
            for (const AstNodeBase* source : sourcePlacesOf(binary.m_left.get(), fs)) {
                add(source);
            }
        }
        return out;
    }
    if (expr->kind() == ParserToken::Kind::ArrayAccess) {
        const auto& binary = *expr->as<Binary>();
        if (isViewExpr(expr, fs)) {
            for (const AstNodeBase* source : sourcePlacesOf(binary.m_left.get(), fs)) {
                add(source);
            }
        }
        return out;
    }
    if (expr->kind() == ParserToken::Kind::CallExpr) {
        if (!isViewExpr(expr, fs)) {
            return out;
        }
        for (const AstNodeBase* source : sourcePlacesFromArgs(*expr->as<CallExpr>(), fs)) {
            add(source);
        }
        return out;
    }
    if (expr->is<DictLiteralNode>()) {
        if (!isViewExpr(expr, fs)) {
            return out;
        }
        const auto& dl = *expr->as<DictLiteralNode>();
        const auto addPlaceOrView = [&](const AstNodeBase* value) {
            if (value == nullptr) {
                return;
            }
            if (isViewExpr(value, fs)) {
                for (const AstNodeBase* source : sourcePlacesOf(value, fs)) {
                    add(source);
                }
                return;
            }
            addPlaceSources(flow::placeRoot(value));
        };
        const bool typedConstruction = dl.prefix || dl.m_type != nullptr;
        for (const AstNodePtr& element : dl.m_body) {
            const AstNodeBase* value = unwrapElementValue(element.get());
            if (value == nullptr) {
                continue;
            }
            if (typedConstruction) {
                addPlaceOrView(value);
            } else if (isViewExpr(value, fs)) {
                for (const AstNodeBase* source : sourcePlacesOf(value, fs)) {
                    add(source);
                }
            }
        }
        return out;
    }
    if (expr->is<RefMakeExpr>() || expr->is<RefTakeExpr>()) {
        const auto* seq = expr->as<Sequence>();
        if (seq != nullptr) {
            for (const AstNodePtr& operand : seq->m_body) {
                if (operand == nullptr) {
                    continue;
                }
                for (const AstNodeBase* source : sourcePlacesOf(operand.get(), fs)) {
                    add(source);
                }
            }
        }
        return out;
    }
    addPlaceSources(flow::placeRoot(expr));
    return out;
}

bool Analyzer::sourceIsLocalPlace(const AstNodeBase* source) const {
    if (source == nullptr || !source->is<VarDecl>()) {
        return false; // параметр живёт весь вызов; глобал — Program
    }
    return regionOfVar(*source->as<VarDecl>()) == Region::Scope;
}

bool Analyzer::sourceIsMutableGlobal(const AstNodeBase* source) const {
    if (source == nullptr || !source->is<VarDecl>()) {
        return false;
    }
    const auto& var = *source->as<VarDecl>();
    // Любой НЕлокальный (module-level: program/thread) источник изменяем, пока не помечен const/comptime.
    if (regionOfVar(var) == Region::Scope) {
        return false;
    }
    return !var.has_attr(m_attrs, attr::Const) && !var.has_attr(m_attrs, attr::Comptime);
}

Region Analyzer::regionOfVar(const VarDecl& var) const {
    if (var.has_attr(m_attrs, attr::ThreadLocal)) {
        return Region::Thread;
    }
    // Модульный уровень штампуется загрузчиком (`AstNodeBase::module`); локальные — Scope.
    if (var.module.isValid()) {
        return Region::Program;
    }
    return Region::Scope;
}

const AstNodeBase* Analyzer::resolveSource(const FnScan& fs, const AstNodeBase* place) {
    // Транзитивность (view-of-view): сводим к КОРНЕВОМУ источнику.
    std::set<const AstNodeBase*> seen;
    while (place != nullptr && seen.insert(place).second) {
        const auto it = fs.byPlace.find(place);
        if (it == fs.byPlace.end() || it->second.empty()) {
            break;
        }
        const Instance& v = fs.inst[static_cast<std::size_t>(it->second.front())];
        if (v.source == place) {
            break;
        }
        place = v.source;
    }
    return place;
}

void Analyzer::addInstance(FnScan& fs, const AstNodeBase* place, const AstNodeBase* source, const AstNodeBase* scope, bool weak) {
    if (place == nullptr || source == nullptr || place == source) {
        return;
    }
    const int idx = static_cast<int>(fs.inst.size());
    fs.inst.push_back(Instance{.place = place, .source = source, .scope = scope, .weak = weak});
    fs.byPlace[place].push_back(idx);
}

void Analyzer::addDependentInstances(FnScan& fs, const AstNodeBase* place, const std::vector<const AstNodeBase*>& sources, const AstNodeBase* scope,
                                     bool weak) {
    for (const AstNodeBase* source : sources) {
        if (source == nullptr) {
            continue;
        }
        const AstNodeBase* resolved = weak ? source : resolveSource(fs, source);
        addInstance(fs, place, resolved, scope, weak);
    }
}

namespace {

/// Есть ли у лямбды хотя бы один захват по ссылке (владелец факта — Capture::m_refCapture).
bool lambdaHasRefCapture(const FuncDecl& lambda) {
    if (!lambda.isLambda() || !lambda.m_captures) {
        return false;
    }
    for (const auto& cap : *lambda.m_captures) {
        if (cap && cap->is<Capture>() && cap->as<Capture>()->isReferenceCapture()) {
            return true;
        }
    }
    return false;
}

} // namespace

void Analyzer::addRefLambdaViews(FnScan& fs, const AstNodeBase* place, const FuncDecl& lambda, const AstNodeBase* scope) {
    // Лямбда со ссылочными захватами — живое представление каждого источника, пока живо
    // значение-лямбда (место `place`): мутация/перемещение источника диагностируются [fact.delegated]/[layer.syntax-semantics-boundary].
    if (place == nullptr || !lambdaHasRefCapture(lambda)) {
        return;
    }
    fs.lambdaViews.insert(place);
    for (const auto& cap : *lambda.m_captures) {
        if (!cap || !cap->is<Capture>()) {
            continue;
        }
        const auto& arg = *cap->as<Capture>();
        if (!arg.isReferenceCapture() || arg.resolvedDecl == nullptr) {
            continue;
        }
        addInstance(fs, place, arg.resolvedDecl, scope, /*weak=*/false);
    }
}

void Analyzer::addLambdaEscape(FnScan& fs, const AstNodeBase* site) {
    if (site != nullptr) {
        fs.escapeLambda.push_back(site);
    }
}

bool Analyzer::assignmentTargetOutlives(const FnScan& fs, const AstNodeBase* target, const AstNodeBase* scope) const {
    if (target == nullptr) {
        return true; // неразрешённая цель: не считаем её локальной (диагностика уже есть)
    }
    // Параметр живёт весь вызов функции: при создании лямбды во вложенном блоке
    // сохранение в параметр переживает источник.
    if (target->is<Parameter>()) {
        return scope != nullptr;
    }
    const auto it = fs.declScope.find(target);
    if (it == fs.declScope.end()) {
        return true; // модульная/внешняя переменная либо нелокальное место
    }
    return it->second != scope; // объявление во внешнем ScopeBlock живёт дольше
}

void Analyzer::scanFunction(const FuncDecl& fn) {
    FnScan fs;
    // Возврат представления из функции — только при `@[dependent@]` на объявлении/возвращаемом типе.
    fs.returnBorrow = hasDependentAnnotation(fn, fn.m_type ? fn.m_type->as_attr() : nullptr, m_attrs);
    // Параметры принадлежат верхнему скоупу функции (nullptr) — цель присваивания
    // ref-лямбды из вложенного блока переживает источник.
    if (fn.m_params) {
        for (const AstNodePtr& p : *fn.m_params) {
            if (p && p->is<Parameter>()) {
                fs.declScope[p.get()] = nullptr;
            }
        }
    }
    m_scanScopes.clear();
    if (fn.hasBody()) {
        for (const AstNodePtr& stmt : *fn.body()) {
            scanNode(stmt, fs, nullptr);
        }
    }
    m_scans[&fn] = std::move(fs);
}

void Analyzer::scanNode(const AstNodePtr& node, FnScan& fs, const AstNodeBase* scope) {
    if (!node) {
        return;
    }
    if (node->is<FuncDecl>() || node->is<RecordDecl>() || node->is<ClassDecl>()) {
        return; // тела вложенных функций/лямбд — отдельный анализ
    }
    const bool ownsScope = node->kind() == ParserToken::Kind::ScopeBlock || node->kind() == ParserToken::Kind::WithStmt;
    if (ownsScope) {
        scope = node.get();
        m_scanScopes.push_back(node.get());
    }
    // RAII: ScopeBlock выходит из цепочки на ЛЮБОМ раннем return.
    struct ScopePop {
        std::vector<const AstNodeBase*>& stack;
        bool active;
        ~ScopePop() {
            if (active) {
                stack.pop_back();
            }
        }
    } scopePop{m_scanScopes, ownsScope};
    if (node->is<VarDecl>()) {
        const auto& var = *node->as<VarDecl>();
        std::optional<RefType> kind = refKindOfAttr(m_attrs, var);
        if (!kind.has_value() && var.m_type) {
            kind = refKindOfTypeSpec(var.m_type.get(), m_attrs);
        }
        checkLifetime(var, kind);
        if (kind.has_value()) {
            fs.declKind[&var] = *kind;
        }
        fs.declRegion[&var] = regionOfVar(var);
        fs.declScope[&var] = scope;
        if (kind.has_value()) {
            const bool owner = referenceContractOf(*kind).has(kCapStrongOwner);
            TRUST_DEBUG("dependent", "decl '{}' kind={} owner={} region={}", bareLocalName(var.text()), refTypeName(*kind), owner ? "yes" : "no",
                        regionName(regionOfVar(var)));
        }
        const AstNodeBase* init = var.m_initializer.get();
        const AstNodeBase* initView = (init != nullptr && !init->is<FuncDecl>()) ? flow::placeRoot(init) : nullptr;
        const bool copiesRefLambda = initView != nullptr && fs.lambdaViews.contains(initView);
        bool weak = false;
        if (init != nullptr && init->is<RefMakeExpr>()) {
            const auto& seq = *init->as<Sequence>();
            const TypeId makeTypeId = init->as<RefMakeExpr>()->m_resultType.getTypeId();
            const std::optional<ReferenceContract> makeContract = resolveReferenceContract(makeTypeId, m_ctx.readTypes(), m_ctx.types().annotations());
            weak = makeContract.has_value() && makeContract->has(kCapObserver);
            std::vector<const AstNodeBase*> sources;
            if (!seq.m_body.empty()) {
                const AstNodeBase* operand = seq.m_body[0].get();
                const AstNodeBase* place = flow::placeRoot(operand);
                if (place != nullptr) {
                    if (weak) {
                        sources.push_back(place);
                    } else {
                        sources = sourcePlacesOf(operand, fs);
                    }
                }
            }
            if (weak) {
                addDependentInstances(fs, &var, sources, scope, true);
            } else if (varIsDependentView(var)) {
                // `@[dependent@]`-переменная, инициализированная займом `&`: представление источника.
                addDependentInstances(fs, &var, sources, scope, false);
            }
        } else if (init != nullptr && !copiesRefLambda && (varIsDependentView(var) || isViewExpr(init, fs) || (!(init->is<RefTakeExpr>() && [&]() {
                                                               const TypeId taken = ast::materializedValueType(*init).getTypeId();
                                                               return isOwningReferenceType(taken, m_ctx);
                                                           }()) && isViewPlace(fs, initView)))) {
            addDependentInstances(fs, &var, sourcePlacesOf(init, fs), scope, false);
        }
        // Лямбда со ссылочными захватами, сохранённая в переменной, — представление источников.
        if (init != nullptr && init->is<FuncDecl>()) {
            addRefLambdaViews(fs, &var, *init->as<FuncDecl>(), scope);
        } else if (copiesRefLambda) {
            fs.lambdaViews.insert(&var); // копия ref-лямбды остаётся ref-лямбдой
            if (const auto it = fs.byPlace.find(initView); it != fs.byPlace.end()) {
                for (const int idx : it->second) {
                    addInstance(fs, &var, fs.inst[static_cast<std::size_t>(idx)].source, scope, fs.inst[static_cast<std::size_t>(idx)].weak);
                }
            }
        }
    }
    if (node->kind() == ParserToken::Kind::AssignOp) {
        const auto& b = *node->as<Binary>();
        const AstNodeBase* lhs = flow::placeRoot(b.m_left.get());
        const AstNodeBase* rhs = b.m_right.get();
        const bool reset = rhs == nullptr || isNoneMarker(rhs);
        std::optional<ReferenceContract> rhsMakeContract;
        if (!reset && rhs != nullptr && rhs->is<RefMakeExpr>()) {
            rhsMakeContract = resolveReferenceContract(rhs->as<RefMakeExpr>()->m_resultType.getTypeId(), m_ctx.readTypes(), m_ctx.types().annotations());
        }
        const bool rhsWeak = rhsMakeContract.has_value() && rhsMakeContract->has(kCapObserver);
        const bool lhsDependent = !reset && lhs != nullptr && lhs->kind() == ParserToken::Kind::VarDecl && varIsDependentView(*lhs->as<VarDecl>());
        const bool rhsDependent = !reset && (lhsDependent || (rhs != nullptr && isViewExpr(rhs, fs)));
        const AstNodeBase* rhsView = (rhs != nullptr && rhs->kind() == ParserToken::Kind::Ident) ? flow::placeRoot(rhs) : nullptr;
        const bool rhsIsRefLambda = !reset && ((rhs != nullptr && rhs->is<FuncDecl>() && lambdaHasRefCapture(*rhs->as<FuncDecl>())) ||
                                               (rhsView != nullptr && fs.lambdaViews.contains(rhsView)));
        if (lhs != nullptr) {
            // lhs — проекция (`s.field`, `a[i]`): представление уходит в агрегат, а не
            // перепривязывает переменную.
            const bool projectedLhs = b.m_left && b.m_left->kind() != ParserToken::Kind::Ident;
            if (rhsIsRefLambda) {
                // Присваивание/копирование ref-лямбды: локальная переменная ТОГО ЖЕ скоупа —
                // представление; проекция (поле/элемент) или цель, живущая дольше источника
                // (параметр/внешняя/модульная переменная), — побег.
                if (projectedLhs || assignmentTargetOutlives(fs, lhs, scope)) {
                    addLambdaEscape(fs, node.get());
                } else if (rhs != nullptr && rhs->is<FuncDecl>()) {
                    addRefLambdaViews(fs, lhs, *rhs->as<FuncDecl>(), scope);
                    auto& rebindSlots = fs.rebindAt[node.get()];
                    for (std::size_t idx = 0; idx < fs.inst.size(); ++idx) {
                        if (fs.inst[idx].place == lhs) {
                            rebindSlots.push_back(static_cast<int>(idx));
                        }
                    }
                } else {
                    // Копия ref-лямбды-значения: переносим все её источники.
                    fs.lambdaViews.insert(lhs);
                    if (const auto it = fs.byPlace.find(rhsView); it != fs.byPlace.end()) {
                        auto& rebindSlots = fs.rebindAt[node.get()];
                        for (const int idx : it->second) {
                            const std::size_t before = fs.inst.size();
                            addInstance(fs, lhs, fs.inst[static_cast<std::size_t>(idx)].source, scope, fs.inst[static_cast<std::size_t>(idx)].weak);
                            if (fs.inst.size() > before) {
                                rebindSlots.push_back(static_cast<int>(before));
                            }
                        }
                    }
                }
            } else if (rhsDependent && projectedLhs && rhsView != nullptr && fs.byPlace.count(rhsView) != 0) {
                fs.escapeOnWrite[node.get()].push_back(rhsView);
            } else if ((rhsDependent || rhsWeak) && lhs != nullptr) {
                std::vector<const AstNodeBase*> sources;
                if (rhsWeak) {
                    if (rhsView != nullptr) {
                        sources.push_back(rhsView);
                    }
                } else {
                    sources = sourcePlacesOf(rhs, fs);
                }
                const std::size_t before = fs.inst.size();
                addDependentInstances(fs, lhs, sources, scope, rhsWeak);
                if (!projectedLhs && fs.inst.size() > before) {
                    auto& rebindSlots = fs.rebindAt[node.get()];
                    for (std::size_t idx = before; idx < fs.inst.size(); ++idx) {
                        rebindSlots.push_back(static_cast<int>(idx));
                    }
                }
            }
        }
    }
    if (node->kind() == ParserToken::Kind::MemberAccess) {
        const auto& b = *node->as<Binary>();
        if (b.m_right && b.m_right->kind() == ParserToken::Kind::CallExpr) {
            const auto& call = *b.m_right->as<CallExpr>();
            if (callMutatesReceiver(b, call)) {
                if (const AstNodeBase* receiver = flow::placeRoot(b.m_left.get())) {
                    fs.callReceiver[b.m_right.get()] = FnScan::CallReceiver{receiver, methodCallIsRelease(b, call)};
                    const TypeReadModel reg = m_ctx.readTypes();
                    const TypeId receiverType = receiverTypeOf(b);
                    const bool holdsViews = receiverType != INVALID_TYPE_ID && containerHoldsDependentElements(receiverType, reg, m_ctx.types().annotations());
                    if (holdsViews && call.m_args) {
                        std::vector<const AstNodeBase*> sources;
                        for (const AstNodePtr& arg : *call.m_args) {
                            const AstNodeBase* value = unwrapElementValue(arg.get());
                            if (value == nullptr || !isViewExpr(value, fs)) {
                                continue;
                            }
                            for (const AstNodeBase* source : sourcePlacesOf(value, fs)) {
                                if (source != nullptr && std::find(sources.begin(), sources.end(), source) == sources.end()) {
                                    sources.push_back(source);
                                }
                            }
                        }
                        addDependentInstances(fs, receiver, sources, scope, false);
                    }
                }
            }
        }
    }
    if (node->kind() == ParserToken::Kind::AppendStmt) {
        const auto& b = *node->as<Binary>();
        const AstNodeBase* receiver = flow::placeRoot(b.m_left.get());
        const AstNodeBase* value = b.m_right.get();
        const TypeId receiverType = b.m_left != nullptr ? ast::materializedValueType(*b.m_left).getTypeId() : INVALID_TYPE_ID;
        const TypeReadModel reg = m_ctx.readTypes();
        const bool holdsViews = receiverType != INVALID_TYPE_ID && containerHoldsDependentElements(receiverType, reg, m_ctx.types().annotations());
        if (holdsViews && receiver != nullptr && value != nullptr && isViewExpr(value, fs)) {
            addDependentInstances(fs, receiver, sourcePlacesOf(value, fs), scope, false);
        }
    }
    if (node->is<CallExpr>()) {
        // Передача ref-лямбды аргументом-значением: callee может сохранить её дольше источника,
        // межпроцедурные эффекты не моделируются — поэтому это побег, а не временное view.
        const auto& call = *node->as<CallExpr>();
        if (call.m_args) {
            for (const auto& arg : *call.m_args) {
                const AstNodeBase* value = ast::callArgumentValueOf(arg.get());
                if (value != nullptr && value->is<FuncDecl>() && lambdaHasRefCapture(*value->as<FuncDecl>())) {
                    addLambdaEscape(fs, value);
                } else if (value != nullptr) {
                    const AstNodeBase* view = flow::placeRoot(value);
                    if (view != nullptr && fs.lambdaViews.contains(view)) {
                        addLambdaEscape(fs, value);
                    }
                }
            }
        }
    }
    if (node->is<JumpStmt>()) {
        const auto& jump = *node->as<JumpStmt>();
        if (jump.kind() == ParserToken::Kind::ReturnStmt && jump.m_value) {
            if (jump.m_value->is<FuncDecl>() && lambdaHasRefCapture(*jump.m_value->as<FuncDecl>())) {
                addLambdaEscape(fs, jump.m_value.get());
            }
            const AstNodeBase* view = flow::placeRoot(jump.m_value.get());
            if (view != nullptr && fs.byPlace.count(view) != 0) {
                fs.returnView[&jump] = view;
            } else if (isViewExpr(jump.m_value.get(), fs)) {
                // Возврат ВЫРАЖЕНИЯ-представления (`return :std::string_view(s)`, `return s.chars()`):
                // побег — только от локального источника; глобальный источник допустим, пока он
                // неизменяем (const-binding/`@[comptime@]`), иначе — явная диагностика.
                auto& localSources = fs.returnDependent[jump.m_value.get()];
                auto& globalSources = fs.returnMutableGlobal[jump.m_value.get()];
                for (const AstNodeBase* source : sourcePlacesOf(jump.m_value.get(), fs)) {
                    if (sourceIsLocalPlace(source)) {
                        if (std::find(localSources.begin(), localSources.end(), source) == localSources.end()) {
                            localSources.push_back(source);
                        }
                    } else if (sourceIsMutableGlobal(source)) {
                        if (std::find(globalSources.begin(), globalSources.end(), source) == globalSources.end()) {
                            globalSources.push_back(source);
                        }
                    }
                }
                if (localSources.empty()) {
                    fs.returnDependent.erase(jump.m_value.get());
                }
                if (globalSources.empty()) {
                    fs.returnMutableGlobal.erase(jump.m_value.get());
                }
            } else if (fs.returnBorrow && view != nullptr && view->is<VarDecl>() && fs.declRegion.count(view) != 0) {
                // Возврат `dependent`-значения, производного от ЛОКАЛЬНОГО источника (`x`, `*n`,
                // `(*r).field`): представление переживёт владельца при выходе из функции.
                fs.returnDependent[jump.m_value.get()].push_back(view);
            }
        }
    }
    std::vector<AstNodePtr*> children;
    node->collectChildren(children);
    for (AstNodePtr* child : children) {
        if (child && *child) {
            scanNode(*child, fs, scope);
        }
    }
}

struct Forward {
    using State = ViewBits::State;
    static constexpr Direction direction = Direction::Forward;

    Analyzer& analyzer;
    const FnScan& fs;
    const std::vector<std::vector<State>>& liveAfter;

    [[nodiscard]] State boundary() const { return State(fs.inst.size(), 0); }
    [[nodiscard]] State bottom() const { return boundary(); }
    [[nodiscard]] State unreachableState() const { return boundary(); }

    [[nodiscard]] bool join(State& dst, const State& src) const {
        bool changed = false;
        for (std::size_t i = 0; i < dst.size(); ++i) {
            if (src[i] != 0 && dst[i] == 0) {
                dst[i] = 1;
                changed = true;
            }
        }
        return changed;
    }

    [[nodiscard]] static std::string nameOf(const AstNodeBase* place) { return place ? bareLocalName(requiredText(*place)) : std::string("?"); }

    void mutateSource(const MirInstruction& e, State& state, const State& after) const {
        if (e.place == nullptr) {
            return;
        }
        std::vector<std::string> weakViews;
        std::vector<std::string> dependentViews;
        for (std::size_t i = 0; i < fs.inst.size(); ++i) {
            if (state[i] == 0 || fs.inst[i].source != e.place) {
                continue;
            }
            const Instance& v = fs.inst[i];
            // Точность «последнее использование» применяется к weak-представлениям; для
            // @[dependent@] сохраняется контрактная семантика (диагностика в точке мутации).
            const bool neededLater = !v.weak || (i < after.size() && after[i] != 0);
            if (neededLater) {
                (v.weak ? weakViews : dependentViews).push_back(nameOf(v.place));
            }
            state[i] = 0; // представление инвалидировано мутацией
        }
        const std::string sourceName = nameOf(e.place);
        TRUST_DEBUG("dependent", "mutate '{}' op={} live-view={}", sourceName, e.kind == MirOp::Move ? "swap" : "assign", weakViews.empty() ? "no" : "yes");
        if (!weakViews.empty()) {
            if (e.kind == MirOp::Move) {
                const auto kind = fs.declKind.find(e.place);
                TRUST_DEBUG("dependent", "[fact.delegated] source-moved '{}' kind={} while view alive", sourceName,
                            kind == fs.declKind.end() ? "value" : refTypeName(kind->second));
                if (analyzer.markReported(e.site, DiagId::DependentOwnerMoved, e.place)) {
                    analyzer.m_ctx.report(e.site->range(), DiagId::DependentOwnerMoved, "cannot move/swap source '{}' while a derived view is alive",
                                          sourceName);
                }
            } else {
                const auto kind = fs.declKind.find(e.place);
                const bool shared = kind != fs.declKind.end() && referenceContractOf(kind->second).ownership == RefOwnership::kShared;
                if (!shared && analyzer.markReported(e.site, DiagId::DependentOwnerMutated, e.place)) {
                    analyzer.m_ctx.report(e.site->range(), DiagId::DependentOwnerMutated, "cannot mutate source '{}' while a derived view is alive",
                                          sourceName);
                }
            }
        }
        if (!dependentViews.empty() && analyzer.markReported(e.site, DiagId::Dependent, e.place)) {
            std::string joined;
            for (std::size_t i = 0; i < dependentViews.size(); ++i) {
                if (i != 0) {
                    joined += ", ";
                }
                joined += "'" + dependentViews[i] + "'";
            }
            analyzer.m_ctx.report(e.site->range(), DiagId::Dependent,
                                  "cannot change the owner '{}' while dependent variable(s) {} are alive; release the borrow first (e.g. '{} = _;')",
                                  sourceName, joined, dependentViews.front());
        }
    }

    void activateViews(const MirInstruction& e, State& state) const {
        const auto it = fs.byPlace.find(e.place);
        if (it == fs.byPlace.end()) {
            return;
        }
        for (int idx : it->second) {
            state[static_cast<std::size_t>(idx)] = 1;
            const Instance& v = fs.inst[static_cast<std::size_t>(idx)];
            TRUST_DEBUG("dependent", "view '{}' -> source '{}' born-epoch=0 region={}", nameOf(v.place), nameOf(v.source), v.weak ? "scope" : "dependent");
            if (v.weak) {
                const auto viewRegion = fs.declRegion.find(v.place);
                if (viewRegion != fs.declRegion.end()) {
                    const auto sourceRegion = fs.declRegion.find(v.source);
                    // Источник вне тела функции — параметр (scope) или глобал (program).
                    Region sr = Region::Scope;
                    if (sourceRegion != fs.declRegion.end()) {
                        sr = sourceRegion->second;
                    } else if (v.source->is<VarDecl>()) {
                        sr = analyzer.regionOfVar(*v.source->as<VarDecl>());
                    }
                    if (viewRegion->second > sr) {
                        analyzer.reportRegion(v.place, v.place, nameOf(v.place), viewRegion->second, nameOf(v.source), sr);
                    }
                }
            }
        }
    }

    State step(const MirInstruction& e, State state, const State& after) const {
        if (e.kind == MirOp::Declare) {
            // Представление рождается по завершении инициализатора (Write с site=VarDecl), не на Declare.
            return state;
        }
        if (e.kind == MirOp::Write || e.kind == MirOp::Move) {
            // Проекционная запись (`obj.f = ...`, `a[i] = ...`) не перепривязывает место-корень:
            // живые представления контейнера/агрегата не сбрасываются.
            if (e.projection == nullptr) {
                const auto bp = fs.byPlace.find(e.place);
                if (bp != fs.byPlace.end()) {
                    for (int idx : bp->second) {
                        state[static_cast<std::size_t>(idx)] = 0;
                    }
                }
                const auto rebind = fs.rebindAt.find(e.site);
                if (rebind != fs.rebindAt.end()) {
                    for (const int idx : rebind->second) {
                        if (idx >= 0 && static_cast<std::size_t>(idx) < state.size()) {
                            state[static_cast<std::size_t>(idx)] = 1;
                        }
                    }
                }
            }
            const auto esc = fs.escapeOnWrite.find(e.site);
            if (esc != fs.escapeOnWrite.end()) {
                for (const AstNodeBase* view : esc->second) {
                    const auto found = fs.byPlace.find(view);
                    if (found == fs.byPlace.end() || found->second.empty()) {
                        continue;
                    }
                    const Instance& v = fs.inst[static_cast<std::size_t>(found->second.front())];
                    // Escape опасен для НЕвладеющих @[dependent@]-копий; weak безопасен (refcount).
                    if (!v.weak) {
                        analyzer.reportEscapeStored(e.site, view, nameOf(v.source));
                    }
                }
            }
            mutateSource(e, state, after);
            return state;
        }
        if (e.kind == MirOp::InitDone) {
            activateViews(e, state);
            return state;
        }
        if (e.kind == MirOp::ScopeExit) {
            for (std::size_t i = 0; i < fs.inst.size(); ++i) {
                if (fs.inst[i].scope == e.scope) {
                    state[i] = 0;
                }
            }
            return state;
        }
        if (e.kind == MirOp::Call && e.site != nullptr) {
            const auto receiver = fs.callReceiver.find(e.site);
            if (receiver != fs.callReceiver.end()) {
                MirInstruction write;
                write.kind = MirOp::Write;
                write.place = receiver->second.receiver;
                write.site = e.site;
                mutateSource(write, state, after);
                // `@[releases@]`-метод (напр. `clear()`): получатель безусловно отпускает свои
                // элементы-представления — зависимость от их источников снята.
                if (receiver->second.release) {
                    for (std::size_t i = 0; i < fs.inst.size(); ++i) {
                        if (fs.inst[i].place == receiver->second.receiver) {
                            state[i] = 0;
                        }
                    }
                }
            }
            return state;
        }
        return state;
    }

    State transferBlock(const FlowBlock& block, State state) const {
        for (std::size_t i = 0; i < block.elements.size(); ++i) {
            state = step(block.elements[i], state, liveAfter[block.id][i]);
        }
        const MirInstruction& term = block.terminatorNode;
        if (term.site != nullptr && term.site->is<JumpStmt>()) {
            const auto it = fs.returnView.find(term.site);
            if (it != fs.returnView.end()) {
                const auto views = fs.byPlace.find(it->second);
                if (views != fs.byPlace.end()) {
                    for (int idx : views->second) {
                        const Instance& v = fs.inst[static_cast<std::size_t>(idx)];
                        if (v.weak) {
                            continue;
                        }
                        if (analyzer.sourceIsLocalPlace(v.source)) {
                            analyzer.reportEscapeReturned(term.site, it->second, nameOf(v.source));
                        } else if (analyzer.sourceIsMutableGlobal(v.source)) {
                            analyzer.reportEscapeMutableGlobal(term.site, nameOf(v.source));
                        }
                    }
                }
            }
        }
        return state;
    }
};

void Analyzer::checkLifetime(const VarDecl& var, std::optional<RefType> kind) {
    // @[lifetime@] применим только к нативным (невладеющим) видам.
    if (!kind.has_value() || !isViewRefKind(*kind)) {
        return;
    }
    const auto lid = m_attrs.lookup(attr::Lifetime);
    if (!lid.has_value()) {
        return;
    }
    const std::vector<std::string>* args = var.attr_args(*lid);
    if (args == nullptr && var.m_type != nullptr && var.m_type->as_attr() != nullptr) {
        args = var.m_type->as_attr()->attr_args(*lid);
    }
    if (args == nullptr || args->empty()) {
        return;
    }
    const std::string& area = args->at(0);
    Region declared = Region::Scope;
    bool known = true;
    if (area == "scope") {
        declared = Region::Scope;
    } else if (area == "thread") {
        declared = Region::Thread;
    } else if (area == "program") {
        declared = Region::Program;
    } else {
        known = false; // self/param/var/named/_ — область задаётся источником
    }
    if (!known) {
        return;
    }
    const Region own = regionOfVar(var);
    if (own > declared) {
        reportLifetime(&var, &var, bareLocalName(var.text()), own, area);
    }
}

void Analyzer::analyzeFunction(const FuncDecl& fn, const ControlFlowGraph& cfg) {
    const FnScan& fs = m_scans.at(&fn);
    if (!fs.escapeLambda.empty()) {
        std::vector<const AstNodeBase*> sites = fs.escapeLambda;
        std::sort(sites.begin(), sites.end(), [](const AstNodeBase* a, const AstNodeBase* b) {
            if (a->range().isInvalid() != b->range().isInvalid()) {
                return !a->range().isInvalid();
            }
            if (!a->range().isInvalid()) {
                const auto cmp = a->range() <=> b->range();
                if (cmp != 0) {
                    return cmp < 0;
                }
            }
            return a < b;
        });
        const AstNodeBase* last = nullptr;
        for (const AstNodeBase* site : sites) {
            if (site == last) {
                continue;
            }
            last = site;
            if (markReported(site, DiagId::DependentEscape, nullptr)) {
                m_ctx.report(site->range(), DiagId::DependentEscape,
                             "reference-captured lambda escapes its scope; capture by value ('[name]') or invoke it at the declaration site");
            }
        }
    }
    // Возврат ВЫРАЖЕНИЯ-представления (`return :std::string_view(local)`) не создаёт инстанс-место,
    // поэтому обрабатывается ДО dataflow (как побег лямбды). Порядок — по диапазонам ([determinism.reproducibility]).
    const auto reportReturnSites = [&](const std::map<const AstNodeBase*, std::vector<const AstNodeBase*>>& sites, bool mutableGlobal) {
        if (sites.empty()) {
            return;
        }
        std::vector<const AstNodeBase*> ordered;
        ordered.reserve(sites.size());
        for (const auto& [site, sources] : sites) {
            (void)sources;
            ordered.push_back(site);
        }
        std::sort(ordered.begin(), ordered.end(), [](const AstNodeBase* a, const AstNodeBase* b) {
            if (a->range().isInvalid() != b->range().isInvalid()) {
                return !a->range().isInvalid();
            }
            if (!a->range().isInvalid()) {
                const auto cmp = a->range() <=> b->range();
                if (cmp != 0) {
                    return cmp < 0;
                }
            }
            return a < b;
        });
        for (const AstNodeBase* site : ordered) {
            const auto it = sites.find(site);
            if (it == sites.end() || it->second.empty()) {
                continue;
            }
            const std::string source = bareLocalName(requiredText(*it->second.front()));
            if (mutableGlobal) {
                reportEscapeMutableGlobal(site, source);
            } else {
                reportEscapeReturnedExpr(site, source);
            }
        }
    };
    reportReturnSites(fs.returnDependent, /*mutableGlobal=*/false);
    reportReturnSites(fs.returnMutableGlobal, /*mutableGlobal=*/true);
    if (fs.inst.empty()) {
        return;
    }
    // CFG построен ОДИН раз в MirModule; здесь только dataflow.

    const Liveness liveness{fs, fs.inst.size()};
    const auto liveRes = flow::runDataflow(cfg, liveness);

    std::vector<std::vector<ViewBits::State>> liveAfter(cfg.blocks.size());
    for (const FlowBlock& block : cfg.blocks) {
        liveAfter[block.id].assign(block.elements.size(), ViewBits::State(fs.inst.size(), 0));
        ViewBits::State cur = liveRes.out[block.id]; // backward: out = состояние на выходе блока
        for (std::size_t i = block.elements.size(); i-- > 0;) {
            liveAfter[block.id][i] = cur;
            cur = liveness.transferElement(block.elements[i], cur);
        }
    }

    const Forward forward{*this, fs, liveAfter};
    (void)flow::runDataflow(cfg, forward);
}

void Analyzer::run() {
    m_functions.reserve(m_mir.functions.size());
    for (const flow::MirFunction& function : m_mir.functions) {
        EXPECT(function.func != nullptr && "MirModule function must have a declaration");
        m_functions.push_back(function.func);
    }
    for (const FuncDecl* fn : m_functions) {
        scanFunction(*fn);
    }
    for (std::size_t i = 0; i < m_functions.size(); ++i) {
        analyzeFunction(*m_functions[i], m_mir.functions[i].cfg);
    }
}

void DependentFlowPass::run(const flow::MirModule& mir) {
    Analyzer(m_ctx, mir).run();
}

} // namespace trust::semantic
