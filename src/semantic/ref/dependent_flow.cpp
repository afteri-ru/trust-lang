// Flow-sensitive анализ инвалидации производных представлений (см.
// include/semantic/ref/dependent_flow.hpp). CFG + forward may-анализ живости + backward liveness.

#include "semantic/ref/dependent_flow.hpp"
#include "semantic/core/local_name.hpp"

#include "ir/cfg.hpp"
#include "ir/dataflow.hpp"
#include "ir/place_root.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/binary_op.hpp"
#include "ast/ident_name.hpp"
#include "ast/ref_syntax.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "semantic/diag.hpp"
#include "session/context.hpp"
#include "types/type_system.hpp"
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
    std::map<const AstNodeBase*, std::vector<int>> byPlace;        ///< view place -> instances
    std::map<const AstNodeBase*, int> rebindAt;                    ///< AssignOp -> instance
    std::map<const AstNodeBase*, const AstNodeBase*> callReceiver; ///< CallExpr -> receiver root
    std::map<const AstNodeBase*, RefType> declKind;                ///< source kind (shared/unique/...)
    std::map<const AstNodeBase*, Region> declRegion;               ///< место -> регион
    std::map<const AstNodeBase*, const AstNodeBase*> declScope;    ///< VarDecl/параметр -> скоуп объявления (nullptr — верх функции)
    /// Места, содержащие ref-захватывающую лямбду (литерал или копия) — нужны для escape
    /// при копировании/возврате/передаче, где RHS уже не FuncDecl.
    std::set<const AstNodeBase*> lambdaViews;
    std::map<const AstNodeBase*, std::vector<const AstNodeBase*>> escapeOnWrite; ///< AssignOp -> утёкшие view places
    std::map<const AstNodeBase*, const AstNodeBase*> returnView;                 ///< JumpStmt(return) -> view place
    std::map<const AstNodeBase*, const AstNodeBase*> returnDependent;            ///< JumpStmt(return) -> source (inline view-выражение)
    /// Сайты побега лямбды со ссылочными захватами (передача значением/возврат литерала).
    std::vector<const AstNodeBase*> escapeLambda;
    /// Вид возвращаемого типа функции (`dependent` = неэскейпящее представление).
    RefType returnKind = RefType::kValue;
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

    std::set<std::string> m_markedClasses;
    std::set<std::string> m_markedMethods;
    std::vector<const FuncDecl*> m_functions;
    std::map<const FuncDecl*, FnScan> m_scans;
    /// Текущая цепочка ScopeBlock при сканировании функции (ancestor scopes).
    std::vector<const AstNodeBase*> m_scanScopes;
    mutable std::set<DiagKey> m_reported;

    void collectMarks(const AstNodeBase& node);
    void scanFunction(const FuncDecl& fn);
    void scanNode(const AstNodePtr& node, FnScan& fs, const AstNodeBase* scope);

    [[nodiscard]] const AstNodeBase* sourceRootOfInit(const AstNodeBase* init);
    [[nodiscard]] bool varHasDependentAttr(const VarDecl& var) const;
    [[nodiscard]] bool varIsMarkedClassType(const VarDecl& var) const;
    [[nodiscard]] bool exprIsDependent(const AstNodeBase* init) const;
    /// true — вызов метода `obj.m(...)` является const-вызовом (не мутирует получателя).
    /// Константность берётся из таблицы методов получателя (имя может не нести `^` в вызове).
    [[nodiscard]] bool callIsConst(const Binary& memberAccess) const;
    [[nodiscard]] bool isViewPlace(const FnScan& fs, const AstNodeBase* decl) const;
    [[nodiscard]] static std::string normalizeMethodName(std::string_view name);
    [[nodiscard]] Region regionOfVar(const VarDecl& var) const;

    [[nodiscard]] static const AstNodeBase* resolveSource(const FnScan& fs, const AstNodeBase* place);
    void addInstance(FnScan& fs, const AstNodeBase* place, const AstNodeBase* source, const AstNodeBase* scope, bool weak);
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
    /// Возврат ВЫРАЖЕНИЯ-представления (без промежуточного места), напр. `@return strSpanOf(local)`.
    void reportEscapeReturnedExpr(const AstNodeBase* site, const std::string& source) const {
        if (markReported(site, DiagId::DependentEscape, nullptr)) {
            m_ctx.report(site->range(), DiagId::DependentEscape, "derived view escapes its scope (returned); source '{}'", source);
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
    if (var.has_attr(m_attrs, attr::Dependent)) {
        return true;
    }
    const AstNodeBase* typeNode = var.m_type.get();
    return typeNode != nullptr && typeNode->as_attr() != nullptr && typeNode->as_attr()->has_attr(m_attrs, attr::Dependent);
}

bool Analyzer::varIsMarkedClassType(const VarDecl& var) const {
    if (!var.m_type) {
        return false;
    }
    // Тип объявления может быть маркером ссылки (RefMake/RefTake) без текста: такой тип не
    // является именем помеченного класса (виды ссылок проверяются отдельно).
    const HasText* typeText = var.m_type->as_text();
    if (typeText == nullptr) {
        return false;
    }
    const std::string t(typeText->text());
    for (const auto& c : m_markedClasses) {
        if (t == c) {
            return true;
        }
        if (t.size() > c.size() && t.compare(0, c.size(), c) == 0 && t[c.size()] == '<') {
            return true;
        }
    }
    return false;
}

bool Analyzer::exprIsDependent(const AstNodeBase* init) const {
    if (init == nullptr) {
        return false;
    }
    if (init->kind() == ParserToken::Kind::MemberAccess) {
        const auto& b = static_cast<const Binary&>(*init);
        if (b.m_right && b.m_right->kind() == ParserToken::Kind::CallExpr) {
            const auto& call = static_cast<const CallExpr&>(*b.m_right);
            if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
                return m_markedMethods.count(normalizeMethodName(requiredText(*call.m_callee))) != 0;
            }
        }
        return false;
    }
    if (init->kind() == ParserToken::Kind::CallExpr) {
        const auto& call = static_cast<const CallExpr&>(*init);
        if (!(call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident)) {
            return false;
        }
        const std::string name(requiredText(*call.m_callee));
        // Конструктор помеченного @[dependent@]-КЛАССА ЛИБО СВОБОДНАЯ @[dependent@]-ФУНКЦИЯ
        // (`strSpanOf(s)`, `cursorOf(sp)`, `byteSpanOf(p,n)`, `strSpanOfPtr(p,n)`) — результат
        // держит невладеющий view в переданный аргумент (P-001).
        return m_markedClasses.count(name) != 0 || m_markedMethods.count(normalizeMethodName(name)) != 0;
    }
    if (init->kind() == ParserToken::Kind::ArrayAccess) {
        // Срез Array/Str `a[i..j]` → view `SeqView<Elem>` (не владеет буфером, см.
        // `AccessResolver::resolveContainerSlice`): результат держит view в контейнер `a`.
        // Тензорный срез — НЕ сюда (свой вид; `t[a..b]` не невладеющий SeqView).
        const auto& b = static_cast<const Binary&>(*init);
        const AstNodeBase* idx = !b.m_indices.empty() ? b.m_indices.front().get() : b.m_right.get();
        if (idx != nullptr && idx->kind() == ParserToken::Kind::RangeExpr) {
            const TypeId cont = b.lhsType.getTypeId();
            const bool tensor = cont != INVALID_TYPE_ID && m_ctx.readTypes().store().isTensorType(m_ctx.readTypes().store().desugaredTypeId(cont));
            return !tensor;
        }
        return false;
    }
    return false;
}

bool Analyzer::callIsConst(const Binary& memberAccess) const {
    // Явный признак const-вызова на самом узле (`obj.method^()`) — attr::Const.
    if (memberAccess.m_right && memberAccess.m_right->kind() == ParserToken::Kind::CallExpr) {
        const auto& call = *memberAccess.m_right->as<CallExpr>();
        if (call.has_attr(m_attrs, attr::Const)) {
            return true;
        }
        if (!call.m_callee) {
            return false;
        }
        const std::string name(requiredText(*call.m_callee));
        if (name.find('^') != std::string::npos) {
            return true;
        }
        // Объявленный const-метод вызывается обычным именем (без `^`): константность берём из
        // таблицы методов ПОЛУЧАТЕЛЯ (тип идентификатора материализован семантикой).
        TypeId receiver = INVALID_TYPE_ID;
        if (memberAccess.m_left && memberAccess.m_left->kind() == ParserToken::Kind::Ident) {
            if (const auto* id = memberAccess.m_left->as<IdentName>()) {
                receiver = id->valueType.getTypeId();
            }
        }
        if (receiver == INVALID_TYPE_ID) {
            return false; // тип получателя неизвестен — консервативно считаем вызов мутацией
        }
        const auto ref = m_ctx.readTypes().methods().findMethodInfo(receiver, name);
        return ref.has_value() && ref->key.isConst;
    }
    return false;
}

bool Analyzer::isViewPlace(const FnScan& fs, const AstNodeBase* decl) const {
    return decl != nullptr && fs.byPlace.count(decl) != 0;
}

const AstNodeBase* Analyzer::sourceRootOfInit(const AstNodeBase* init) {
    if (init == nullptr) {
        return nullptr;
    }
    if (init->kind() == ParserToken::Kind::CallExpr) {
        const auto& call = static_cast<const CallExpr&>(*init);
        if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident && call.m_args && !call.m_args->empty()) {
            const std::string name(requiredText(*call.m_callee));
            // Помеченный @[dependent@]-КЛАСС (`Tok(...)`) либо @[dependent@]-ФУНКЦИЯ (`strSpanOf(s)`):
            // источник — первый аргумент (для view-конструктора/функции это ref-источник).
            if (m_markedClasses.count(name) != 0 || m_markedMethods.count(normalizeMethodName(name)) != 0) {
                const AstNodeBase* value = (*call.m_args)[0].get();
                if (value != nullptr && value->is<CallArgument>()) {
                    value = value->as<CallArgument>()->m_value.get();
                }
                return flow::placeRoot(value);
            }
        }
    }
    return flow::placeRoot(init);
}

Region Analyzer::regionOfVar(const VarDecl& var) const {
    if (var.has_attr(m_attrs, attr::ThreadLocal)) {
        return Region::Thread;
    }
    const std::string name(var.text());
    if (name.find("::") != std::string::npos) {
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
    // значение-лямбда (место `place`): мутация/перемещение источника диагностируются R4/R6.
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

void Analyzer::collectMarks(const AstNodeBase& node) {
    if (node.kind() == ParserToken::Kind::ClassDecl) {
        const auto& cls = static_cast<const ClassDecl&>(node);
        if (cls.has_attr(m_attrs, attr::Dependent)) {
            m_markedClasses.insert(std::string(cls.text()));
        }
    }
    if (node.kind() == ParserToken::Kind::FuncDecl) {
        const auto& fn = static_cast<const FuncDecl&>(node);
        if (fn.has_attr(m_attrs, attr::Dependent)) {
            m_markedMethods.insert(normalizeMethodName(fn.text()));
        }
    }
    std::vector<AstNodePtr*> children;
    const_cast<AstNodeBase&>(node).collectChildren(children);
    for (AstNodePtr* child : children) {
        if (child && *child) {
            collectMarks(**child);
        }
    }
}

void Analyzer::scanFunction(const FuncDecl& fn) {
    FnScan fs;
    if (fn.m_type != nullptr) {
        if (const auto rk = refKindOfTypeSpec(fn.m_type.get(), m_attrs)) {
            fs.returnKind = *rk;
        }
    }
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
    const bool ownsScope = node->kind() == ParserToken::Kind::ScopeBlock;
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
            const bool owner = *kind == RefType::kUnique || *kind == RefType::kShared;
            TRUST_DEBUG("dependent", "decl '{}' kind={} owner={} region={}", bareLocalName(var.text()), refTypeName(*kind), owner ? "yes" : "no",
                        regionName(regionOfVar(var)));
        }
        const AstNodeBase* init = var.m_initializer.get();
        const AstNodeBase* source = nullptr;
        bool weak = false;
        if (init != nullptr && init->is<RefMakeExpr>()) {
            const auto& seq = *init->as<Sequence>();
            if (!seq.m_body.empty()) {
                source = flow::placeRoot(seq.m_body[0].get());
            }
            // weak-наблюдатель — ТОЛЬКО результат слабой ссылки (`& shared_var`); `& value`
            // даёт dependent-заём (borrow) — это НЕ weak (см. ref_typer).
            weak = typeRefOf(init->as<RefMakeExpr>()->m_resultType.getTypeId()) == RefType::kWeak;
        } else if (varHasDependentAttr(var) || varIsMarkedClassType(var) || exprIsDependent(init) || isViewPlace(fs, flow::placeRoot(init))) {
            source = sourceRootOfInit(init);
        }
        const AstNodeBase* initView = (init != nullptr && !init->is<FuncDecl>()) ? flow::placeRoot(init) : nullptr;
        const bool copiesRefLambda = initView != nullptr && fs.lambdaViews.contains(initView);
        if (source != nullptr && !copiesRefLambda) {
            if (!weak) {
                source = resolveSource(fs, source);
            }
            addInstance(fs, &var, source, scope, weak);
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
        const AstNodeBase* rhsRoot = reset ? nullptr : sourceRootOfInit(rhs);
        const RefType rhsMakeKind =
            (!reset && rhs != nullptr && rhs->is<RefMakeExpr>()) ? typeRefOf(rhs->as<RefMakeExpr>()->m_resultType.getTypeId()) : RefType::kValue;
        const bool rhsWeak = rhsMakeKind == RefType::kWeak;
        const bool rhsDependent = !reset && (rhsMakeKind == RefType::kDependent || isViewPlace(fs, flow::placeRoot(rhs)) || exprIsDependent(rhs));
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
                    if (!fs.inst.empty()) {
                        fs.rebindAt[node.get()] = static_cast<int>(fs.inst.size()) - 1;
                    }
                } else {
                    // Копия ref-лямбды-значения: переносим все её источники.
                    fs.lambdaViews.insert(lhs);
                    if (const auto it = fs.byPlace.find(rhsView); it != fs.byPlace.end()) {
                        for (const int idx : it->second) {
                            addInstance(fs, lhs, fs.inst[static_cast<std::size_t>(idx)].source, scope, fs.inst[static_cast<std::size_t>(idx)].weak);
                        }
                        if (!fs.inst.empty()) {
                            fs.rebindAt[node.get()] = static_cast<int>(fs.inst.size()) - 1;
                        }
                    }
                }
            } else if (rhsDependent && projectedLhs && rhsView != nullptr && fs.byPlace.count(rhsView) != 0) {
                fs.escapeOnWrite[node.get()].push_back(rhsView);
            } else if ((rhsDependent || rhsWeak) && rhsRoot != nullptr) {
                const AstNodeBase* resolved = rhsWeak ? rhsRoot : resolveSource(fs, rhsRoot);
                addInstance(fs, lhs, resolved, scope, rhsWeak);
                fs.rebindAt[node.get()] = static_cast<int>(fs.inst.size()) - 1;
            }
        }
    }
    if (node->kind() == ParserToken::Kind::MemberAccess) {
        const auto& b = *node->as<Binary>();
        if (b.m_right && b.m_right->kind() == ParserToken::Kind::CallExpr) {
            const auto& call = *b.m_right->as<CallExpr>();
            const bool isConst = callIsConst(b);
            if (!isConst) {
                if (const AstNodeBase* receiver = flow::placeRoot(b.m_left.get())) {
                    fs.callReceiver[b.m_right.get()] = receiver;
                }
            }
        }
    }
    if (node->is<CallExpr>()) {
        // Передача ref-лямбды аргументом-значением: callee может сохранить её дольше источника,
        // межпроцедурные эффекты не моделируются — поэтому это побег, а не временное view.
        const auto& call = *node->as<CallExpr>();
        if (call.m_args) {
            for (const auto& arg : *call.m_args) {
                const auto* value = arg.get();
                if (value != nullptr && value->is<CallArgument>()) {
                    value = value->as<CallArgument>()->m_value.get(); // named/default-bind argument
                }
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
            } else if (exprIsDependent(jump.m_value.get())) {
                // Возврат ВЫРАЖЕНИЯ-представления (`@return strSpanOf(local)`) — без промежуточного
                // места. Побег только если источник — ЛОКАЛЬНАЯ переменная (view переживёт её);
                // источник-параметр живёт весь вызов и утечки нет.
                if (const AstNodeBase* src = sourceRootOfInit(jump.m_value.get()); src != nullptr && src->is<VarDecl>()) {
                    fs.returnDependent[jump.m_value.get()] = src;
                }
            } else if (fs.returnKind == RefType::kDependent && view != nullptr && view->is<VarDecl>() && fs.declRegion.count(view) != 0) {
                // Возврат `dependent`-значения, производного от ЛОКАЛЬНОГО источника (`x`, `*n`,
                // `(*r).field`): представление переживёт владельца при выходе из функции.
                fs.returnDependent[jump.m_value.get()] = view;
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
                TRUST_DEBUG("dependent", "R4 source-moved '{}' kind={} while view alive", sourceName,
                            kind == fs.declKind.end() ? "value" : refTypeName(kind->second));
                if (analyzer.markReported(e.site, DiagId::DependentOwnerMoved, e.place)) {
                    analyzer.m_ctx.report(e.site->range(), DiagId::DependentOwnerMoved, "cannot move/swap source '{}' while a derived view is alive",
                                          sourceName);
                }
            } else {
                const auto kind = fs.declKind.find(e.place);
                const bool shared = kind != fs.declKind.end() && kind->second == RefType::kShared;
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

    State step(const MirInstruction& e, State state, const State& after) const {
        if (e.kind == MirOp::Declare) {
            const auto it = fs.byPlace.find(e.place);
            if (it != fs.byPlace.end()) {
                for (int idx : it->second) {
                    state[static_cast<std::size_t>(idx)] = 1;
                    const Instance& v = fs.inst[static_cast<std::size_t>(idx)];
                    TRUST_DEBUG("dependent", "view '{}' -> source '{}' born-epoch=0 region={}", nameOf(v.place), nameOf(v.source),
                                v.weak ? "scope" : "dependent");
                    if (v.weak) {
                        const auto viewRegion = fs.declRegion.find(v.place);
                        if (viewRegion != fs.declRegion.end()) {
                            const auto sourceRegion = fs.declRegion.find(v.source);
                            // Источник вне тела функции — параметр (scope) или глобал (program).
                            Region sr = Region::Scope;
                            if (sourceRegion != fs.declRegion.end()) {
                                sr = sourceRegion->second;
                            } else if (v.source->is<VarDecl>()) {
                                const auto& sourceVar = *v.source->as<VarDecl>();
                                sr = sourceVar.has_attr(analyzer.m_attrs, attr::ThreadLocal) ? Region::Thread : Region::Program;
                            }
                            if (viewRegion->second > sr) {
                                analyzer.reportRegion(v.place, v.place, nameOf(v.place), viewRegion->second, nameOf(v.source), sr);
                            }
                        }
                    }
                }
            }
            return state;
        }
        if (e.kind == MirOp::Write || e.kind == MirOp::Move) {
            const auto bp = fs.byPlace.find(e.place);
            if (bp != fs.byPlace.end()) {
                for (int idx : bp->second) {
                    state[static_cast<std::size_t>(idx)] = 0;
                }
            }
            const auto rebind = fs.rebindAt.find(e.site);
            if (rebind != fs.rebindAt.end()) {
                state[static_cast<std::size_t>(rebind->second)] = 1;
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
                write.place = receiver->second;
                write.site = e.site;
                mutateSource(write, state, after);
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
                        if (!fs.inst[static_cast<std::size_t>(idx)].weak) {
                            analyzer.reportEscapeReturned(term.site, it->second, nameOf(fs.inst[static_cast<std::size_t>(idx)].source));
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
    if (!kind.has_value() || !isNativeRefKind(*kind)) {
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
    // Возврат ВЫРАЖЕНИЯ-представления (`@return strSpanOf(local)`) не создаёт инстанс-место,
    // поэтому обрабатывается ДО dataflow (как побег лямбды). Порядок — по диапазонам (R42).
    if (!fs.returnDependent.empty()) {
        std::vector<std::pair<const AstNodeBase*, const AstNodeBase*>> rets(fs.returnDependent.begin(), fs.returnDependent.end());
        std::sort(rets.begin(), rets.end(), [](const auto& a, const auto& b) {
            if (a.first->range().isInvalid() != b.first->range().isInvalid()) {
                return !a.first->range().isInvalid();
            }
            if (!a.first->range().isInvalid()) {
                const auto cmp = a.first->range() <=> b.first->range();
                if (cmp != 0) {
                    return cmp < 0;
                }
            }
            return a.first < b.first;
        });
        for (const auto& [site, src] : rets) {
            reportEscapeReturnedExpr(site, bareLocalName(requiredText(*src)));
        }
    }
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
    for (const AstNodePtr& root : m_mir.roots) {
        if (root) {
            collectMarks(*root);
        }
    }
    // Метки из ИМПОРТИРУЕМЫХ модулей: их AST не входит в корневой AST, но `@[dependent@]` на
    // классе/методе регистрируется семантикой в TypeSystem (см. analyzeClassDecl/analyzeFuncDecl).
    for (const std::string& name : m_ctx.types().annotations().dependentClasses()) {
        m_markedClasses.insert(name);
    }
    for (const std::string& name : m_ctx.types().annotations().dependentMethods()) {
        m_markedMethods.insert(normalizeMethodName(name));
    }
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
