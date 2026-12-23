// Функциональные атрибуты: вывод (func_const/func_pure) и проверка ручных против эффектов тела.
// Владелец правил чистоты — этот проход; потоковые правила (thread/thread_safe) — semantic/ref.
// Эффекты считаются summary-based IPA: локальные факты по телу + неподвижная точка по графу
// вызовов (как GCC ipa-pure-const / LLVM FunctionAttrs). Таблица эффектов — временная (проход),
// постоянное представление результата — атрибут на узле AST ([fact.owner]).
// Классификация «может бросить» — единый предикат `analysis::throwsAtRuntime`, не переизобретается;
// не-скалярные значения в теле блокируют
// авто-вывод; виртуальный/generic вызов непрозрачен. Ручной атрибут — код пользователя и НЕ
// удаляется: противоречие только диагностируется (Error по умолчанию, отключаемая).
#include "semantic/verify/function_attrs.hpp"
#include "location/module_name.hpp"

#include "analysis/runtime_checks.hpp"
#include "ast/owned_walk.hpp"
#include "ast/ref_syntax.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "diag/diag.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/core/type_predicates.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/diag.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "session/context.hpp"
#include "symbols/symbol_table.hpp"
#include "types/group.hpp"
#include "types/intrinsics.hpp"
#include "types/names.hpp"
#include "types/type_data.hpp"
#include "types/access_policy.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type_id.hpp"
#include "types/type_read.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {

namespace {

/// Ключ канонического объявления — его единственная идентичность `DeclId` ([call.single-entity-and-axes]/[identity.declaration-determinism]).

/// `as<T>()` — ICE при несовпадении kind; анализатор проверяет вид явно.
template <typename T>
[[nodiscard]] const T* asNode(const AstNodeBase* node) {
    return node != nullptr && node->is<T>() ? node->as<T>() : nullptr;
}
template <typename T>
[[nodiscard]] const T* asNode(const AstNodeBase& node) {
    return node.is<T>() ? node.as<T>() : nullptr;
}

struct DeclInfo {
    TypeId type{INVALID_TYPE_ID};
    Storage storage{Storage::Global};
};

using DeclInfoMap = std::unordered_map<const AstNodeBase*, DeclInfo>;

/// Форма функции, общая для всех walker'ов: слоты параметров (ref-like) и типы захватов.
struct FunctionShape {
    std::unordered_map<const AstNodeBase*, std::size_t> paramSlot;
    std::vector<bool> paramRefLike;
    /// Индекс по имени захвата: тип и вид захвата читаются из единственного владельца (`Capture`).
    std::unordered_map<std::string_view, const Capture*> captureNode;
};

/// Ссылочный вид через ЕДИНЫЙ предикат `types::isReferenceType` ([fact.owner]/[fact.single-derivation]): здесь только канонизация
/// type id (desugaring).
bool isRefLikeType(const TypeStore& store, TypeId type) {
    return type != INVALID_TYPE_ID && isReferenceType(store.desugaredTypeId(type));
}

FunctionShape shapeOf(const FuncDecl& fn, const TypeStore& store, const DeclInfoMap& declInfo, const AttrPool& attrs) {
    FunctionShape shape;
    if (fn.m_params) {
        std::size_t slot = 0;
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || !pnode->is<Parameter>()) {
                continue;
            }
            const auto& pd = static_cast<const Parameter&>(*pnode);
            if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                continue;
            }
            shape.paramSlot.emplace(&pd, slot);
            TypeId type = pd.resultType.getTypeId();
            if (type == INVALID_TYPE_ID) {
                if (const auto it = declInfo.find(&pd); it != declInfo.end()) {
                    type = it->second.type;
                }
            }
            if (type == INVALID_TYPE_ID && pd.m_type && refKindOfTypeSpec(pd.m_type.get(), attrs).has_value()) {
                shape.paramRefLike.push_back(true);
                ++slot;
                continue;
            }
            shape.paramRefLike.push_back(isRefLikeType(store, type));
            ++slot;
        }
    }
    if (fn.m_captures) {
        for (const auto& cap : *fn.m_captures) {
            if (!cap || !cap->is<Capture>()) {
                continue;
            }
            const auto& c = static_cast<const Capture&>(*cap);
            shape.captureNode.emplace(c.text(), &c);
        }
    }
    return shape;
}

/// Только простые корни lvalue (Ident/MemberAccess/ArrayAccess/`*ref`); прочие выражения не адресуемы.
/// `Receiver` — данные приёмника (`$0`/поля this); `RefArg` — данные, доступные через
/// pointer-like значение (ссылочный параметр, reference-like локальный handle, ссылочный захват).
/// Разделение обязательно для C++-контракта `func_const`: он запрещает читать данные, на которые
/// указывает ССЫЛОЧНЫЙ аргумент (gcc/clang оптимизируют такое чтение как отсутствующее), но чтение
/// полей приёмника компиляторы обрабатывают корректно.
enum class Target : std::uint8_t { None, Local, Global, Receiver, RefArg, Unknown };

struct Access {
    bool read = false;
    bool write = false;
};

bool isLiteralValue(const AstNodeBase& node) noexcept {
    switch (node.kind()) {
    case ParserToken::Kind::IntLiteral:
    case ParserToken::Kind::FloatLiteral:
    case ParserToken::Kind::StrChar:
    case ParserToken::Kind::StrWChar:
    case ParserToken::Kind::StrChar8:
    case ParserToken::Kind::StrChar16:
    case ParserToken::Kind::StrChar32:
    case ParserToken::Kind::RationalLiteral:
        return true;
    default:
        return false;
    }
}

/// Блокирующий авто-вывод факт с местом в тексте (кандидат ручного противоречия).
enum class BlockKind : std::uint8_t { Throws, Virtual };

struct BlockSite {
    BlockKind kind = BlockKind::Throws;
    MapperRange range{};
};

/// Структурный анализ путей выхода тела (консервативно): источник noreturn/willreturn.
struct ReturnFacts {
    bool mayReturn = false;      ///< есть достижимый `return`
    bool mayFallThrough = false; ///< есть путь до конца тела без терминатора
    bool mayThrowOut = false;    ///< есть путь, покидающий тело необработанным броском
    bool hasLoop = false;        ///< в теле есть цикл (завершение не доказано)
};

struct Summary {
    bool readsGlobals = false;
    bool writesGlobals = false;
    bool readsReceiver = false;
    bool writesReceiver = false;
    bool readsRefArg = false;
    bool writesRefArg = false;
    bool unknownEffects = false;
    /// Тело обращения не является контрактом эффектов: `Throws` — может бросить (наблюдаемый
    /// эффект), `Virtual` — фактическая реализация определяется динамическим типом. Оба блокируют
    /// авто-вывод и являются кандидатами ручного противоречия; хранится РАННЕЕ место в тексте.
    std::optional<BlockSite> block;
    MapperRange firstWriteGlobal{};
    MapperRange firstReadGlobal{};
    MapperRange firstWriteReceiver{};
    /// Поля приёмника, записанные В ТЕЛЕ (прямая запись): для проверки «`@[mutable@]`-метод пишет
    /// только `@[mutable@]`-поля». Транзитивные записи через вызовы сюда не входят (консервативно).
    struct ReceiverFieldWrite {
        const AstNodeBase* fieldDecl = nullptr;
        MapperRange writeRange{};
    };
    std::vector<ReceiverFieldWrite> writtenReceiverFields;
    /// Прямые вызовы НЕ-const методов на приёмнике (`this.foo()`/`foo()`): для проверки
    /// «const-метод вызывает только const-методы своего класса».
    std::vector<std::pair<MapperRange, std::string>> nonConstReceiverCalls;
    MapperRange firstReadRefArg{};
    MapperRange firstWriteRefArg{};
};

struct Edge {
    DeclId callee{};
    Target receiver = Target::None;
    std::vector<Target> argTargets;
    std::vector<bool> argRefLike;
    MapperRange range{};
    /// Ребро, не участвующее в распространении чистоты (ctor: тело не контракт); нужно потоковой
    /// решётке. Единый список вызовов ([fact.owner]).
    bool purityOpaque = false;
};

/// Потоковое нарушение прямой безопасности тела: вид (обращение/вызов), место, имя.
struct ThreadIssue {
    MapperRange range{};
    bool unsafeCall = false;
    std::string name;
    bool present = false;
};

struct FunctionNode {
    const FuncDecl* decl = nullptr;
    std::vector<const FuncDecl*> aliases; ///< все узлы одного канонического объявления
};

/// Владелец метода (имя типа-владельца и его TypeId). ЕДИНАЯ запись на каноническое объявление —
/// в `FunctionRecord` ([fact.no-ordinal-coupling]: нет отдельного контейнера methods, ключуемого тем же `FuncDecl*`).
struct MethodOwner {
    std::string name;
    TypeId type{INVALID_TYPE_ID};
};

/// ЕДИНАЯ запись на каноническое объявление: локальные факты эффектов (чистота), рёбра вызовов,
/// форма (слоты параметров/захваты), владелец метода и потоковые факты. Временная таблица прохода;
/// постоянный результат — атрибут на узле ([fact.owner]).
struct FunctionRecord {
    FunctionNode node;
    Summary summary;
    std::vector<Edge> edges;
    FunctionShape shape;
    ReturnFacts returns;
    /// Тело создаёт/копирует только скалярные значения (C++-безопасность авто-контрактов);
    /// считается ОДИН раз при сборе эффектов тела.
    bool bodyScalarOnly = false;
    MethodOwner owner;
    ThreadIssue threadIssue;
    bool threadSafe = false;
};

/// Структурные факты модуля для процедур эффектов и потоковой безопасности.
struct StructureIndex {
    std::unordered_map<TypeId, std::vector<const VarDecl*>> typeFields;
    /// Конструкторы по owner type в ПОРЯДКЕ объявления (детерминированный выбор, [determinism.reproducibility]).
    std::unordered_map<TypeId, std::vector<const FuncDecl*>> ctors;
    std::unordered_set<TypeId> analyzedTypes;
    std::unordered_set<TypeId> typesWithUserBases;
    std::unordered_set<const AstNodeBase*> fieldDecls;
};

struct ResolvedCall {
    const FuncDecl* target = nullptr;
    bool native = false;
    bool unresolved = false;
    /// Вызов полиморфный (`@[virtual@]`/`@[override@]`): фактическая реализация определяется
    /// динамическим типом объекта, поэтому тело статически выбранного метода НЕ является
    /// контрактом эффектов ([fact.owner]: факт виртуальности — `CallableOverload::isVirtual`, `types/call`).
    bool virtualDispatch = false;
};

const FuncDecl* freeCallTarget(const CallExpr& call, bool& isTypeCtor) {
    isTypeCtor = false;
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return nullptr;
    }
    const auto* ident = asNode<IdentName>(call.m_callee.get());
    if (ident == nullptr) {
        return nullptr;
    }
    if (ident->isTypeName()) {
        isTypeCtor = true;
        return nullptr;
    }
    return (ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>()) ? ident->resolvedDecl->as<FuncDecl>() : nullptr;
}

ResolvedCall resolveMethodCall(const TypeReadModel& reg, const std::map<DeclId, FunctionRecord>& records, const Binary& memberAccess, TypeId objectType) {
    ResolvedCall out;
    const auto* call = asNode<CallExpr>(memberAccess.m_right.get());
    if (call == nullptr || call->m_callee == nullptr || call->m_callee->kind() != ParserToken::Kind::Ident || objectType == INVALID_TYPE_ID) {
        out.unresolved = true;
        return out;
    }
    // Generic/структурный приёмник: метод выбирается по bound/инстанцированию, а тело
    // статически выбранного кандидата не является контрактом для фактического типа.
    if (reg.store().isTemplateParamType(objectType)) {
        out.unresolved = true;
        return out;
    }
    const std::string_view name = requiredText(*call->m_callee);
    const auto info = reg.methods().findMethodInfo(objectType, name);
    if (!info.has_value()) {
        out.unresolved = true;
        return out;
    }
    out.native = info->isNative;
    const CallableOverload* chosen = nullptr;
    if (info->entries.size() == 1) {
        chosen = &info->entries.front();
    } else {
        for (const CallableOverload& entry : info->entries) {
            if (entry.signature == call->selection.effectiveSignature) {
                chosen = &entry;
                break;
            }
        }
    }
    if (chosen == nullptr || !chosen->decl.isValid()) {
        out.unresolved = !out.native;
        return out;
    }
    out.virtualDispatch = chosen->isVirtual;
    const auto it = records.find(chosen->decl);
    if (it == records.end() || it->second.node.decl == nullptr) {
        out.unresolved = !out.native;
        return out;
    }
    out.target = it->second.node.decl;
    return out;
}

bool rangeBefore(MapperRange a, MapperRange b);
void keepEarliest(MapperRange& slot, MapperRange candidate);

/// Зафиксировать эффект обращения в summary. `changed` (необязательный) — монотонная отметка для
/// неподвижной точки (диапазоны не влияют на сходимость).
void recordEffect(Summary& summary, Target target, Access access, MapperRange range, bool* changed = nullptr) {
    const auto set = [changed](bool& slot, bool value) {
        if (value && !slot) {
            slot = true;
            if (changed != nullptr) {
                *changed = true;
            }
        }
    };
    switch (target) {
    case Target::Local:
    case Target::None:
        return;
    case Target::Unknown:
        set(summary.unknownEffects, true);
        return;
    case Target::Global:
        if (access.read) {
            set(summary.readsGlobals, true);
            keepEarliest(summary.firstReadGlobal, range);
        }
        if (access.write) {
            set(summary.writesGlobals, true);
            keepEarliest(summary.firstWriteGlobal, range);
        }
        return;
    case Target::Receiver:
        if (access.read) {
            set(summary.readsReceiver, true);
        }
        if (access.write) {
            set(summary.writesReceiver, true);
            keepEarliest(summary.firstWriteReceiver, range);
        }
        return;
    case Target::RefArg:
        if (access.read) {
            set(summary.readsRefArg, true);
            keepEarliest(summary.firstReadRefArg, range);
        }
        if (access.write) {
            set(summary.writesRefArg, true);
            keepEarliest(summary.firstWriteRefArg, range);
        }
        return;
    }
}

/// Ранее из двух диапазонов (диагностика — по первому нарушению в тексте). Валидный диапазон
/// всегда раньше невалидного: невалидный не несёт позиции и не должен вытеснять реальное место
/// нарушения. Согласовано с сортировкой диагностик (`valid` первыми).
bool rangeBefore(MapperRange a, MapperRange b) {
    if (a.isInvalid() != b.isInvalid()) {
        return !a.isInvalid();
    }
    if (a.isInvalid()) {
        return false;
    }
    return (a <=> b) < 0;
}

void keepEarliest(MapperRange& slot, MapperRange candidate) {
    if (!candidate.isInvalid() && (slot.isInvalid() || rangeBefore(candidate, slot))) {
        slot = candidate;
    }
}

/// Зафиксировать блокирующее авто-вывод обращение: хранится РАННЕЕ место в тексте (диагностика —
/// по первому нарушению). `kind` — чем именно блокируется (для текста ручной диагностики).
void markBlock(Summary& summary, BlockKind kind, MapperRange range) {
    if (!summary.block.has_value() || rangeBefore(range, summary.block->range)) {
        summary.block = BlockSite{kind, range};
    }
}

/// Множество исходов блока (структурный анализ путей выхода, консервативно).
struct ExitSet {
    bool returns = false; ///< есть путь с `return`
    bool falls = true;    ///< есть путь до конца блока
    bool throws = false;  ///< есть путь с необработанным броском
};

ExitSet unionExits(ExitSet a, const ExitSet& b) {
    a.returns = a.returns || b.returns;
    a.falls = a.falls || b.falls;
    a.throws = a.throws || b.throws;
    return a;
}

ExitSet exitsOfList(const std::vector<AstNodePtr>& stmts);

ExitSet exitsOfNode(const AstNodeBase& node) {
    if (node.is<FuncDecl>()) {
        return ExitSet{false, true, false}; // вложенная функция: не терминатор текущего тела
    }
    if (node.kind() == ParserToken::Kind::ReturnStmt) {
        return ExitSet{true, false, false}; // именованный исход `func %| v |%` = возврат из функции
    }
    if (node.kind() == ParserToken::Kind::ThrowStmt) {
        return ExitSet{false, false, true}; // неименованный исход `%| e |%` = исключение
    }
    if (node.kind() == ParserToken::Kind::BreakStmt || node.kind() == ParserToken::Kind::ContinueStmt || node.kind() == ParserToken::Kind::CoroutineYield) {
        return ExitSet{false, false, false}; // выход из цикла/корутины, не из функции
    }
    if (const auto* ifn = asNode<IfStmt>(node)) {
        ExitSet out{false, false, false};
        out = unionExits(out, ifn->m_body ? exitsOfNode(*ifn->m_body) : ExitSet{false, true, false});
        out = unionExits(out, ifn->m_else ? exitsOfNode(*ifn->m_else) : ExitSet{false, true, false});
        return out;
    }
    if (const auto* w = asNode<WhileStmt>(node)) {
        const ExitSet body = w->m_body ? exitsOfNode(*w->m_body) : ExitSet{false, true, false};
        return ExitSet{body.returns, true, body.throws}; // условие может быть ложно сразу
    }
    if (const auto* d = asNode<DoWhileStmt>(node)) {
        return d->m_body ? exitsOfNode(*d->m_body) : ExitSet{false, true, false};
    }
    if (const auto* m = asNode<MatchStmt>(node)) {
        ExitSet out{false, m->m_default == nullptr, false};
        for (const auto& c : m->m_cases) {
            if (c.body) {
                out = unionExits(out, exitsOfNode(*c.body));
            }
        }
        if (m->m_default) {
            out = unionExits(out, exitsOfNode(*m->m_default));
        }
        return out;
    }
    if (const auto* t = asNode<TryCatchStmt>(node)) {
        ExitSet out = exitsOfList(t->m_body);
        for (const auto& c : t->m_catches) {
            if (c) {
                out = unionExits(out, exitsOfNode(*c));
            }
        }
        if (t->m_else) {
            out = unionExits(out, exitsOfNode(*t->m_else));
        }
        // Бросок внутри try имеет обработчик (явные ветки либо дефолтный по виду блока
        // `{- -}`/`{+ +}`/`{* *}`): пойманный путь продолжает выполнение ПОСЛЕ блока, поэтому
        // достижимо проваливание. Не считать try-бросок безусловным терминатором (иначе ложный
        // noreturn). Сам факт «может бросить наружу» сохраняем консервативно.
        if (out.throws) {
            out.falls = true;
        }
        return out;
    }
    if (const auto* ws = asNode<WithStmt>(node)) {
        ExitSet out = ws->m_body ? exitsOfNode(*ws->m_body) : ExitSet{false, true, false};
        if (ws->m_else) {
            out = unionExits(out, exitsOfNode(*ws->m_else));
        }
        if (ws->m_finally) {
            out = unionExits(out, exitsOfNode(*ws->m_finally));
        }
        return out;
    }
    if (const Sequence* seq = node.as_sequence()) {
        return exitsOfList(seq->m_body); // Sequence/ScopeBlock/CatchBlock: блок операторов
    }
    return ExitSet{false, true, false}; // выражение/объявление: не терминатор
}

ExitSet exitsOfList(const std::vector<AstNodePtr>& stmts) {
    ExitSet out; // пустой блок «проваливается»
    for (const AstNodePtr& stmt : stmts) {
        if (!stmt || !out.falls) {
            continue; // недостижимый хвост после терминатора
        }
        const ExitSet se = exitsOfNode(*stmt);
        out.returns = out.returns || se.returns;
        out.throws = out.throws || se.throws;
        out.falls = se.falls;
    }
    return out;
}

bool bodyContainsLoop(const AstNodeBase& node) {
    if (node.is<FuncDecl>()) {
        return false; // циклы вложенной функции — не циклы текущего тела
    }
    if (node.is<WhileStmt>() || node.is<DoWhileStmt>()) {
        return true;
    }
    for (const AstNodePtr& child : node.children()) {
        if (child && bodyContainsLoop(*child)) {
            return true;
        }
    }
    return false;
}

ReturnFacts analyzeReturns(const std::vector<AstNodePtr>& body) {
    ReturnFacts facts;
    const ExitSet exits = exitsOfList(body);
    facts.mayReturn = exits.returns;
    facts.mayFallThrough = exits.falls;
    facts.mayThrowOut = exits.throws;
    for (const AstNodePtr& stmt : body) {
        if (stmt && bodyContainsLoop(*stmt)) {
            facts.hasLoop = true;
            break;
        }
    }
    return facts;
}

class BodyEffects;
class ThreadWalker;

class FunctionAttrsPass {
  public:
    explicit FunctionAttrsPass(AnalysisContext& actx)
    : m_actx(actx)
    , m_symbols(actx.symbols())
    , m_reg(actx.ctx().readTypes())
    , m_attrs(actx.ctx().attrs()) {}

    void run(const std::vector<AstNodePtr>& roots);

    /// Единый граф вызовов, построенный проходом (потребитель — stack-check).
    [[nodiscard]] const AstCallGraph& graph() const noexcept { return m_graph; }

  private:
    AnalysisContext& m_actx;
    SymbolTable& m_symbols;
    TypeReadModel m_reg;
    const AttrPool& m_attrs;

    std::unordered_map<const AstNodeBase*, DeclInfo> m_declInfo;
    StructureIndex m_structure;
    std::map<DeclId, FunctionRecord> m_records;
    AstCallGraph m_graph;
    const std::vector<AstNodePtr>* m_roots = nullptr;
    /// Захваты лямбд: их применимость к функциональным атрибутам проверяет name resolution
    /// (захваты не входят в `children()`, а module-level лямбды могут быть вне verify-roots).
    std::unordered_set<const AstNodeBase*> m_captureNodes;

    [[nodiscard]] DeclId keyOf(const FuncDecl& f) const;
    /// Добавить call-ребро, отсутствующее в эффектах тела (ctor): участвует только в потоковой решётке.
    void addThreadOnlyEdge(const FuncDecl& caller, const FuncDecl& callee, MapperRange range);
    [[nodiscard]] bool isMethod(const FuncDecl& f) const;
    [[nodiscard]] std::string_view ownerNameOf(const FuncDecl& f) const;
    [[nodiscard]] TypeId ownerTypeOf(const FuncDecl& f) const;
    /// Имя функции — имя её типа-владельца (конструктор) или то же с префиксом `~` (деструктор).
    [[nodiscard]] bool isCtorOrDtor(const FuncDecl& fn) const;
    void clearAutoEffectAttrs(const std::vector<AstNodePtr>& roots);
    void collectDeclInfo();
    void collectStructure(const std::vector<AstNodePtr>& roots);
    void collectFunction(const FuncDecl& fn);
    void collectBodyEffects(const FuncDecl& fn);
    void runThreadWalkers();
    /// Единый граф вызовов (узлы — канонические функции): сходимость обеих решёток и stack-check.
    void buildCallGraph();
    void solve(const std::vector<std::vector<std::size_t>>& components);
    void analyzeThreadSafety(const std::vector<std::vector<std::size_t>>& components);
    void reportAndInfer();
    [[nodiscard]] bool groupHasManualThread(const FuncDecl& fn) const;
    [[nodiscard]] bool declThreadSafe(const AstNodeBase* decl, const AstNodeBase* typeNode, TypeId type) const;

    [[nodiscard]] bool isAutoPrimitive(TypeId type) const;
    [[nodiscard]] TypeId annotationType(const AstNodePtr& node) const;
    [[nodiscard]] bool hasManual(const AstNodeAttr& node, AttrId id) const;
    [[nodiscard]] std::optional<AttrId> lookup(const std::string_view name) const;
    /// Общие условия публикации авто-контракта тела (noreturn/willreturn/noexcept): именованная
    /// функция с телом, не шаблон/virtual/override/корутина/main, не конструктор/деструктор.
    [[nodiscard]] bool autoContractEligible(const FuncDecl& fn) const;
    [[nodiscard]] bool autoPurityEligible(const FunctionRecord& record) const;
    /// Функция может нести авто-`@[noexcept@]`: тело доказанно не бросает (тот же факт throw, что
    /// блокирует func_const/func_pure). Критерий C++-безопасности совпадает с чистотой, но `Void`-возврат
    /// допустим (noexcept не зависит от типа возврата).
    [[nodiscard]] bool autoNoexceptEligible(const FunctionRecord& record) const;
    /// Добавить авто-атрибут всем узлам канонического объявления (`manual=false`), если его нет.
    void addAutoAttrToAliases(const FunctionRecord& record, AttrId id) const;
    /// Функция может нести авто-`@[thread@]`: тело есть, не main, не шаблон/виртуальный/override/
    /// корутина, не конструктор/деструктор. Лямбда ДОПУСТИМА (у `@[thread@]` нет C++-эмиссии) —
    /// иначе цель запуска-лямбда не имела бы контракта. Ручной `@[thread@]` уже стоит — авто не дублируется.
    [[nodiscard]] bool autoThreadEligible(const FuncDecl& fn) const;
    /// Тело не создаёт/не копирует не-скалярные значения (String/контейнеры/Any/записи):
    /// конструкция/копирование/уничтожение таких значений в C++ может бросить, а `func_const`/
    /// `func_pure` запрещают наблюдаемые эффекты (clang/gnu иначе теряют исключения).
    [[nodiscard]] bool bodyIsScalarOnly(const FuncDecl& fn) const;

    friend class BodyEffects;
    friend class ThreadWalker;
};

/// Сбор эффектов ОДНОГО тела: прямые обращения (глобалы/ссылки/`$0`) и рёбра вызовов.
/// Локальные переменные, захваченные лямбдой копии, приёмники-локальные объекты эффекта не дают.
class BodyEffects {
  public:
    BodyEffects(FunctionAttrsPass& pass, const FuncDecl& fn, const FunctionShape& shape, Summary& summary, std::vector<Edge>& edges)
    : m_pass(pass)
    , m_actx(pass.m_actx)
    , m_fn(fn)
    , m_shape(shape)
    , m_summary(summary)
    , m_edges(edges) {}

    void collect();

  private:
    FunctionAttrsPass& m_pass;
    AnalysisContext& m_actx;
    const FuncDecl& m_fn;
    const FunctionShape& m_shape;
    Summary& m_summary;
    std::vector<Edge>& m_edges;

    [[nodiscard]] TypeId typeOf(const AstNodeBase* node) const;
    [[nodiscard]] Target targetOf(const AstNodeBase* node) const;
    [[nodiscard]] Target targetOfDecl(const AstNodeBase* decl) const;
    /// Доступ к данным через reference-like handle: Local-значение повышается до RefArg.
    [[nodiscard]] Target promoteRefHandle(Target base, const AstNodeBase* operand) const;
    [[nodiscard]] bool isFieldDecl(const AstNodeBase* decl) const;
    [[nodiscard]] bool isMethodOwner() const { return m_pass.isMethod(m_fn); }

    void record(Target target, Access access, MapperRange range);
    /// Запись поля приёмника в теле (прямая): фиксируем VarDecl поля для проверки `@[mutable@]`.
    void captureReceiverFieldWrite(const AstNodeBase* lvalue);
    /// Поле приёмника за lvalue-выражением (`f`, `x.f`, `x.f[i]`); nullptr — не поле приёмника.
    [[nodiscard]] const AstNodeBase* receiverFieldOf(const AstNodeBase* lvalue) const;
    void markUnknown();
    void markThrow(MapperRange range);
    void markVirtualCall(MapperRange range);

    void walkNode(const AstNodeBase& node);
    /// Обход ЦЕЛИ присваивания: цель уже записана как write; дополнительно обходятся только
    /// под-выражения lvalue (индексы/разыменование), но сама цель НЕ читается как значение.
    void walkAssignTarget(const AstNodeBase& node);
    void walkBody(const std::vector<AstNodePtr>& body);
    void handleBinary(const Binary& bin);
    void handleDestructure(const DestructureDecl& node);
    void handleFreeCall(const CallExpr& call);
    void handleMethodCall(const Binary& memberAccess);
    void applyCallee(const FuncDecl* target, const CallExpr& call, Target receiver, bool hasReceiver);
    void applyContract(const FuncDecl* target, const CallExpr& call, Target receiver, bool hasReceiver);
    void applyNative(const CallExpr& call, Target receiver, bool hasReceiver);
    void walkArguments(const CallExpr& call);
    [[nodiscard]] std::vector<Target> argumentTargets(const CallExpr& call) const;
    [[nodiscard]] std::vector<bool> argumentRefLike(const CallExpr& call) const;
    [[nodiscard]] bool groupHasManual(const FuncDecl& target, AttrId id) const;

    [[nodiscard]] std::vector<const AstNodeBase*> argumentValues(const CallExpr& call) const;
};

void BodyEffects::collect() {
    if (m_fn.body() != nullptr) {
        walkBody(*m_fn.body());
    }
}

TypeId BodyEffects::typeOf(const AstNodeBase* node) const {
    if (node == nullptr) {
        return INVALID_TYPE_ID;
    }
    TypeId type = m_actx.facts().exprType(*node);
    if (type != INVALID_TYPE_ID) {
        return type;
    }
    if (const auto* ident = asNode<IdentName>(node); ident != nullptr && ident->valueType.isValid()) {
        return ident->valueType.getTypeId();
    }
    if (const auto* arg = asNode<Parameter>(node); arg != nullptr && arg->resultType.isValid()) {
        return arg->resultType.getTypeId();
    }
    if (const auto* self = asNode<SelfExpr>(node); self != nullptr && self->resultType.isValid()) {
        return self->resultType.getTypeId();
    }
    if (const auto* ref = asNode<ArgRefExpr>(node); ref != nullptr && ref->resultType.isValid()) {
        return ref->resultType.getTypeId();
    }
    if (node->is<VarDecl>() || node->is<Parameter>() || node->is<TemplateParam>() || node->is<Capture>()) {
        if (const auto it = m_pass.m_declInfo.find(node); it != m_pass.m_declInfo.end()) {
            return it->second.type;
        }
    }
    return INVALID_TYPE_ID;
}

bool BodyEffects::isFieldDecl(const AstNodeBase* decl) const {
    return decl != nullptr && m_pass.m_structure.fieldDecls.contains(decl);
}

Target BodyEffects::targetOfDecl(const AstNodeBase* decl) const {
    if (decl == nullptr) {
        return Target::Unknown;
    }
    if (decl->is<Parameter>() || decl->is<Capture>() || decl->is<TemplateParam>()) {
        // Значение параметра/захвата читается КАК ЗНАЧЕНИЕ (Local); доступ к pointed-to data
        // даёт RefArg только через MemberAccess/ArrayAccess/RefTake (targetOf повышает Local →
        // RefArg для reference-like handle). Иначе передача `p` в opaque-вызов ложно считалась бы
        // чтением через ссылку.
        return Target::Local;
    }
    if (decl->is<VarDecl>()) {
        if (isFieldDecl(decl)) {
            return isMethodOwner() ? Target::Receiver : Target::Unknown;
        }
        const auto it = m_pass.m_declInfo.find(decl);
        if (it == m_pass.m_declInfo.end()) {
            return Target::Unknown;
        }
        return it->second.storage == Storage::Local ? Target::Local : Target::Global;
    }
    return Target::Unknown;
}

Target BodyEffects::promoteRefHandle(Target base, const AstNodeBase* operand) const {
    return base == Target::Local && isRefLikeType(m_pass.m_reg.store(), typeOf(operand)) ? Target::RefArg : base;
}

Target BodyEffects::targetOf(const AstNodeBase* node) const {
    if (node == nullptr) {
        return Target::None;
    }
    if (node->is<SelfExpr>()) {
        return Target::Receiver;
    }
    if (const auto* ident = asNode<IdentName>(node)) {
        if (ident->isTypeName()) {
            return Target::Global;
        }
        if (m_shape.captureNode.find(ident->text()) != m_shape.captureNode.end()) {
            return Target::Local; // значение захвата; доступ к pointed-to data — через RefTake/члены
        }
        return targetOfDecl(ident->resolvedDecl);
    }
    if (node->is<Parameter>() || node->is<Capture>()) {
        return targetOfDecl(node);
    }
    if (node->kind() == ParserToken::Kind::MemberAccess) {
        const auto& ma = static_cast<const Binary&>(*node);
        if (ma.m_left && ma.m_left->is<IdentName>() && ma.m_left->as<IdentName>()->isTypeName()) {
            return Target::Global;
        }
        Target target = targetOf(ma.m_left.get());
        return promoteRefHandle(target, ma.m_left.get());
    }
    if (node->kind() == ParserToken::Kind::ArrayAccess) {
        const auto& aa = static_cast<const Binary&>(*node);
        return promoteRefHandle(targetOf(aa.m_left.get()), aa.m_left.get());
    }
    if (const auto* take = asNode<RefTakeExpr>(node); take != nullptr) {
        const AstNodeBase* operand = take->m_body.empty() ? nullptr : take->m_body.front().get();
        return promoteRefHandle(targetOf(operand), operand);
    }
    if (const auto* make = asNode<RefMakeExpr>(node); make != nullptr) {
        const AstNodeBase* operand = make->m_body.empty() ? nullptr : make->m_body.front().get();
        return targetOf(operand);
    }
    return Target::None;
}

void BodyEffects::record(Target target, Access access, MapperRange range) {
    recordEffect(m_summary, target, access, range, nullptr);
}

const AstNodeBase* BodyEffects::receiverFieldOf(const AstNodeBase* lvalue) const {
    if (lvalue == nullptr) {
        return nullptr;
    }
    if (const auto* id = asNode<IdentName>(lvalue); id != nullptr) {
        return (id->resolvedDecl != nullptr && isFieldDecl(id->resolvedDecl)) ? id->resolvedDecl : nullptr;
    }
    if (lvalue->kind() == ParserToken::Kind::MemberAccess) {
        const auto* ma = lvalue->as<Binary>();
        if (ma != nullptr && ma->m_right != nullptr) {
            if (const auto* id = asNode<IdentName>(ma->m_right.get()); id != nullptr && id->resolvedDecl != nullptr && isFieldDecl(id->resolvedDecl)) {
                return id->resolvedDecl;
            }
        }
        return nullptr;
    }
    if (lvalue->kind() == ParserToken::Kind::ArrayAccess) {
        const auto* a = lvalue->as<Binary>();
        return a != nullptr ? receiverFieldOf(a->m_left.get()) : nullptr;
    }
    return nullptr;
}

void BodyEffects::captureReceiverFieldWrite(const AstNodeBase* lvalue) {
    const AstNodeBase* fieldDecl = receiverFieldOf(lvalue);
    if (fieldDecl != nullptr && targetOfDecl(fieldDecl) == Target::Receiver) {
        m_summary.writtenReceiverFields.push_back(Summary::ReceiverFieldWrite{fieldDecl, lvalue != nullptr ? lvalue->range() : MapperRange{}});
    }
}

void BodyEffects::markUnknown() {
    m_summary.unknownEffects = true;
}

void BodyEffects::markThrow(MapperRange range) {
    markBlock(m_summary, BlockKind::Throws, range);
}

void BodyEffects::markVirtualCall(MapperRange range) {
    markBlock(m_summary, BlockKind::Virtual, range);
}

void BodyEffects::walkBody(const std::vector<AstNodePtr>& body) {
    for (const AstNodePtr& stmt : body) {
        if (stmt) {
            walkNode(*stmt);
        }
    }
}

void BodyEffects::walkNode(const AstNodeBase& node) {
    if (node.is<FuncDecl>()) {
        return; // вложенная функция/лямбда анализируется отдельным узлом
    }
    if (node.kind() == ParserToken::Kind::ReturnStmt) {
        // `return _;` — none-возврат: не значение и не обращение к имени (для Void — пустой return).
        if (const auto* jump = asNode<JumpStmt>(node); jump != nullptr && jump->m_value && !isNoneMarker(jump->m_value.get())) {
            walkNode(*jump->m_value);
        }
        return;
    }
    if (node.kind() == ParserToken::Kind::EmbedExpr) {
        // `{% ... %}` — unsafe-блок: содержимое (сырой C++) не анализируется, поэтому любые
        // эффекты (чтение/запись глобального состояния, бросок, побочные действия) считаются
        // НЕИЗВЕСТНЫМИ. Тот же факт, что и для native-вызова: блокирует авто-вывод чистоты/
        // `noexcept` и делает ручной атрибут недоказуемым (иначе — ложный `__attribute__((const))`).
        markUnknown();
        return;
    }
    if (node.kind() == ParserToken::Kind::ThrowStmt) {
        markThrow(node.range());
        if (const auto* jump = asNode<JumpStmt>(node); jump != nullptr && jump->m_value && !isNoneMarker(jump->m_value.get())) {
            walkNode(*jump->m_value);
        }
        return;
    }
    if (const auto* var = asNode<VarDecl>(node); var != nullptr) {
        if (var->m_initializer) {
            walkNode(*var->m_initializer);
        }
        return;
    }
    if (node.is<SelfExpr>()) {
        record(Target::Receiver, Access{true, false}, node.range());
        return;
    }
    if (const auto* arg = asNode<CallArgument>(node); arg != nullptr) {
        if (arg->m_value) {
            walkNode(*arg->m_value);
        }
        return;
    }
    if (const auto* elem = asNode<ElementMember>(node); elem != nullptr) {
        if (elem->m_value) {
            walkNode(*elem->m_value);
        }
        return;
    }
    if (const auto* destr = asNode<DestructureDecl>(node); destr != nullptr) {
        handleDestructure(*destr);
        return;
    }
    if (const auto* take = asNode<RefTakeExpr>(node); take != nullptr) {
        if (throwsAtRuntime(node)) {
            markThrow(node.range());
        }
        record(targetOf(take), Access{true, false}, take->range());
        for (const auto& child : take->children()) {
            if (child) {
                walkNode(*child);
            }
        }
        return;
    }
    if (const auto* make = asNode<RefMakeExpr>(node); make != nullptr) {
        for (const auto& child : make->children()) {
            if (child) {
                walkNode(*child);
            }
        }
        return;
    }
    if (const auto* bin = asNode<Binary>(node); bin != nullptr) {
        handleBinary(*bin);
        return;
    }
    if (const auto* call = asNode<CallExpr>(node); call != nullptr) {
        handleFreeCall(*call);
        return;
    }
    if (const auto* ident = asNode<IdentName>(node); ident != nullptr) {
        record(targetOf(ident), Access{true, false}, ident->range());
        return;
    }
    for (const auto& child : node.children()) {
        if (child) {
            walkNode(*child);
        }
    }
}

void BodyEffects::walkAssignTarget(const AstNodeBase& node) {
    const ParserToken::Kind kind = node.kind();
    if (kind == ParserToken::Kind::MemberAccess || kind == ParserToken::Kind::ArrayAccess) {
        const auto& bin = static_cast<const Binary&>(node);
        if (bin.m_left) {
            walkAssignTarget(*bin.m_left); // база цели: чтения самой цели нет
        }
        if (kind == ParserToken::Kind::ArrayAccess && bin.m_right) {
            walkNode(*bin.m_right); // индекс читается и может иметь эффекты
        }
        return;
    }
    if (node.is<RefTakeExpr>()) {
        for (const auto& child : node.children()) {
            if (child) {
                walkNode(*child); // разыменование (`*p = ...`): указатель читается
            }
        }
        return;
    }
    if (node.is<IdentName>() || node.is<VarDecl>()) {
        return; // чистая запись: цель значения не читает
    }
    walkNode(node); // неизвестная форма lvalue: консервативный обход
}

void BodyEffects::handleDestructure(const DestructureDecl& node) {
    if (throwsAtRuntime(node)) {
        markThrow(node.range());
    }
    if (node.m_isAssign) {
        for (const auto& target : node.m_targets) {
            if (target.name) {
                record(targetOf(target.name.get()), Access{false, true}, target.name->range());
            }
        }
    }
    if (node.m_source) {
        walkNode(*node.m_source);
    }
}

void BodyEffects::handleBinary(const Binary& bin) {
    const ParserToken::Kind kind = bin.kind();
    if (throwsAtRuntime(bin)) {
        markThrow(bin.range());
    }
    if (kind == ParserToken::Kind::MemberAccess) {
        if (bin.m_right && bin.m_right->is<CallExpr>()) {
            handleMethodCall(bin);
            return;
        }
        record(targetOf(&bin), Access{true, false}, bin.range());
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        return;
    }
    if (kind == ParserToken::Kind::ArrayAccess) {
        const TypeId container = typeOf(bin.m_left.get());
        if (container != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(container)) {
            markUnknown(); // user-defined operator[] может иметь произвольные эффекты
        } else {
            record(targetOf(&bin), Access{true, false}, bin.range());
        }
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        if (bin.m_right) {
            walkNode(*bin.m_right);
        }
        return;
    }
    if (isTypeCheckOp(bin.m_op)) {
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        return; // правый операнд — тип (compile-time), не выражение
    }
    if (isPlainAssignOp(bin.m_op)) {
        record(targetOf(bin.m_left.get()), Access{false, true}, bin.range());
        captureReceiverFieldWrite(bin.m_left.get());
        if (bin.m_left) {
            walkAssignTarget(*bin.m_left); // под-выражения lvalue (индексы/вызовы), но не чтение цели
        }
        if (bin.m_right) {
            walkNode(*bin.m_right);
        }
        return;
    }
    if (isCompoundAssignOp(bin.m_op) || isIncDecOp(bin.m_op) || isSwapOp(bin.m_op) || bin.m_op == BinaryOp::Append) {
        record(targetOf(bin.m_left.get()), Access{true, true}, bin.range());
        captureReceiverFieldWrite(bin.m_left.get());
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        if (bin.m_right) {
            walkNode(*bin.m_right);
        }
        return;
    }
    if (bin.m_op == BinaryOp::Declare) {
        record(targetOf(bin.m_left.get()), Access{false, true}, bin.range());
        if (bin.m_left) {
            walkAssignTarget(*bin.m_left);
        }
        if (bin.m_right) {
            walkNode(*bin.m_right);
        }
        return;
    }
    if (bin.m_op == BinaryOp::TypeCreate || bin.m_op == BinaryOp::TypeAlias) {
        return; // объявление/алиас типа: compile-time, эффектов нет
    }
    // Пользовательский оператор record-типа может иметь произвольные эффекты; встроенные операции
    // (числа/строки/контейнеры) не обращаются к глобальному состоянию языка.
    const TypeId leftType = typeOf(bin.m_left.get());
    const TypeId rightType = typeOf(bin.m_right.get());
    const bool userOperator = (leftType != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(leftType)) ||
                              (rightType != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(rightType));
    if (userOperator) {
        markUnknown();
    }
    if (bin.m_left) {
        walkNode(*bin.m_left);
    }
    if (bin.m_right) {
        walkNode(*bin.m_right);
    }
}

void BodyEffects::handleFreeCall(const CallExpr& call) {
    walkArguments(call);
    if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
        const auto* calleeIdent = call.m_callee->as<IdentName>();
        const auto descriptor = calleeIdent != nullptr ? builtinCallableOfDecl(calleeIdent->resolvedBuiltin) : std::nullopt;
        if (descriptor.has_value() && descriptor->intrinsic() == IntrinsicId::kIif) {
            // `_iif_(cond, then, else)`: ленивый выбор значения; для консервативной оценки
            // эффектов учитываем условие и обе ветви (как обычные аргументы), не помечая тело
            // непрозрачным из-за отсутствующего символа интринсика.
            return;
        }
    }
    if (call.m_callee && call.m_callee->kind() != ParserToken::Kind::Ident) {
        walkNode(*call.m_callee); // вызов через значение: эффекты вычисления callee
    }
    bool isTypeCtor = false;
    const FuncDecl* target = freeCallTarget(call, isTypeCtor);
    if (isTypeCtor) {
        const TypeId built = typeOf(&call);
        if (built != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(built)) {
            markUnknown(); // конструктор пользовательского типа: тело/поля не доказаны
        } else {
            markThrow(call.range()); // scalar-преобразование может бросить (проверяемое сужение)
        }
        return;
    }
    if (target == nullptr) {
        markUnknown();
        return;
    }
    // Голый внутриклассовый вызов метода (`priv()` = неявный `this.priv()`): если метод не const
    // (`@[const@]`) — из const-метода недопустим. Фиксируем для вызывающего.
    if (m_pass.isMethod(*target) && !utils::isStaticName(target->text()) && !target->has_attr(m_pass.m_attrs, attr::Const)) {
        m_summary.nonConstReceiverCalls.push_back({call.range(), std::string(requiredText(*target))});
    }
    applyCallee(target, call, Target::None, false);
}

void BodyEffects::handleMethodCall(const Binary& memberAccess) {
    const auto* call = asNode<CallExpr>(memberAccess.m_right.get());
    EXPECT(call != nullptr && "MemberAccess call requires CallExpr on the right");
    Target receiver = targetOf(memberAccess.m_left.get());
    receiver = promoteRefHandle(receiver, memberAccess.m_left.get()); // локальная ссылка → внешние данные
    if (memberAccess.m_left) {
        walkNode(*memberAccess.m_left);
    }
    walkArguments(*call);
    const ResolvedCall resolution = resolveMethodCall(m_pass.m_reg, m_pass.m_records, memberAccess, typeOf(memberAccess.m_left.get()));
    if (resolution.native) {
        applyNative(*call, receiver, true);
        return;
    }
    if (resolution.unresolved || resolution.target == nullptr) {
        markUnknown(); // импортированный/недоступный метод: тело не проанализировать
        return;
    }
    if (resolution.virtualDispatch) {
        markVirtualCall(memberAccess.range()); // динамическая реализация тела не является контрактом
        markUnknown();
        return;
    }
    // Вызов метода ЭТОГО класса на приёмнике не-`@[const@]` (не C++ const): из const-метода
    // недопустим (классический C++ — на const-объекте только const-методы). Фиксируем для вызывающего.
    if (receiver == Target::Receiver && !resolution.target->has_attr(m_pass.m_attrs, attr::Const)) {
        m_summary.nonConstReceiverCalls.push_back({memberAccess.range(), std::string(requiredText(*resolution.target))});
    }
    applyCallee(resolution.target, *call, receiver, true);
}

bool BodyEffects::groupHasManual(const FuncDecl& target, AttrId id) const {
    const DeclId key = m_pass.keyOf(target);
    const auto it = m_pass.m_records.find(key);
    if (it == m_pass.m_records.end()) {
        return m_pass.hasManual(target, id);
    }
    for (const FuncDecl* node : it->second.node.aliases) {
        if (node != nullptr && m_pass.hasManual(*node, id)) {
            return true;
        }
    }
    return false;
}

void BodyEffects::applyCallee(const FuncDecl* target, const CallExpr& call, Target receiver, bool hasReceiver) {
    EXPECT(target != nullptr && "applyCallee requires a resolved function target");
    const auto constId = m_pass.lookup(attr::FuncConst);
    const auto pureId = m_pass.lookup(attr::FuncPure);
    const bool manualConst = constId.has_value() && groupHasManual(*target, *constId);
    const bool manualPure = pureId.has_value() && groupHasManual(*target, *pureId);

    const auto it = m_pass.m_records.find(m_pass.keyOf(*target));
    if (it != m_pass.m_records.end() && it->second.node.decl != nullptr && it->second.node.decl->hasBody()) {
        Edge edge;
        edge.callee = it->first;
        edge.receiver = receiver;
        edge.argTargets = argumentTargets(call);
        edge.argRefLike = argumentRefLike(call);
        edge.range = call.range();
        m_edges.push_back(std::move(edge));
        return;
    }
    if (manualConst || manualPure) {
        applyContract(target, call, receiver, hasReceiver);
        return;
    }
    if (target->bindsNativeCpp()) {
        applyNative(call, receiver, hasReceiver);
        return;
    }
    markUnknown();
}

void BodyEffects::applyContract(const FuncDecl* target, const CallExpr& call, Target receiver, bool hasReceiver) {
    const auto constId = m_pass.lookup(attr::FuncConst);
    const bool isConst = constId.has_value() && target != nullptr && groupHasManual(*target, *constId);
    const MapperRange range = call.range();
    if (hasReceiver) {
        record(receiver, Access{true, false}, range);
    }
    if (!isConst) {
        // Ручной func_pure может читать глобальные переменные своего модуля, в т.ч. через
        // ссылочные аргументы. Ручной func_const по контракту НЕ читает через ссылки — иначе
        // вызов такого callee давал бы ложное противоречие у const-вызывающего.
        const std::vector<bool> refLike = argumentRefLike(call);
        for (std::size_t i = 0; i < refLike.size(); ++i) {
            if (refLike[i]) {
                record(Target::RefArg, Access{true, false}, range);
            }
        }
        m_summary.readsGlobals = true;
        keepEarliest(m_summary.firstReadGlobal, range);
    }
}

void BodyEffects::applyNative(const CallExpr& call, Target receiver, bool hasReceiver) {
    const MapperRange range = call.range();
    m_summary.unknownEffects = true; // native-реализация непрозрачна (авто-вывод блокируется)
    // Тело native неанализируемо: запись через приёмник/ссылочные аргументы НЕ доказана, поэтому
    // фиксируем только чтение — иначе ручной func_const/func_pure получал бы ложное противоречие.
    if (hasReceiver) {
        record(receiver, Access{true, false}, range);
    }
    // Тело native неанализируемо: чтение через ссылочный аргумент НЕ доказано (unknownEffects
    // блокирует авто-вывод), поэтому ручной func_const не получает ложного противоречия.
}

void BodyEffects::walkArguments(const CallExpr& call) {
    for (const AstNodeBase* arg : argumentValues(call)) {
        if (arg != nullptr) {
            walkNode(*arg);
        }
    }
}

std::vector<const AstNodeBase*> BodyEffects::argumentValues(const CallExpr& call) const {
    std::vector<const AstNodeBase*> out;
    if (call.callResolution.hasBoundArguments()) {
        const std::span<const BoundArgument> boundArguments = call.callResolution.boundArguments();
        out.reserve(boundArguments.size());
        for (const BoundArgument& arg : boundArguments) {
            out.push_back(arg.value);
        }
        return out;
    }
    if (!call.m_args.has_value()) {
        return out;
    }
    for (const AstNodePtr& arg : *call.m_args) {
        if (!arg) {
            continue;
        }
        if (arg->is<CallArgument>()) {
            out.push_back(static_cast<const CallArgument&>(*arg).m_value.get());
        } else {
            out.push_back(arg.get());
        }
    }
    return out;
}

std::vector<Target> BodyEffects::argumentTargets(const CallExpr& call) const {
    std::vector<Target> out;
    for (const AstNodeBase* arg : argumentValues(call)) {
        Target target = targetOf(arg);
        out.push_back(target == Target::None ? Target::Local : target);
    }
    return out;
}

std::vector<bool> BodyEffects::argumentRefLike(const CallExpr& call) const {
    std::vector<bool> out;
    const auto* fd = call.selection.effectiveSignature != INVALID_TYPE_ID
                         ? m_pass.m_reg.store().getTypeDataAs<FunctionTypeData>(call.selection.effectiveSignature)
                         : nullptr;
    if (fd == nullptr) {
        return out;
    }
    for (const TypeId param : fd->paramTypes) {
        out.push_back(isRefLikeType(m_pass.m_reg.store(), param));
    }
    return out;
}
/// Потокобезопасность ОДНОЙ функции/метода: обращения к глобальному состоянию/ссылкам должны
/// иметь `@[thread_safe@]`/`@[const@]`/синхронизирующую policy, все callee — быть thread-safe.
/// direct-признак и рёбра вызовов; неподвижная точка — в FunctionAttrsPass.
class ThreadWalker {
  public:
    ThreadWalker(FunctionAttrsPass& pass, const FuncDecl& fn, const FunctionShape& shape)
    : m_pass(pass)
    , m_actx(pass.m_actx)
    , m_fn(fn)
    , m_shape(shape) {}

    void analyze();
    [[nodiscard]] bool directUnsafe() const noexcept { return m_directUnsafe; }
    [[nodiscard]] const ThreadIssue& issue() const noexcept { return m_issue; }

  private:
    FunctionAttrsPass& m_pass;
    AnalysisContext& m_actx;
    const FuncDecl& m_fn;
    const FunctionShape& m_shape;
    bool m_directUnsafe = false;
    ThreadIssue m_issue;

    void walkNode(const AstNodeBase& node);
    void checkAccess(const AstNodeBase* decl, const AstNodeBase* typeNode, TypeId type, bool receiver, std::string_view name, MapperRange range);
    void markUnsafeAccess(std::string_view name, MapperRange range);
    void markUnsafeCall(std::string_view name, MapperRange range);
    void checkCallee(const FuncDecl* target, std::string_view name, MapperRange range);
    void handleBinary(const Binary& bin);
    void handleFreeCall(const CallExpr& call);
    void handleMethodCall(const Binary& memberAccess);
    void walkArguments(const CallExpr& call);
};

void ThreadWalker::analyze() {
    if (m_fn.body() != nullptr) {
        for (const AstNodePtr& stmt : *m_fn.body()) {
            if (stmt) {
                walkNode(*stmt);
            }
        }
    }
}

void ThreadWalker::markUnsafeAccess(std::string_view name, MapperRange range) {
    if (!m_issue.present || rangeBefore(range, m_issue.range)) {
        m_issue = ThreadIssue{range, false, std::string(name), true};
    }
    m_directUnsafe = true;
}

void ThreadWalker::markUnsafeCall(std::string_view name, MapperRange range) {
    if (!m_issue.present || rangeBefore(range, m_issue.range)) {
        m_issue = ThreadIssue{range, true, std::string(name), true};
    }
    m_directUnsafe = true;
}

void ThreadWalker::checkAccess(const AstNodeBase* decl, const AstNodeBase* typeNode, TypeId type, bool receiver, std::string_view name, MapperRange range) {
    if (receiver) {
        if (m_pass.ownerTypeOf(m_fn) == INVALID_TYPE_ID || !typeIsThreadSafe(m_actx, m_pass.ownerTypeOf(m_fn))) {
            markUnsafeAccess(name, range);
        }
        return;
    }
    if (!m_pass.declThreadSafe(decl, typeNode, type)) {
        markUnsafeAccess(name, range);
    }
}

void ThreadWalker::walkArguments(const CallExpr& call) {
    if (!call.m_args.has_value()) {
        return;
    }
    for (const AstNodePtr& arg : *call.m_args) {
        if (!arg) {
            continue;
        }
        if (arg->is<CallArgument>()) {
            if (const auto* value = static_cast<const CallArgument&>(*arg).m_value.get(); value != nullptr) {
                walkNode(*value);
            }
        } else {
            walkNode(*arg);
        }
    }
}

void ThreadWalker::checkCallee(const FuncDecl* target, std::string_view name, MapperRange range) {
    if (target == nullptr) {
        markUnsafeCall(name, range);
        return;
    }
    if (m_pass.groupHasManualThread(*target)) {
        return; // явный контракт @[thread@] (ручной или доверенный импорт)
    }
    const DeclId key = m_pass.keyOf(*target);
    const auto it = m_pass.m_records.find(key);
    if (it != m_pass.m_records.end() && it->second.node.decl != nullptr && it->second.node.decl->hasBody() &&
        m_pass.autoThreadEligible(*it->second.node.decl)) {
        return; // ребро уже записано сбором эффектов тела; сходимость — по общему графу
    }
    // Нет тела и нет контракта ИЛИ callee не может нести @[thread@] (шаблон/virtual/override/
    // корутина/main): доказательство безопасности тела не является публичным контрактом.
    markUnsafeCall(name, range);
}

void ThreadWalker::walkNode(const AstNodeBase& node) {
    if (node.is<FuncDecl>()) {
        return;
    }
    if (node.kind() == ParserToken::Kind::ReturnStmt) {
        if (const auto* jump = asNode<JumpStmt>(node); jump != nullptr && jump->m_value && !isNoneMarker(jump->m_value.get())) {
            walkNode(*jump->m_value);
        }
        return;
    }
    if (node.kind() == ParserToken::Kind::ThrowStmt) {
        if (const auto* jump = asNode<JumpStmt>(node); jump != nullptr && jump->m_value && !isNoneMarker(jump->m_value.get())) {
            walkNode(*jump->m_value);
        }
        return;
    }
    if (const auto* var = asNode<VarDecl>(node); var != nullptr) {
        if (var->m_initializer) {
            walkNode(*var->m_initializer);
        }
        return;
    }
    if (node.is<SelfExpr>()) {
        checkAccess(&node, nullptr, INVALID_TYPE_ID, true, "$0", node.range());
        return;
    }
    if (const auto* arg = asNode<CallArgument>(node); arg != nullptr) {
        if (arg->m_value) {
            walkNode(*arg->m_value);
        }
        return;
    }
    if (const auto* elem = asNode<ElementMember>(node); elem != nullptr) {
        if (elem->m_value) {
            walkNode(*elem->m_value);
        }
        return;
    }
    if (const auto* destr = asNode<DestructureDecl>(node); destr != nullptr) {
        if (destr->m_isAssign) {
            for (const auto& target : destr->m_targets) {
                if (target.name) {
                    walkNode(*target.name);
                }
            }
        }
        if (destr->m_source) {
            walkNode(*destr->m_source);
        }
        return;
    }
    if (const auto* bin = asNode<Binary>(node); bin != nullptr) {
        handleBinary(*bin);
        return;
    }
    if (const auto* call = asNode<CallExpr>(node); call != nullptr) {
        handleFreeCall(*call);
        return;
    }
    if (const auto* ident = asNode<IdentName>(node); ident != nullptr) {
        if (ident->isTypeName()) {
            return;
        }
        if (const auto nodeIt = m_shape.captureNode.find(ident->text()); nodeIt != m_shape.captureNode.end()) {
            const Capture* capNode = nodeIt->second;
            const TypeId capType = capNode != nullptr ? capNode->resultType.getTypeId() : INVALID_TYPE_ID;
            if ((capNode != nullptr && capNode->isReferenceCapture()) || isRefLikeType(m_pass.m_reg.store(), capType)) {
                checkAccess(nullptr, nullptr, capType, false, ident->text(), ident->range());
            }
            return; // захват-копия значения локальна
        }
        const auto* decl = ident->resolvedDecl;
        if (decl == nullptr) {
            markUnsafeAccess(ident->text(), ident->range());
            return;
        }
        if (decl->is<FuncDecl>()) {
            return; // ссылка на функцию, не обращение к данным
        }
        if (decl->is<Parameter>()) {
            const auto& arg = *decl->as<Parameter>();
            if (const auto slotIt = m_shape.paramSlot.find(&arg); slotIt != m_shape.paramSlot.end()) {
                const bool refLike = slotIt->second < m_shape.paramRefLike.size() && m_shape.paramRefLike[slotIt->second];
                TypeId type = arg.resultType.getTypeId();
                if (type == INVALID_TYPE_ID) {
                    if (const auto it = m_pass.m_declInfo.find(&arg); it != m_pass.m_declInfo.end()) {
                        type = it->second.type;
                    }
                }
                if (refLike) {
                    checkAccess(&arg, arg.m_type.get(), type, false, arg.text(), ident->range());
                }
                return;
            }
            return;
        }
        if (decl->is<Capture>()) {
            const auto& arg = *decl->as<Capture>();
            // захват лямбды: копия; ссылочная копия ведёт к внешним данным
            if (arg.isReferenceCapture() || isRefLikeType(m_pass.m_reg.store(), arg.resultType.getTypeId())) {
                checkAccess(&arg, nullptr, arg.resultType.getTypeId(), false, arg.text(), ident->range());
            }
            return;
        }
        if (decl->is<VarDecl>()) {
            const auto& var = *decl->as<VarDecl>();
            TypeId type = INVALID_TYPE_ID;
            if (const auto it = m_pass.m_declInfo.find(decl); it != m_pass.m_declInfo.end()) {
                type = it->second.type;
            }
            if (m_pass.m_structure.fieldDecls.contains(decl)) {
                // поле: доступ через приёмник; владелец помечен @[thread_safe@] => безопасно
                if (typeIsThreadSafe(m_actx, m_pass.ownerTypeOf(m_fn))) {
                    return;
                }
                checkAccess(decl, var.m_type.get(), type, false, ident->text(), ident->range());
                return;
            }
            if (const auto it = m_pass.m_declInfo.find(decl);
                it != m_pass.m_declInfo.end() && it->second.storage == Storage::Local && !isRefLikeType(m_pass.m_reg.store(), type)) {
                return; // локальное значение
            }
            checkAccess(decl, var.m_type.get(), type, false, ident->text(), ident->range());
            return;
        }
        markUnsafeAccess(ident->text(), ident->range());
        return;
    }
    if (const auto* take = asNode<RefTakeExpr>(node); take != nullptr) {
        for (const auto& child : take->children()) {
            if (child) {
                walkNode(*child);
            }
        }
        return;
    }
    if (const auto* make = asNode<RefMakeExpr>(node); make != nullptr) {
        for (const auto& child : make->children()) {
            if (child) {
                walkNode(*child);
            }
        }
        return;
    }
    for (const auto& child : node.children()) {
        if (child) {
            walkNode(*child);
        }
    }
}

void ThreadWalker::handleFreeCall(const CallExpr& call) {
    walkArguments(call);
    bool isTypeCtor = false;
    const FuncDecl* target = freeCallTarget(call, isTypeCtor);
    if (isTypeCtor) {
        const TypeId built = m_actx.facts().exprType(call);
        if (built == INVALID_TYPE_ID) {
            markUnsafeAccess(call.m_callee ? requiredText(*call.m_callee) : std::string_view("constructor"), call.range());
            return;
        }
        const TypeStore& store = m_pass.m_reg.store();
        const TypeId canonical = store.desugaredTypeId(built);
        const Group group = m_pass.m_reg.groupOf(canonical);
        if (group != Group::kStructs && group != Group::kClassDefs && group != Group::kNativeClass && !store.isNativeTemplateType(canonical)) {
            return; // не-объектный тип: литерал/скаляр общего состояния не трогает
        }
        const std::string_view typeName = store.nameOf(canonical);
        const FuncDecl* ctor = nullptr;
        if (const auto ctorsIt = m_pass.m_structure.ctors.find(canonical); ctorsIt != m_pass.m_structure.ctors.end()) {
            // Детерминированный выбор по сигнатуре вызова; первый кандидат — только fallback
            // внутри ОДНОГО объявленного набора (порядок объявления, не unordered-обхода).
            for (const FuncDecl* candidate : ctorsIt->second) {
                if (candidate == nullptr) {
                    continue;
                }
                if (call.selection.effectiveSignature != INVALID_TYPE_ID && m_actx.types().buildFuncType(*candidate) == call.selection.effectiveSignature) {
                    ctor = candidate;
                    break;
                }
            }
            if (ctor == nullptr && !ctorsIt->second.empty()) {
                ctor = ctorsIt->second.front();
            }
        }
        if (ctor != nullptr) {
            checkCallee(ctor, typeName, call.range());
            m_pass.addThreadOnlyEdge(m_fn, *ctor, call.range());
            if (group != Group::kStructs && group != Group::kClassDefs) {
                return; // native-класс: контракт ctor проверен
            }
        } else if (group == Group::kNativeClass || store.isNativeTemplateType(canonical)) {
            markUnsafeCall(typeName, call.range()); // native-конструктор без контракта
            return;
        }
        bool constructionSafe = m_pass.m_structure.analyzedTypes.contains(canonical) && store.isCompleteType(canonical) &&
                                !m_pass.m_structure.typesWithUserBases.contains(canonical);
        if (const auto fieldsIt = m_pass.m_structure.typeFields.find(canonical); fieldsIt != m_pass.m_structure.typeFields.end()) {
            for (const VarDecl* field : fieldsIt->second) {
                if (field != nullptr && field->m_initializer != nullptr && !isLiteralValue(*field->m_initializer)) {
                    constructionSafe = false;
                    break;
                }
            }
        }
        if (!constructionSafe) {
            markUnsafeCall(typeName, call.range()); // поля/базовый ctor не доказаны потокобезопасными
        }
        return;
    }
    if (target == nullptr) {
        markUnsafeCall("call", call.range());
        return;
    }
    checkCallee(target, requiredText(*call.m_callee), call.range());
}

void ThreadWalker::handleMethodCall(const Binary& memberAccess) {
    const auto* call = asNode<CallExpr>(memberAccess.m_right.get());
    if (call == nullptr || call->m_callee == nullptr || call->m_callee->kind() != ParserToken::Kind::Ident) {
        markUnsafeCall("method", memberAccess.range());
        return;
    }
    if (memberAccess.m_left) {
        walkNode(*memberAccess.m_left);
    }
    walkArguments(*call);
    const TypeId objectType = memberAccess.m_left ? m_actx.facts().exprType(*memberAccess.m_left) : INVALID_TYPE_ID;
    const std::string_view name = requiredText(*call->m_callee);
    const ResolvedCall resolution = resolveMethodCall(m_pass.m_reg, m_pass.m_records, memberAccess, objectType);
    if (resolution.virtualDispatch) {
        markUnsafeCall(name, call->range()); // динамическая реализация не доказана (в т.ч. native virtual)
        return;
    }
    if (resolution.native) {
        if (resolution.target != nullptr && m_pass.groupHasManualThread(*resolution.target)) {
            return;
        }
        markUnsafeCall(name, call->range());
        return;
    }
    if (resolution.unresolved || resolution.target == nullptr) {
        markUnsafeCall(name, call->range());
        return;
    }
    checkCallee(resolution.target, name, call->range());
}

void ThreadWalker::handleBinary(const Binary& bin) {
    const ParserToken::Kind kind = bin.kind();
    if (kind == ParserToken::Kind::MemberAccess) {
        if (bin.m_right && bin.m_right->is<CallExpr>()) {
            handleMethodCall(bin);
            return;
        }
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        return;
    }
    if (kind == ParserToken::Kind::ArrayAccess) {
        if (bin.m_left) {
            walkNode(*bin.m_left);
        }
        if (bin.m_right) {
            walkNode(*bin.m_right);
        }
        return;
    }
    if (isTypeCheckOp(bin.m_op) || bin.m_op == BinaryOp::TypeCreate || bin.m_op == BinaryOp::TypeAlias) {
        if (bin.m_left && !isTypeCheckOp(bin.m_op)) {
            walkNode(*bin.m_left);
        }
        return;
    }
    const TypeId leftType = bin.m_left ? m_actx.facts().exprType(*bin.m_left) : INVALID_TYPE_ID;
    const TypeId rightType = bin.m_right ? m_actx.facts().exprType(*bin.m_right) : INVALID_TYPE_ID;
    if ((leftType != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(leftType)) ||
        (rightType != INVALID_TYPE_ID && m_pass.m_reg.store().isRecordType(rightType))) {
        markUnsafeCall("operator", bin.range()); // user-defined оператор может трогать глобальное состояние
    }
    if (bin.m_left) {
        walkNode(*bin.m_left);
    }
    if (bin.m_right) {
        walkNode(*bin.m_right);
    }
}

DeclId FunctionAttrsPass::keyOf(const FuncDecl& f) const {
    const DeclId id = m_symbols.canonicalDeclOf(f.declId());
    EXPECT(id.isValid() && "function attributes require a DeclId on every function declaration");
    return id;
}

void FunctionAttrsPass::addThreadOnlyEdge(const FuncDecl& caller, const FuncDecl& callee, MapperRange range) {
    Edge edge;
    edge.callee = keyOf(callee);
    edge.range = range;
    edge.purityOpaque = true;
    m_records[keyOf(caller)].edges.push_back(std::move(edge));
}

bool FunctionAttrsPass::isMethod(const FuncDecl& f) const {
    const auto it = m_records.find(keyOf(f));
    return it != m_records.end() && !it->second.owner.name.empty();
}

std::string_view FunctionAttrsPass::ownerNameOf(const FuncDecl& f) const {
    const auto it = m_records.find(keyOf(f));
    return it != m_records.end() ? std::string_view(it->second.owner.name) : std::string_view{};
}

TypeId FunctionAttrsPass::ownerTypeOf(const FuncDecl& f) const {
    const auto it = m_records.find(keyOf(f));
    return it != m_records.end() ? it->second.owner.type : INVALID_TYPE_ID;
}

bool FunctionAttrsPass::isCtorOrDtor(const FuncDecl& fn) const {
    const std::string_view owner = ownerNameOf(fn);
    if (owner.empty()) {
        return false;
    }
    const std::string_view name = fn.text();
    return name == owner || (name.size() == owner.size() + 1 && name.front() == '~' && name.substr(1) == owner);
}

bool FunctionAttrsPass::isAutoPrimitive(TypeId type) const {
    if (type == INVALID_TYPE_ID) {
        return false;
    }
    const Group group = m_reg.groupOf(type);
    // Machine-скаляры: копирование/сравнение не бросает и не имеет эффектов. Классификация —
    // единый владелец `types/group.hpp` (не дублируем перечисление групп).
    return isArithmeticOrLogicalGroup(group) || group == Group::kBFloat;
}

TypeId FunctionAttrsPass::annotationType(const AstNodePtr& node) const {
    if (node == nullptr) {
        return INVALID_TYPE_ID;
    }
    if (const auto* ident = asNode<IdentName>(*node); ident != nullptr && ident->resolvedTypeId.isValid()) {
        return ident->resolvedTypeId;
    }
    return m_actx.facts().exprType(*node);
}

bool FunctionAttrsPass::hasManual(const AstNodeAttr& node, AttrId id) const {
    const AttrId wanted = id & detail::kAttrIndexMask;
    for (const AttrId stored : node.attrs()) {
        if ((stored & detail::kAttrIndexMask) == wanted && attrIsManual(stored)) {
            return true;
        }
    }
    return false;
}

std::optional<AttrId> FunctionAttrsPass::lookup(const std::string_view name) const {
    return m_attrs.lookup(name);
}

/// Снять авто-атрибуты эффектов со всех функций: повторный прогон (LSP) не должен сохранять
/// устаревший вывод. Ручные атрибуты не затрагиваются (код пользователя).
void FunctionAttrsPass::clearAutoEffectAttrs(const std::vector<AstNodePtr>& roots) {
    const auto constId = lookup(attr::FuncConst);
    const auto pureId = lookup(attr::FuncPure);
    const auto noexceptId = lookup(attr::NoExcept);
    const auto noReturnId = lookup(attr::NoReturn);
    const auto willReturnId = lookup(attr::WillReturn);
    const auto threadId = lookup(attr::Thread);
    if (!constId && !pureId && !noexceptId && !noReturnId && !willReturnId && !threadId) {
        return;
    }
    walkOwnedRoots(roots, [&](const AstNodeBase& node) {
        if (!node.is<FuncDecl>()) {
            return;
        }
        auto* fn = const_cast<FuncDecl*>(static_cast<const FuncDecl*>(&node));
        if (constId) {
            fn->removeAutoAttr(*constId);
        }
        if (pureId) {
            fn->removeAutoAttr(*pureId);
        }
        if (noexceptId) {
            fn->removeAutoAttr(*noexceptId);
        }
        if (noReturnId) {
            fn->removeAutoAttr(*noReturnId);
        }
        if (willReturnId) {
            fn->removeAutoAttr(*willReturnId);
        }
        if (threadId) {
            fn->removeAutoAttr(*threadId);
        }
    });
}

void FunctionAttrsPass::collectDeclInfo() {
    const ScopeStack& scopes = m_symbols.scopes();
    for (std::size_t i = 0; i < scopes.size(); ++i) {
        const Scope& scope = scopes.node(i);
        for (const auto& entry : scope.symbols) {
            const Symbol& sym = entry.second;
            if (sym.decl == nullptr || (!sym.decl->is<VarDecl>() && !sym.decl->is<Parameter>() && !sym.decl->is<TemplateParam>() && !sym.decl->is<Capture>())) {
                continue;
            }
            const DeclInfo info{sym.type.getTypeId(), sym.storage};
            auto [it, inserted] = m_declInfo.emplace(sym.decl, info);
            if (!inserted) {
                if (it->second.type == INVALID_TYPE_ID && info.type != INVALID_TYPE_ID) {
                    it->second.type = info.type;
                }
                if (info.storage == Storage::Local) {
                    it->second.storage = Storage::Local;
                }
            }
        }
    }
}

void FunctionAttrsPass::collectStructure(const std::vector<AstNodePtr>& roots) {
    const auto collectMembers = [this](const std::vector<AstNodePtr>& members, std::string_view owner, TypeId ownerType) {
        for (const AstNodePtr& member : members) {
            if (!member) {
                continue;
            }
            if (member->is<VarDecl>()) {
                const auto& field = static_cast<const VarDecl&>(*member);
                // Статический член имеет квалифицированное имя (`Cls::x`) и остаётся глобальным
                // состоянием; экземплярное поле — доступ через приёмник (`$0`).
                if (!utils::isQualifiedName(field.text())) {
                    m_structure.fieldDecls.insert(member.get());
                    if (ownerType != INVALID_TYPE_ID) {
                        m_structure.typeFields[ownerType].push_back(&field);
                    }
                }
                continue;
            }
            if (member->is<FuncDecl>()) {
                const auto& fn = static_cast<const FuncDecl&>(*member);
                m_records[keyOf(fn)].owner = MethodOwner{std::string(owner), ownerType};
                if (ownerType != INVALID_TYPE_ID && fn.text() == owner) {
                    m_structure.ctors[ownerType].push_back(&fn); // конструктор: имя метода == имени класса
                }
            }
        }
    };
    const auto markUserBases = [this](TypeId ownerType, const std::vector<TypeBase>& bases, bool hasNativeBase) {
        const TypeId abstractStruct = m_reg.getType(type_category::Struct);
        const TypeId abstractClass = m_reg.getType(type_category::Class);
        bool user = hasNativeBase;
        for (const TypeBase& base : bases) {
            const auto* baseIdent = base.type ? asNode<IdentName>(*base.type) : nullptr;
            const TypeId baseType = baseIdent != nullptr ? baseIdent->resolvedTypeId : INVALID_TYPE_ID;
            if (baseType == abstractStruct || baseType == abstractClass) {
                continue; // абстрактная база `:Struct`/`:Class`: пользовательского конструктора нет
            }
            user = true; // пользовательская/неразрешённая база: её конструктор не анализируется
        }
        if (user && ownerType != INVALID_TYPE_ID) {
            m_structure.typesWithUserBases.insert(ownerType);
        }
    };
    walkOwnedRoots(roots, [&](const AstNodeBase& node) {
        if (node.is<RecordDecl>()) {
            const auto& rec = static_cast<const RecordDecl&>(node);
            markUserBases(rec.resolvedTypeId, rec.m_baseTypes, false);
            if (rec.body() != nullptr) {
                if (rec.resolvedTypeId != INVALID_TYPE_ID) {
                    m_structure.analyzedTypes.insert(rec.resolvedTypeId);
                }
                collectMembers(*rec.body(), rec.text(), rec.resolvedTypeId);
            }
        } else if (node.is<ClassDecl>()) {
            const auto& cls = static_cast<const ClassDecl&>(node);
            markUserBases(cls.resolvedTypeId, cls.m_baseTypes, !cls.m_nativeBaseCppNames.empty());
            if (cls.resolvedTypeId != INVALID_TYPE_ID) {
                m_structure.analyzedTypes.insert(cls.resolvedTypeId);
            }
            collectMembers(cls.m_body, cls.text(), cls.resolvedTypeId);
        }
    });
    walkOwnedRoots(roots, [&](const AstNodeBase& node) {
        if (node.is<FuncDecl>()) {
            collectFunction(static_cast<const FuncDecl&>(node));
        }
    });
    for (auto& [key, record] : m_records) {
        (void)key;
        if (record.node.decl != nullptr && record.node.decl->hasBody()) {
            collectBodyEffects(*record.node.decl);
        }
    }
}

void FunctionAttrsPass::collectFunction(const FuncDecl& fn) {
    const DeclId key = keyOf(fn);
    FunctionNode& node = m_records[key].node;
    node.aliases.push_back(&fn);
    if (node.decl == nullptr || (!node.decl->hasBody() && fn.hasBody())) {
        node.decl = &fn;
    }
}

void FunctionAttrsPass::collectBodyEffects(const FuncDecl& fn) {
    FunctionRecord& record = m_records[keyOf(fn)];
    record.shape = shapeOf(fn, m_reg.store(), m_declInfo, m_attrs);
    BodyEffects effects(*this, fn, record.shape, record.summary, record.edges);
    effects.collect();
    record.bodyScalarOnly = bodyIsScalarOnly(fn);
    if (const std::vector<AstNodePtr>* body = fn.body()) {
        record.returns = analyzeReturns(*body);
    }
}

void FunctionAttrsPass::run(const std::vector<AstNodePtr>& roots) {
    m_roots = &roots;
    walkOwnedRoots(roots, [&](const AstNodeBase& node) {
        const auto* fn = asNode<FuncDecl>(node);
        if (fn != nullptr && fn->isLambda() && fn->m_captures) {
            for (const auto& cap : *fn->m_captures) {
                if (cap) {
                    m_captureNodes.insert(cap.get());
                }
            }
        }
    });
    clearAutoEffectAttrs(roots);
    collectDeclInfo();
    collectStructure(roots);
    runThreadWalkers();
    buildCallGraph();
    // SCC считается ОДИН раз и обслуживает обе решётки (чистота и потокобезопасность).
    const std::vector<std::vector<std::size_t>>& components = m_graph.components();
    solve(components);
    analyzeThreadSafety(components);
    reportAndInfer();
}

void FunctionAttrsPass::buildCallGraph() {
    // Единый граф вызовов: узлы — канонические объявления, рёбра — вызовы (включая ctor,
    // помеченные `purityOpaque`). Порядок узлов — порядок `m_records` (std::map).
    std::map<DeclId, std::size_t> indexOf;
    m_graph.nodes.reserve(m_records.size());
    for (const auto& [key, record] : m_records) {
        indexOf.emplace(key, m_graph.nodes.size());
        m_graph.nodes.push_back(record.node.decl);
    }
    m_graph.adj.assign(m_graph.nodes.size(), {});
    std::size_t node = 0;
    for (const auto& [key, record] : m_records) {
        (void)key;
        for (const Edge& edge : record.edges) {
            if (const auto it = indexOf.find(edge.callee); it != indexOf.end()) {
                m_graph.adj[node].push_back(it->second);
            }
        }
        ++node;
    }
}

void FunctionAttrsPass::solve(const std::vector<std::vector<std::size_t>>& components) {
    // Распространение эффектов по общему порядку SCC (`components`: callee раньше caller);
    // внутри SCC — итерация до сходимости. Эвристический guard «до сходимости» не нужен.
    for (const std::vector<std::size_t>& component : components) {
        bool changed = true;
        while (changed) {
            changed = false;
            for (const std::size_t idx : component) {
                const FuncDecl* decl = m_graph.nodes[idx];
                EXPECT(decl != nullptr && "call-graph node must be a canonical function declaration");
                FunctionRecord& record = m_records.at(keyOf(*decl));
                Summary& summary = record.summary;
                for (const Edge& edge : record.edges) {
                    if (edge.purityOpaque) {
                        continue; // ctor: тело не контракт чистоты (учтён как unknown)
                    }
                    const auto calleeIt = m_records.find(edge.callee);
                    if (calleeIt == m_records.end()) {
                        recordEffect(summary, Target::Unknown, Access{false, false}, edge.range, &changed);
                        continue;
                    }
                    const Summary& callee = calleeIt->second.summary;
                    recordEffect(summary, Target::Global, Access{callee.readsGlobals, callee.writesGlobals}, edge.range, &changed);
                    if (callee.unknownEffects) {
                        recordEffect(summary, Target::Unknown, Access{false, false}, edge.range, &changed);
                    }
                    if (callee.block.has_value() && (!summary.block.has_value() || rangeBefore(edge.range, summary.block->range))) {
                        summary.block = BlockSite{callee.block->kind, edge.range};
                        changed = true;
                    }
                    // Приёмник callee — эффекты его приёмника; ссылочные аргументы — эффекты его ref-параметров.
                    // Local-приёмник/не-ref аргументы эффектов не переносят.
                    recordEffect(summary, edge.receiver, Access{callee.readsReceiver, callee.writesReceiver}, edge.range, &changed);
                    for (std::size_t i = 0; i < edge.argTargets.size(); ++i) {
                        const bool refLike = i < edge.argRefLike.size() && edge.argRefLike[i];
                        if (!refLike) {
                            continue;
                        }
                        // Передача reference-like значения (в т.ч. bare-идентификатора) даёт callee
                        // доступ к pointed-to data: для Local это RefArg, Global остаётся Global,
                        // Receiver — данные приёмника.
                        Target argData = edge.argTargets[i];
                        if (argData == Target::Local) {
                            argData = Target::RefArg;
                        }
                        recordEffect(summary, argData, Access{callee.readsRefArg, callee.writesRefArg}, edge.range, &changed);
                    }
                }
            }
        }
    }
}

bool FunctionAttrsPass::autoThreadEligible(const FuncDecl& fn) const {
    if (fn.aliasKind() != AliasKind::None || !fn.hasBody()) {
        return false;
    }
    if (groupHasManualThread(fn)) {
        return false; // явный контракт уже стоит
    }
    if (isCtorOrDtor(fn)) {
        return false; // конструктор/деструктор: авто-контракт не публикуется
    }
    const std::string_view name = fn.text();
    if (name == "main" || name == "@main" || name.ends_with(moduleEntrySuffix())) {
        return false;
    }
    if (fn.m_templateParams.has_value()) {
        return false; // доказательство обобщённого тела не является контрактом инстанцирования
    }
    if (semantic::methodDeclaresVirtual(m_attrs, fn) || fn.has_attr(m_attrs, attr::Coroutine)) {
        return false; // динамическая диспетчеризация/корутина: авто-контракт не гарантируется
    }
    return true;
}

bool FunctionAttrsPass::groupHasManualThread(const FuncDecl& fn) const {
    const auto threadId = lookup(attr::Thread);
    if (!threadId.has_value()) {
        return false;
    }
    const DeclId key = keyOf(fn);
    const auto it = m_records.find(key);
    if (it == m_records.end()) {
        return hasManual(fn, *threadId);
    }
    for (const FuncDecl* node : it->second.node.aliases) {
        if (node != nullptr && hasManual(*node, *threadId)) {
            return true;
        }
    }
    return false;
}

bool FunctionAttrsPass::declThreadSafe(const AstNodeBase* decl, const AstNodeBase* typeNode, TypeId type) const {
    if (decl != nullptr) {
        if (const auto it = m_declInfo.find(decl); it != m_declInfo.end() && it->second.storage == Storage::ThreadLocal) {
            return true;
        }
        const auto* attrNode = decl->as_attr();
        if (attrNode != nullptr && (attrNode->has_attr(m_attrs, attr::ThreadSafe) || attrNode->has_attr(m_attrs, attr::Const))) {
            return true;
        }
        if (const auto* var = asNode<VarDecl>(decl); var != nullptr && var->m_type) {
            if (hasAttrOnNodeOrType(nullptr, var->m_type.get(), m_attrs, attr::ThreadSafe) ||
                hasAttrOnNodeOrType(nullptr, var->m_type.get(), m_attrs, attr::Const)) {
                return true;
            }
        }
        if (const auto* arg = asNode<Parameter>(decl); arg != nullptr && paramHasAttr(*arg, m_attrs, attr::ThreadSafe)) {
            return true;
        }
    }
    if (typeNode != nullptr &&
        (hasAttrOnNodeOrType(nullptr, typeNode, m_attrs, attr::ThreadSafe) || hasAttrOnNodeOrType(nullptr, typeNode, m_attrs, attr::Const))) {
        return true;
    }
    if (type != INVALID_TYPE_ID) {
        if (typeIsThreadSafe(m_actx, type)) {
            return true;
        }
        const TypeStore& store = m_reg.store();
        const TypeId base = store.desugaredTypeId(type);
        if (isThreadSafeAccessPolicy(store, refAccessPolicyOf(store, type)) || isThreadSafeAccessPolicy(store, refAccessPolicyOf(store, base))) {
            return true;
        }
    }
    return false;
}

void FunctionAttrsPass::runThreadWalkers() {
    // Прямые потоковые факты и рёбра callee — в записи функции (сходимость — analyzeThreadSafety).
    for (auto& [key, record] : m_records) {
        (void)key;
        if (record.node.decl == nullptr || !record.node.decl->hasBody()) {
            continue;
        }
        ThreadWalker walker(*this, *record.node.decl, record.shape);
        walker.analyze();
        record.threadIssue = walker.issue();
        record.threadSafe = !walker.directUnsafe();
    }
}

void FunctionAttrsPass::analyzeThreadSafety(const std::vector<std::vector<std::size_t>>& components) {
    // Распространение безопасности по общему порядку SCC (`components`): callee раньше caller,
    // внутри компоненты — итерация до сходимости.
    for (const std::vector<std::size_t>& component : components) {
        bool changed = true;
        while (changed) {
            changed = false;
            for (const std::size_t idx : component) {
                const FuncDecl* decl = m_graph.nodes[idx];
                EXPECT(decl != nullptr && "call-graph node must be a canonical function declaration");
                FunctionRecord& record = m_records.at(keyOf(*decl));
                if (!record.threadSafe) {
                    continue;
                }
                for (const Edge& edge : record.edges) {
                    const auto calleeIt = m_records.find(edge.callee);
                    if (calleeIt == m_records.end() || calleeIt->second.node.decl == nullptr || calleeIt->second.threadSafe) {
                        continue;
                    }
                    if (groupHasManualThread(*calleeIt->second.node.decl)) {
                        continue; // явный контракт @[thread@] доверен (см. checkCallee)
                    }
                    record.threadSafe = false;
                    const ThreadIssue issue{edge.range, true, std::string(requiredText(*calleeIt->second.node.decl)), true};
                    if (!record.threadIssue.present || rangeBefore(edge.range, record.threadIssue.range)) {
                        record.threadIssue = issue;
                    }
                    changed = true;
                    break;
                }
            }
        }
    }

    const auto threadId = lookup(attr::Thread);
    if (threadId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr || !autoThreadEligible(*record.node.decl) || !record.threadSafe) {
                continue;
            }
            for (const FuncDecl* alias : record.node.aliases) {
                if (alias != nullptr && !alias->has_attr(*threadId)) {
                    const_cast<FuncDecl*>(alias)->addAttr(*threadId, /*manual=*/false);
                }
            }
        }
    }

    if (m_roots != nullptr) {
        struct LaunchIssue {
            MapperRange range{};
            std::string name;
        };
        std::vector<LaunchIssue> launchIssues;
        walkOwnedRoots(*m_roots, [&](const AstNodeBase& node) {
            const auto* call = asNode<CallExpr>(node);
            if (call == nullptr || call->m_callee == nullptr || call->m_callee->kind() != ParserToken::Kind::Ident) {
                return;
            }
            const auto* calleeIdent = asNode<IdentName>(call->m_callee.get());
            if (calleeIdent == nullptr || calleeIdent->resolvedDecl == nullptr || !calleeIdent->resolvedDecl->is<FuncDecl>()) {
                return;
            }
            const auto& callee = *calleeIdent->resolvedDecl->as<FuncDecl>();
            if (!callee.m_params || !call->m_args) {
                return;
            }
            bool variadic = false;
            for (const auto& pnode : *callee.m_params) {
                if (!pnode) {
                    continue;
                }
                if (isVariadicParamMarker(pnode.get())) {
                    variadic = true;
                } else if (pnode->is<Parameter>() && static_cast<const Parameter&>(*pnode).isTypePack) {
                    variadic = true;
                }
            }
            auto failure = ArgumentBindingFailure{};
            const auto bound = bindCallArguments(m_actx, *call->m_args, callableParamInfo(callee), variadic, &failure);
            if (!bound) {
                return;
            }
            std::size_t slot = 0;
            for (const auto& pnode : *callee.m_params) {
                if (!pnode || !pnode->is<Parameter>()) {
                    continue;
                }
                const auto& pd = static_cast<const Parameter&>(*pnode);
                if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                    continue;
                }
                const AstNodeBase* arg = slot < bound->args.size() ? bound->args[slot].node : nullptr;
                ++slot;
                if (arg == nullptr || !paramHasAttr(pd, m_attrs, attr::Thread)) {
                    continue;
                }
                const FuncDecl* target = threadTargetOf(arg);
                if (target == nullptr || groupHasManualThread(*target)) {
                    continue; // форма аргумента/явный контракт проверяются в точке запуска
                }
                // Вердикт читает durable-факт — контракт `@[thread@]` (ручной или авто), а не
                // временную таблицу прохода.
                if (target->has_attr(m_attrs, attr::Thread)) {
                    continue;
                }
                launchIssues.push_back(LaunchIssue{arg->range(), std::string(requiredText(*target))});
            }
        });
        std::sort(launchIssues.begin(), launchIssues.end(), [](const LaunchIssue& a, const LaunchIssue& b) {
            if (a.range.isInvalid() != b.range.isInvalid()) {
                return !a.range.isInvalid();
            }
            if (!a.range.isInvalid()) {
                const auto cmp = a.range <=> b.range;
                if (cmp != 0) {
                    return cmp < 0;
                }
            }
            return a.name < b.name;
        });
        for (const LaunchIssue& issue : launchIssues) {
            m_actx.ctx().report(issue.range, semantic::DiagId::ThreadUnsafeLaunch,
                                "thread body '{}' is not proven thread-safe (no '@[thread@]' contract); execution in a separate thread is unsafe", issue.name);
        }
    }

    struct Pending {
        MapperRange range{};
        bool call = false;
        std::string text;
    };
    std::vector<Pending> pending;
    for (const auto& [key, record] : m_records) {
        (void)key;
        if (record.node.decl == nullptr || !record.node.decl->hasBody() || !groupHasManualThread(*record.node.decl)) {
            continue;
        }
        if (record.threadSafe) {
            continue;
        }
        const ThreadIssue& issue = record.threadIssue;
        if (!issue.present) {
            continue;
        }
        const std::string fnName(requiredText(*record.node.decl));
        const std::string text =
            issue.unsafeCall
                ? std::format("thread-safe function '{}' calls '{}', which is not proven thread-safe (no '@[thread@]' contract)", fnName, issue.name)
                : std::format("thread-safe function '{}' accesses external variable '{}' without a thread-safe marker; mark it '@[thread_safe@]' or "
                              "'@[const@]', or pass it as a thread-safe reference parameter",
                              fnName, issue.name);
        pending.push_back(Pending{issue.range, issue.unsafeCall, text});
        // Ручной @[thread@] — контракт программиста (код пользователя): противоречие только
        // диагностируется, атрибут НЕ удаляется.
    }
    std::sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) {
        if (a.range.isInvalid() != b.range.isInvalid()) {
            return !a.range.isInvalid();
        }
        if (!a.range.isInvalid()) {
            const auto cmp = a.range <=> b.range;
            if (cmp != 0) {
                return cmp < 0;
            }
        }
        return a.text < b.text;
    });
    for (const Pending& diag : pending) {
        if (diag.call) {
            m_actx.ctx().report(diag.range, semantic::DiagId::ThreadUnsafeCall, "{}", diag.text);
        } else {
            m_actx.ctx().report(diag.range, semantic::DiagId::ThreadExternalAccess, "{}", diag.text);
        }
    }
}

void FunctionAttrsPass::reportAndInfer() {
    struct Pending {
        enum class Kind : std::uint8_t { Mismatch, Unverified, Applicability, MutableField, MutatingReceiverCall };
        MapperRange range{};
        Kind kind = Kind::Mismatch;
        std::string text;
        std::string text2; ///< второй аргумент диагностики (имя поля для MutableField)
    };
    std::vector<Pending> pending;
    std::vector<DeclId> contradictedManual;
    const auto constId = lookup(attr::FuncConst);
    const auto pureId = lookup(attr::FuncPure);
    const auto noexceptId = lookup(attr::NoExcept);
    const auto noReturnId = lookup(attr::NoReturn);
    const auto willReturnId = lookup(attr::WillReturn);
    // Ручной атрибут — факт на узле объявления; читается из aliases (без отдельного кэша).
    const auto recordHasManual = [this](const FunctionRecord& record, const std::optional<AttrId>& id) {
        if (!id.has_value()) {
            return false;
        }
        for (const FuncDecl* alias : record.node.aliases) {
            if (alias != nullptr && hasManual(*alias, *id)) {
                return true;
            }
        }
        return false;
    };

    // Авто-атрибуты — по представителю канонического объявления.
    for (const auto& [key, record] : m_records) {
        (void)key;
        if (record.node.decl == nullptr) {
            continue;
        }
        const Summary& summary = record.summary;
        if (summary.unknownEffects || summary.block.has_value() || !autoPurityEligible(record)) {
            continue;
        }
        if (recordHasManual(record, constId) || recordHasManual(record, pureId)) {
            continue;
        }
        // `noreturn` и `const/pure` взаимно исключают друг друга в C++ (g++ отвергает пару).
        if (recordHasManual(record, noReturnId)) {
            continue;
        }
        std::optional<AttrId> autoId;
        if (!summary.writesGlobals && !summary.writesReceiver && !summary.writesRefArg) {
            if (!summary.readsGlobals && !summary.readsReceiver && !summary.readsRefArg && constId.has_value()) {
                autoId = constId;
            } else if (pureId.has_value()) {
                autoId = pureId;
            }
        }
        if (autoId.has_value()) {
            addAutoAttrToAliases(record, *autoId);
        }
    }

    // Const-корректность (классический C++): const-метод (`^`/`@[const@]`) может писать поле
    // приёмника ТОЛЬКО если поле помечено `@[mutable@]` (C++ `mutable`), и вызывать на приёмнике —
    // только const-методы своего класса. Транзитивность обеспечена рекурсивно: вызов не-const метода
    // диагностируется (12524), а const-метод сам проверяется. Поэтому опираемся на ПРЯМЫЕ записи/вызовы.
    for (const auto& [key, record] : m_records) {
        (void)key;
        const FuncDecl* fn = record.node.decl;
        if (fn == nullptr || isCtorOrDtor(*fn)) {
            continue;
        }
        if (!fn->has_attr(m_attrs, attr::Const)) {
            continue; // не const-метод: мутация приёмника разрешена
        }
        if (record.summary.unknownEffects) {
            continue;
        }
        for (const auto& write : record.summary.writtenReceiverFields) {
            const AstNodeBase* fieldDecl = write.fieldDecl;
            const AstNodeAttr* fieldAttr = fieldDecl->as_attr();
            if (fieldAttr != nullptr && fieldAttr->has_attr(m_attrs, attr::Mutable)) {
                continue; // C++ `mutable`-поле: запись из const-метода разрешена
            }
            pending.push_back(Pending{write.writeRange, Pending::Kind::MutableField, std::string(requiredText(*fn)), std::string(requiredText(*fieldDecl))});
        }
        for (const auto& [range, calleeName] : record.summary.nonConstReceiverCalls) {
            pending.push_back(Pending{range, Pending::Kind::MutatingReceiverCall, std::string(requiredText(*fn)), calleeName});
        }
    }

    // Авто-`@[noexcept@]`: тело доказанно не бросает (тот же факт throw, что блокирует func_const/pure).
    // Требуется отсутствие блокирующего факта: `Throws`, непрозрачный virtual/generic, unknown(native).
    if (noexceptId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr) {
                continue;
            }
            const Summary& summary = record.summary;
            if (summary.unknownEffects || summary.block.has_value() || !autoNoexceptEligible(record)) {
                continue;
            }
            if (recordHasManual(record, noexceptId)) {
                continue;
            }
            addAutoAttrToAliases(record, *noexceptId);
        }
    }

    // Авто-`@[noreturn@]`: тело никогда не возвращает управление (все пути бросают/зацикливаются).
    if (noReturnId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            const FuncDecl* fn = record.node.decl;
            if (fn == nullptr || !autoContractEligible(*fn) || recordHasManual(record, noReturnId)) {
                continue;
            }
            if (record.returns.mayReturn || record.returns.mayFallThrough) {
                continue;
            }
            addAutoAttrToAliases(record, *noReturnId);
        }
    }

    // Авто-`@[willreturn@]`: все пути возвращают управление. Доказуемо консервативно: нет циклов,
    // нет непойманных бросков, нет вызовов (завершение callee не доказано), тело C++-безопасно.
    if (willReturnId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            const FuncDecl* fn = record.node.decl;
            if (fn == nullptr || !autoContractEligible(*fn) || recordHasManual(record, willReturnId)) {
                continue;
            }
            const Summary& summary = record.summary;
            const ReturnFacts& returns = record.returns;
            if (returns.mayThrowOut || returns.hasLoop || !record.edges.empty() || summary.unknownEffects || summary.block.has_value() ||
                !record.bodyScalarOnly) {
                continue;
            }
            addAutoAttrToAliases(record, *willReturnId);
        }
    }
    // `noreturn` несовместим с `func_const`/`func_pure` на одном объявлении: g++ отвергает пару
    // (`attribute 'noreturn' conflicts with attribute 'const'`). Ошибка безусловна — она охраняет
    // валидность генерируемого C++ даже при понижении `-Wfunc-attr-mismatch`.
    if (noReturnId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr || !recordHasManual(record, noReturnId)) {
                continue;
            }
            const bool manualConst = recordHasManual(record, constId);
            const bool manualPure = recordHasManual(record, pureId);
            if (!manualConst && !manualPure) {
                continue;
            }
            const std::string_view purity = manualConst ? attr::FuncConst : attr::FuncPure;
            pending.push_back(Pending{record.node.decl->range(), Pending::Kind::Applicability,
                                      std::format("attributes '@[{}@]' and '@[{}@]' are mutually exclusive: C++ rejects a const/pure function "
                                                  "that never returns",
                                                  std::string(purity), std::string(attr::NoReturn))});
        }
    }

    // Источник транзитивного эффекта: ребро с диапазоном самого раннего write указывает на callee,
    // внёсшего эффект (recompute из уже материализованных summary/edges — без второго хранилища).
    const auto transitiveSource = [this](const FunctionRecord& record, MapperRange range) -> const FuncDecl* {
        if (range.isInvalid()) {
            return nullptr;
        }
        for (const Edge& edge : record.edges) {
            if ((edge.range <=> range) != 0) {
                continue;
            }
            const auto calleeIt = m_records.find(edge.callee);
            if (calleeIt == m_records.end() || calleeIt->second.node.decl == nullptr) {
                return nullptr;
            }
            const Summary& callee = calleeIt->second.summary;
            if (callee.writesGlobals || callee.writesReceiver || callee.writesRefArg) {
                return calleeIt->second.node.decl;
            }
        }
        return nullptr;
    };
    const auto withSource = [&transitiveSource](const FunctionRecord& record, MapperRange range, std::string reason) {
        if (const FuncDecl* via = transitiveSource(record, range); via != nullptr) {
            reason += std::format(" (via call to '{}')", requiredText(*via));
        }
        return reason;
    };

    // Проверка ручных атрибутов против эффектов (известные противоречия; not-proven — не ошибка).
    for (const auto& [key, record] : m_records) {
        const bool manualConst = recordHasManual(record, constId);
        const bool manualPure = recordHasManual(record, pureId);
        if (!manualConst && !manualPure) {
            continue;
        }
        const FuncDecl* reqDecl = record.node.decl;
        if (reqDecl == nullptr) {
            continue;
        }
        const Summary& summary = record.summary;
        // func_const сильнее func_pure: при обоих заданных проверяется только const.
        const bool isConst = manualConst;
        struct Candidate {
            MapperRange range{};
            std::string reason;
        };
        std::vector<Candidate> candidates;
        if (summary.writesGlobals) {
            candidates.push_back({summary.firstWriteGlobal, withSource(record, summary.firstWriteGlobal, "it writes global state")});
        }
        if (isConst && summary.readsGlobals) {
            candidates.push_back({summary.firstReadGlobal, "it reads a global variable"});
        }
        if (summary.writesReceiver || summary.writesRefArg) {
            MapperRange writeRange = summary.firstWriteRefArg;
            if (summary.writesReceiver && (writeRange.isInvalid() || rangeBefore(summary.firstWriteReceiver, writeRange))) {
                writeRange = summary.firstWriteReceiver;
            }
            candidates.push_back({writeRange, withSource(record, writeRange, "it writes through a reference argument or the receiver ('$0')")});
        }
        if (isConst && summary.readsRefArg) {
            // C++ `const` запрещает исследовать данные, на которые указывает ссылочный аргумент:
            // clang/gcc оптимизируют такое чтение как отсутствующее (небезопасная эмиссия).
            candidates.push_back({summary.firstReadRefArg, "it reads through a reference argument (C++ const forbids examining pointed-to data)"});
        }
        if (summary.block.has_value()) {
            const char* reason = summary.block->kind == BlockKind::Throws ? "it can throw an exception (observable side effect)"
                                                                          : "it calls a virtual method whose dynamic target cannot be verified";
            candidates.push_back({summary.block->range, reason});
        }
        // Не-скалярные значения в теле: конструкция/копирование/уничтожение в C++ может бросить,
        // поэтому C++-атрибут const/pure недоказуем (тот же критерий, что блокирует авто-вывод).
        if (!record.bodyScalarOnly) {
            candidates.push_back({reqDecl->range(), "it constructs or copies a non-scalar value that can throw"});
        }
        if (candidates.empty()) {
            continue;
        }
        contradictedManual.push_back(key);
        const Candidate* first = &candidates.front();
        for (const Candidate& candidate : candidates) {
            if (rangeBefore(candidate.range, first->range)) {
                first = &candidate;
            }
        }
        MapperRange range = first->range.isInvalid() ? reqDecl->range() : first->range;
        const std::string attrName = isConst ? "func_const" : "func_pure";
        pending.push_back(
            Pending{range, Pending::Kind::Mismatch,
                    std::format("attribute '@[{}@]' on '{}' contradicts the body analysis: {}", attrName, std::string(requiredText(*reqDecl)), first->reason)});
    }

    // Ручной @[noexcept@] противоречит телу, если тело может бросить (Throws-факт наблюдаем).
    // Виртуальный/generic вызов НЕ опровергает noexcept (лишь не доказывает) — это not-proven.
    if (noexceptId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr || !recordHasManual(record, noexceptId)) {
                continue;
            }
            const FuncDecl* reqDecl = record.node.decl;
            const Summary& summary = record.summary;
            const char* reason = nullptr;
            MapperRange range{};
            if (summary.block.has_value() && summary.block->kind == BlockKind::Throws) {
                reason = "it can throw an exception (observable side effect)";
                range = summary.block->range;
            } else if (!record.bodyScalarOnly) {
                reason = "it constructs or copies a non-scalar value that can throw";
                range = reqDecl->range();
            }
            if (reason == nullptr) {
                continue;
            }
            contradictedManual.push_back(key);
            if (range.isInvalid()) {
                range = reqDecl->range();
            }
            pending.push_back(Pending{range, Pending::Kind::Mismatch,
                                      std::format("attribute '@[{}@]' on '{}' contradicts the body analysis: {}", std::string(attr::NoExcept),
                                                  std::string(requiredText(*reqDecl)), reason)});
        }
    }

    // Ручной @[noreturn@] опровергается достижимым `return`. Проваливание опровергает только при
    // ОТСУТСТВИИ вызовов: вызов non-returning callee делает хвост недостижимым (совместное завершение
    // не моделируется) — иначе ложное срабатывание.
    if (noReturnId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr || !recordHasManual(record, noReturnId)) {
                continue;
            }
            const bool returns = record.returns.mayReturn;
            const bool fallsThroughWithoutCalls = record.returns.mayFallThrough && record.edges.empty() && !record.summary.unknownEffects;
            if (!returns && !fallsThroughWithoutCalls) {
                continue;
            }
            contradictedManual.push_back(key);
            pending.push_back(Pending{record.node.decl->range(), Pending::Kind::Mismatch,
                                      std::format("attribute '@[{}@]' on '{}' contradicts the body analysis: it has a path that returns to the caller",
                                                  std::string(attr::NoReturn), std::string(requiredText(*record.node.decl)))});
        }
    }

    // Ручной @[willreturn@] опровергается телом, которое может не вернуть управление (бросок/цикл).
    if (willReturnId.has_value()) {
        for (const auto& [key, record] : m_records) {
            (void)key;
            if (record.node.decl == nullptr || !recordHasManual(record, willReturnId)) {
                continue;
            }
            const ReturnFacts& returns = record.returns;
            const Summary& summary = record.summary;
            const bool implicitThrow = summary.block.has_value() && summary.block->kind == BlockKind::Throws;
            if (!returns.mayThrowOut && !returns.hasLoop && !implicitThrow) {
                continue;
            }
            contradictedManual.push_back(key);
            pending.push_back(Pending{record.node.decl->range(), Pending::Kind::Mismatch,
                                      std::format("attribute '@[{}@]' on '{}' contradicts the body analysis: it may not return to the caller (throw or loop)",
                                                  std::string(attr::WillReturn), std::string(requiredText(*record.node.decl)))});
        }
    }

    // Ручной атрибут на непрозрачном теле (native/import) не доказуем и не опровергнут — информационно.
    const auto contradicted = [&contradictedManual](DeclId key) {
        return std::find(contradictedManual.begin(), contradictedManual.end(), key) != contradictedManual.end();
    };
    for (const auto& [key, record] : m_records) {
        const bool manualConst = recordHasManual(record, constId);
        const bool manualPure = recordHasManual(record, pureId);
        const bool manualNoexcept = noexceptId.has_value() && recordHasManual(record, noexceptId);
        if ((!manualConst && !manualPure && !manualNoexcept) || record.node.decl == nullptr || contradicted(key) || !record.summary.unknownEffects) {
            continue;
        }
        const std::string_view attrName = manualConst ? attr::FuncConst : (manualPure ? attr::FuncPure : attr::NoExcept);
        pending.push_back(Pending{
            record.node.decl->range(), Pending::Kind::Unverified,
            std::format("attribute '@[{}@]' on '{}' cannot be verified: the body calls opaque code (native/import) or contains an unsafe '{{% %}}' block",
                        std::string(attrName), std::string(requiredText(*record.node.decl)))});
    }

    // Применимость: функциональные атрибуты — только на именованной функции/методе.
    if (m_roots != nullptr) {
        const auto validateFunctionalAttr = [&](const AstNodeBase& node) {
            if (m_captureNodes.contains(&node)) {
                return; // лямбда-захват проверен в name resolution (единый владелец правила)
            }
            const std::optional<std::string_view> detected = semantic::functionalAttributeOf(m_attrs, node);
            if (!detected.has_value()) {
                return;
            }
            const std::string_view name = *detected;
            const auto* fn = asNode<FuncDecl>(node);
            if (fn != nullptr && !fn->isLambda() && fn->aliasKind() == AliasKind::None) {
                // const/pure требуют РЕЗУЛЬТАТА: C++ отвергает __attribute__((const/pure)) на
                // функции, возвращающей void (включая конструкторы/деструкторы) — иначе кодоген
                // выпускает невалидный C++.
                if (name == attr::FuncConst || name == attr::FuncPure) {
                    if (isCtorOrDtor(*fn)) {
                        pending.push_back(Pending{node.range(), Pending::Kind::Applicability,
                                                  std::format("attribute '@[{}@]' does not apply to a constructor or destructor "
                                                              "(C++ const/pure requires a return value)",
                                                              std::string(name))});
                    } else if (!fn->m_type || requiredText(*fn->m_type) == "Void" || requiredText(*fn->m_type) == "None") {
                        pending.push_back(Pending{node.range(), Pending::Kind::Applicability,
                                                  std::format("attribute '@[{}@]' requires an explicit non-void return type "
                                                              "(C++ rejects const/pure on a function returning void)",
                                                              std::string(name))});
                    }
                }
                return;
            }
            pending.push_back(Pending{node.range(), Pending::Kind::Applicability,
                                      std::format("attribute '@[{}@]' applies only to a named function or method, not to a lambda, "
                                                  "variable, parameter or type",
                                                  std::string(name))});
        };
        walkOwnedRoots(*m_roots, [&](const AstNodeBase& node) { validateFunctionalAttr(node); });
    }

    std::sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) {
        if (a.range.isInvalid() != b.range.isInvalid()) {
            return !a.range.isInvalid();
        }
        if (!a.range.isInvalid()) {
            const auto cmp = a.range <=> b.range;
            if (cmp != 0) {
                return cmp < 0;
            }
        }
        return a.text < b.text;
    });
    for (const Pending& diag : pending) {
        switch (diag.kind) {
        case Pending::Kind::Mismatch:
            m_actx.ctx().report(diag.range, semantic::DiagId::FuncAttrMismatch, "{}", diag.text);
            break;
        case Pending::Kind::Unverified:
            m_actx.ctx().report(diag.range, semantic::DiagId::FuncAttrUnverified, "{}", diag.text);
            break;
        case Pending::Kind::Applicability:
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError11, diag.range, diag.text);
            break;
        case Pending::Kind::MutableField:
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstMethodWritesNonMutableField, diag.range, diag.text, diag.text2);
            break;
        case Pending::Kind::MutatingReceiverCall:
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConstMethodMutatingCall, diag.range, diag.text2);
            break;
        }
    }

    // Противоречивый ручной атрибут НЕ удаляется: ручной атрибут — код пользователя. Компилятор
    // сообщает противоречие диагностикой (Error по умолчанию, отключаемая); последствия понижения
    // severity — ответственность программиста.
}

bool FunctionAttrsPass::bodyIsScalarOnly(const FuncDecl& fn) const {
    if (fn.body() == nullptr) {
        return true;
    }
    // Функция возвращает C-строку (`ptr<const Char>`): строковый литерал в её теле — статический
    // указатель (скаляр), а не конструкция владеющего значения.
    const bool returnsCString = fn.m_type != nullptr && refKindOfTypeSpec(fn.m_type.get(), m_attrs) == RefType::kPtr;
    std::vector<const AstNodeBase*> work;
    work.reserve(fn.body()->size());
    for (const AstNodePtr& stmt : *fn.body()) {
        if (stmt) {
            work.push_back(stmt.get());
        }
    }
    while (!work.empty()) {
        const AstNodeBase& node = *work.back();
        work.pop_back();
        if (node.is<FuncDecl>()) {
            continue; // вложенная функция/лямбда анализируется отдельно
        }
        switch (node.kind()) {
        case ParserToken::Kind::StrChar:
        case ParserToken::Kind::StrWChar:
        case ParserToken::Kind::StrChar8:
        case ParserToken::Kind::StrChar16:
        case ParserToken::Kind::StrChar32: {
            // Строковый литерал в позиции C-строки (`ptr<const Char>`): статический указатель —
            // скаляр, владеющее значение не конструируется (копия указателя не бросает).
            const auto* lit = node.is<Literal>() ? node.as<Literal>() : nullptr;
            TypeId litType = (lit != nullptr && lit->typeState.isValid()) ? lit->typeState.getTypeId() : INVALID_TYPE_ID;
            if (litType == INVALID_TYPE_ID) {
                litType = m_actx.facts().exprState(node).getTypeId();
            }
            if (litType != INVALID_TYPE_ID && typeRefOf(litType) == RefType::kPtr) {
                continue;
            }
            if (returnsCString) {
                continue;
            }
            return false; // строковый/контейнерный литерал: конструкция владеющего значения может бросить
        }
        case ParserToken::Kind::ArrayInit:
        case ParserToken::Kind::DictLiteral:
        case ParserToken::Kind::Tuple:
            return false; // строковый/контейнерный литерал: конструкция владеющего значения может бросить
        case ParserToken::Kind::TypeName:
        case ParserToken::Kind::TypeSet:
            continue; // compile-time тип, не значение
        default:
            break;
        }
        // Разыменование/взятие адреса: операнд — ссылочный хэндл (аргумент/переменная), а не копия
        // значения. Спуск в него давал ложное «не-скалярное значение» (например `*p` для `shared<Int32>`).
        // Значим только результат разыменования: если pointee не-скалярен, его копия/возврат может бросить.
        if (node.is<RefTakeExpr>() || node.is<RefMakeExpr>()) {
            if (node.is<RefTakeExpr>()) {
                const AstNodeBase* operand = nullptr;
                for (const AstNodePtr& child : node.children()) {
                    if (child) {
                        operand = child.get();
                        break;
                    }
                }
                if (operand != nullptr) {
                    const TypeId pointee = m_reg.store().getPointeeType(m_reg.store().desugaredTypeId(m_actx.facts().exprType(*operand)));
                    if (pointee != INVALID_TYPE_ID && m_reg.groupOf(pointee) != Group::kVoid && !isAutoPrimitive(pointee)) {
                        return false;
                    }
                }
            }
            continue;
        }
        const auto* identNode = asNode<IdentName>(node);
        const bool functionRef = identNode != nullptr && identNode->resolvedDecl != nullptr && identNode->resolvedDecl->is<FuncDecl>();
        // Приёмник `SelfExpr` — ссылка на текущий объект, а не копия значения (как прежний узел-приёмник).
        if (!functionRef && !node.is<Parameter>() && !node.is<Capture>() && !node.is<CallArgument>() && !node.is<ElementMember>() && !node.is<SelfExpr>()) {
            TypeId valueType = m_actx.facts().exprType(node);
            if (valueType == INVALID_TYPE_ID) {
                if (const auto* var = asNode<VarDecl>(node); var != nullptr) {
                    if (const auto it = m_declInfo.find(&node); it != m_declInfo.end()) {
                        valueType = it->second.type;
                    }
                    if (valueType == INVALID_TYPE_ID && var->m_type) {
                        valueType = annotationType(var->m_type);
                    }
                } else if (const auto* ident = asNode<IdentName>(node); ident != nullptr && !ident->isTypeName() && ident->valueType.isValid()) {
                    valueType = ident->valueType.getTypeId();
                }
            }
            if (valueType != INVALID_TYPE_ID && m_reg.groupOf(valueType) != Group::kVoid && !isAutoPrimitive(valueType)) {
                return false;
            }
        }
        for (const AstNodePtr& child : node.children()) {
            if (child) {
                work.push_back(child.get());
            }
        }
    }
    return true;
}

bool FunctionAttrsPass::autoPurityEligible(const FunctionRecord& record) const {
    const FuncDecl& fn = *record.node.decl;
    if (!autoContractEligible(fn) || !record.bodyScalarOnly) {
        return false;
    }
    if (!fn.m_type) {
        return false; // тип возврата не выписан (вывод) — C++-валидность не гарантирована
    }
    const std::string_view ret = requiredText(*fn.m_type);
    if (ret.empty() || ret == "Void" || ret == ":Void") {
        return false;
    }
    if (refKindOfTypeSpec(fn.m_type.get(), m_attrs).has_value()) {
        return false; // возврат по ссылке
    }
    if (!isAutoPrimitive(annotationType(fn.m_type))) {
        return false; // возврат пользовательского/контейнерного типа: копирование может иметь эффекты/бросать
    }
    if (fn.m_params) {
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || !pnode->is<Parameter>()) {
                continue;
            }
            const auto& pd = static_cast<const Parameter&>(*pnode);
            if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                continue;
            }
            if (refKindOfTypeSpec(pd.m_type.get(), m_attrs).has_value()) {
                return false; // ссылочный параметр: C++-атрибут требует неизменности данных между вызовами
            }
            TypeId paramType = pd.resultType.getTypeId();
            if (paramType == INVALID_TYPE_ID && pd.m_type) {
                paramType = annotationType(pd.m_type);
            }
            if (!isAutoPrimitive(paramType)) {
                return false; // значение не-скалярного типа копируется/перемещается (эффекты/исключения)
            }
        }
    }
    return true;
}

bool FunctionAttrsPass::autoContractEligible(const FuncDecl& fn) const {
    if (fn.isLambda() || fn.aliasKind() != AliasKind::None || !fn.hasBody()) {
        return false;
    }
    if (isCtorOrDtor(fn)) {
        return false;
    }
    if (fn.text() == "main" || fn.text() == "@main" || fn.text().ends_with(moduleEntrySuffix())) {
        return false;
    }
    if (semantic::methodDeclaresVirtual(m_attrs, fn) || fn.has_attr(m_attrs, attr::Coroutine)) {
        return false;
    }
    if (fn.m_templateParams.has_value()) {
        return false;
    }
    return true;
}

void FunctionAttrsPass::addAutoAttrToAliases(const FunctionRecord& record, AttrId id) const {
    for (const FuncDecl* alias : record.node.aliases) {
        if (alias != nullptr && !alias->has_attr(id)) {
            const_cast<FuncDecl*>(alias)->addAttr(id, /*manual=*/false);
        }
    }
}

bool FunctionAttrsPass::autoNoexceptEligible(const FunctionRecord& record) const {
    const FuncDecl& fn = *record.node.decl;
    if (!autoContractEligible(fn) || !record.bodyScalarOnly) {
        return false;
    }
    if (fn.m_type) {
        if (refKindOfTypeSpec(fn.m_type.get(), m_attrs).has_value()) {
            return false; // возврат по ссылке
        }
        const std::string_view ret = requiredText(*fn.m_type);
        if (!ret.empty() && ret != "Void" && ret != ":Void" && !isAutoPrimitive(annotationType(fn.m_type))) {
            return false; // не-скалярный возврат: возврат значения может бросить
        }
    }
    if (fn.m_params) {
        for (const auto& pnode : *fn.m_params) {
            if (!pnode || !pnode->is<Parameter>()) {
                continue;
            }
            const auto& pd = static_cast<const Parameter&>(*pnode);
            if (isVariadicParamMarker(&pd) || pd.isTypePack) {
                continue;
            }
            if (refKindOfTypeSpec(pd.m_type.get(), m_attrs).has_value()) {
                return false; // ссылочный параметр
            }
            TypeId paramType = pd.resultType.getTypeId();
            if (paramType == INVALID_TYPE_ID && pd.m_type) {
                paramType = annotationType(pd.m_type);
            }
            if (!isAutoPrimitive(paramType)) {
                return false; // копия не-скалярного аргумента может бросить
            }
        }
    }
    return true;
}

} // namespace

AstCallGraph inferAndValidateFunctionAttrs(AnalysisContext& actx, const std::vector<AstNodePtr>& astNodes) {
    FunctionAttrsPass pass(actx);
    pass.run(astNodes);
    return pass.graph();
}

} // namespace trust