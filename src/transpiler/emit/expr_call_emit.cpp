// ExprEmitter: Вызов функции/метода: аргументы, шаблонные аргументы, format-строки, интринсики.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "ast/value_state.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/registry/builtin_callables.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/visibility.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include "ast/value_slots.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {

/// RAII-обёртка защиты стека: печатает `(guard(), ` в конструкторе и `)` в деструкторе.
/// Форма comma-выражения живёт здесь; в ветках эмиссии ручных пар скобок нет.
class StackGuardScope {
  public:
    StackGuardScope(CppEmitContext& ectx, const std::optional<std::string>& guard)
    : m_ectx(ectx)
    , m_open(guard.has_value()) {
        if (m_open) {
            m_ectx.append("(");
            m_ectx.append(*guard);
            m_ectx.append(", ");
        }
    }
    ~StackGuardScope() {
        if (m_open) {
            m_ectx.append(")");
        }
    }
    StackGuardScope(const StackGuardScope&) = delete;
    StackGuardScope& operator=(const StackGuardScope&) = delete;

  private:
    CppEmitContext& m_ectx;
    bool m_open;
};

} // namespace

/// Вызов `callee(args)` с опциональной защитой стека: `(guard(), callee(args))`.
/// Аргументы — значения без приведений (`emitCallArgValues`).
void ExprEmitter::emitGuardedCall(const std::optional<std::string>& guard, std::string_view callee, const CallExpr& n) {
    StackGuardScope guardScope(m_ectx, guard);
    m_ectx.append(callee);
    m_ectx.append("(");
    if (ast::callSiteOf(n).argumentCasts().size() == ast::argumentCount(n)) {
        emitCastCallArgs(n, callee);
    } else {
        emitCallArgValues(n, callee);
    }
    m_ectx.append(")");
}

void ExprEmitter::emitCastCallArgs(const CallExpr& call, std::string_view defaultScope, std::size_t startSlot) {
    const std::size_t n = ast::argumentCount(call);
    // Решение о приведении принято СЕМАНТИКОЙ и записано на узле: эмиттер не пересчитывает
    // его из FunctionTypeData (иначе C++ мог бы выбрать другую перегрузку, чем анализатор).
    const std::span<const TypeId> casts = ast::callSiteOf(call).argumentCasts();
    EXPECT(casts.size() == n && "operator dispatch: semantic must materialize argument casts");
    for (size_t i = startSlot; i < n; ++i) {
        if (i > startSlot) {
            m_ectx.append(", ");
        }
        const BoundArgument* record = ast::boundArgumentAt(call, i);
        if (record != nullptr && record->isDefault()) {
            // Подставленный default уже имеет тип параметра (аксессор возвращает его) — приведение не нужно.
            emitDefaultAccessorArg(*record, call, static_cast<std::uint32_t>(i), defaultScope);
            continue;
        }
        const AstNodeBase* arg = ast::argumentValueAt(call, i);
        EXPECT(arg != nullptr && "operator () dispatch: missing argument");
        const std::size_t parameterIndex = i;
        // Цель приведения: представление позиции в ВЫБРАННОЙ сайтом единице специализации → базовое
        // представление параметра каллера (владелец факта — стадия `Optimize`, [backend.no-reanalysis]) → материализованная
        // семантикой цель неявной конверсии. Решение не пересчитывается ([fact.owner]/[fact.single-derivation]). INVALID - параметр
        // Auto/неизвестен: приводить некуда (нативная функция без аннотации).
        std::optional<TypeId> target;
        if (const representation::SpecializationUnit* unit = m_ectx.specializationUnitOf(call)) {
            if (const TypeId* representation = unit->representationOf(parameterIndex)) {
                target = *representation;
            }
        }
        if (!target.has_value()) {
            // Узел параметра каллера — по `resolvedDecl` вызова (семантика нормализует перегрузку/алиас);
            // проекция позиции — единая `ast::parameterAt`.
            const FuncDecl* callee = nullptr;
            if (call.m_callee && call.m_callee->kind() == ParserToken::Kind::Ident) {
                const AstNodeBase* decl =
                    ast::callSiteOf(call).callee().isValid() ? m_ectx.m_services.declNodes().find(ast::callSiteOf(call).callee()) : nullptr;
                if (decl != nullptr && decl->is<FuncDecl>()) {
                    callee = decl->as<FuncDecl>();
                }
            }
            if (callee != nullptr) {
                if (const Parameter* parameter = ast::parameterAt(*callee, parameterIndex)) {
                    target = m_ectx.representationOf(parameter);
                }
            }
        }
        const TypeId castTarget = target.has_value() ? *target : casts[i];
        if (castTarget == INVALID_TYPE_ID) {
            m_driver.emitExpr(arg);
        } else if (isAnyType(castTarget, m_ectx.m_services.readTypes())) {
            // Параметр `:Any`: C++-приведение к носителю НЕ выражает trust-тег значения — аргумент
            // конструируется носителем с ТОЧНЫМ тегом (единый эмиттер, см. emitValueForTarget).
            m_driver.emitValueForTarget(arg, castTarget);
        } else if (isTypeSetType(castTarget, m_ectx.m_services.readTypes())) {
            // Представление-набор (T2, `std::variant`): значение эмитится своей альтернативой
            // (единый эмиттер выбора альтернативы), а не `static_cast` к варианту.
            m_driver.emitValueForTarget(arg, castTarget);
        } else if (const std::optional<RefType> rk = typeRefOf(m_ectx.m_services.readTypes().store().desugaredTypeId(castTarget));
                   rk.has_value() && isSmartRefKind(*rk)) {
            // Ссылочная цель `shared`/`weak`/`unique`: значение→обёртка (`from_value`/`shared_wrap`) и
            // ковариантный upcast — единый эмиттер `emitValueForTarget`, а не `static_cast` обёртки.
            m_driver.emitValueForTarget(arg, castTarget);
        } else {
            emitCastOperand(arg, castTarget);
        }
    }
}

// CallExpr - только выражение: callee(args). Statement-позицию оборачивает SemicolonStmt.
void ExprEmitter::emitTemplateTypeArgList(std::span<const TypeId> args) {
    if (args.empty()) {
        return;
    }
    m_ectx.append("<");
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        auto cpp = m_driver.m_names.emitTypeName(args[i]);
        if (!cpp) {
            FAULT("unable to generate C++ type for template argument");
            return;
        }
        m_ectx.append(*cpp);
    }
    m_ectx.append(">");
}

bool ExprEmitter::emitExplicitTemplateArgList(const std::vector<TemplateArg>& args, const FuncDecl& callee) {
    const std::vector<const TemplateParam*> binders = ast::templateBindersOf(callee);
    m_ectx.append("<");
    bool first = true;
    std::size_t argPos = 0;
    for (const TemplateArg& ta : args) {
        if (!ta.node) {
            ++argPos;
            continue;
        }
        const bool valueArg = argPos < binders.size() && binders[argPos]->isValueTemplateParam;
        ++argPos;
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        if (valueArg) {
            m_driver.emitExpr(ta.node.get());
            continue;
        }
        const std::optional<std::string> argCpp = m_driver.m_names.emitTypeNameForNode(ta.node.get());
        if (!argCpp) {
            m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
            return false;
        }
        m_ectx.append(*argCpp);
    }
    m_ectx.append(">");
    return true;
}

bool ExprEmitter::emitSubstitutedExpr(const AstNodeBase* node) {
    if (const auto it = m_argOverrides.find(node); it != m_argOverrides.end()) {
        m_ectx.append(it->second);
        return true;
    }
    return false;
}

bool ExprEmitter::emitMaterializedBoundDeps(const std::vector<BoundArgument>& bound, const AstNodeBase& node, const std::function<void()>& emitBody,
                                            const std::function<void(std::size_t)>& emitDefaultSlot) {
    if (m_wrapSkipNode == &node) {
        return false;
    }
    const std::size_t count = bound.size();
    const auto defaultParamAt = [&](std::size_t parameterIndex) -> const Parameter* {
        const AstNodeBase* declNode = m_ectx.m_services.declNodes().find(bound[parameterIndex].defaultDecl);
        const FuncDecl* fn = (declNode != nullptr && declNode->is<FuncDecl>()) ? declNode->as<FuncDecl>() : nullptr;
        EXPECT(fn != nullptr && "dependent default wrapper: defaultDecl must address a function declaration");
        const std::vector<const Parameter*> slotParams = ast::parameterSlotsOf(*fn);
        EXPECT(parameterIndex < slotParams.size() && "dependent default wrapper: slot index is out of parameter range");
        return slotParams[parameterIndex];
    };
    // Значения, вычисляемые один раз до вызова: явные аргументы, на которые ссылается какой-либо
    // default, и default-слоты, от которых зависят другие default (транзитивно).
    std::vector<bool> visited(count, false);
    std::vector<bool> materializeDefault(count, false);
    std::vector<const AstNodeBase*> values;
    std::vector<std::size_t> work;
    for (std::size_t i = 0; i < count; ++i) {
        if (bound[i].isDefault()) {
            work.push_back(i);
        }
    }
    while (!work.empty()) {
        const std::size_t i = work.back();
        work.pop_back();
        if (visited[i]) {
            continue;
        }
        visited[i] = true;
        const Parameter* p = defaultParamAt(i);
        EXPECT(p->m_value != nullptr && "dependent default wrapper: default parameter must own an expression");
        for (const std::uint32_t ref : p->defaultParamRefs) {
            const std::size_t refSlot = static_cast<std::size_t>(ref);
            EXPECT(refSlot < count && "dependent default wrapper: dependency slot is out of bound-argument range");
            if (bound[refSlot].isDefault()) {
                materializeDefault[refSlot] = true;
                work.push_back(refSlot);
            } else if (const AstNodeBase* value = bound[refSlot].value; value != nullptr && !isNoneMarker(value)) {
                if (std::find(values.begin(), values.end(), value) == values.end()) {
                    values.push_back(value);
                }
            }
        }
    }
    std::vector<std::size_t> defaultSlots;
    for (std::size_t i = 0; i < count; ++i) {
        if (materializeDefault[i]) {
            defaultSlots.push_back(i);
        }
    }
    if (values.empty() && defaultSlots.empty()) {
        return false;
    }

    const auto renderCaptured = [&](const std::function<void()>& fn) -> std::string {
        std::string sink;
        const MapperFile target = m_ectx.m_output.out;
        m_ectx.beginOutputCapture(target, sink);
        m_ectx.m_services.source().suppressMapping();
        struct CaptureRestore {
            CppEmitContext& ectx;
            ~CaptureRestore() {
                ectx.m_services.source().resumeMapping();
                ectx.endOutputCapture();
            }
        } restore{m_ectx};
        fn();
        return sink;
    };

    struct OverrideRestore {
        ExprEmitter& self;
        const AstNodeBase* savedSkip;
        std::unordered_map<const AstNodeBase*, std::string> savedOverrides;
        ~OverrideRestore() {
            self.m_wrapSkipNode = savedSkip;
            self.m_argOverrides = std::move(savedOverrides);
            --self.m_wrapDepth;
        }
    };

    const int depth = m_wrapDepth++;
    const AstNodeBase* savedSkip = m_wrapSkipNode;
    auto savedOverrides = m_argOverrides;
    OverrideRestore overrideRestore{*this, savedSkip, std::move(savedOverrides)};
    std::string lambdaParams;
    std::string outerArgs;
    for (std::size_t k = 0; k < values.size(); ++k) {
        const std::string localName = "__dep" + std::to_string(depth) + "_" + std::to_string(k);
        if (k > 0) {
            lambdaParams += ", ";
            outerArgs += ", ";
        }
        lambdaParams += "auto&& " + localName;
        outerArgs += renderCaptured([&]() { m_driver.emitExpr(values[k]); });
        m_argOverrides.emplace(values[k], localName);
    }
    std::string prelude;
    for (const std::size_t slot : defaultSlots) {
        const std::string localName = "__def" + std::to_string(depth) + "_" + std::to_string(slot);
        prelude += "auto&& " + localName + " = " + renderCaptured([&]() { emitDefaultSlot(slot); }) + "; ";
        m_argOverrides.emplace(defaultParamAt(slot)->m_value.get(), localName);
    }
    m_wrapSkipNode = &node;
    const std::string body = renderCaptured(emitBody);

    m_ectx.append("([&](" + lambdaParams + ") { " + prelude + "return " + body + "; }(" + outerArgs + "))");
    return true;
}

bool ExprEmitter::emitCallWithMaterializedDeps(const CallExpr& n) {
    const std::vector<BoundArgument>* bound = ast::callSiteOf(n).boundArgumentList();
    if (bound == nullptr || m_wrapSkipNode == &n) {
        return false;
    }
    const std::string scope = callDefaultScope(n);
    const BoundArgumentSite site{ast::callSiteOf(n).boundArguments(), ast::callSiteOf(n).argumentCasts(), ast::callSiteOf(n).templateArguments(), scope};
    return emitMaterializedBoundDeps(*bound, n, [&]() { visit_CallExpr(n); }, [&](std::size_t slot) { emitBoundDefaultSlot(site, slot); });
}

bool ExprEmitter::emitMethodWithMaterializedDeps(const CallExpr& call, std::string_view defaultScope, const std::function<void()>& emitBody) {
    const std::vector<BoundArgument>* bound = ast::callSiteOf(call).boundArgumentList();
    if (bound == nullptr || m_wrapSkipNode == &call) {
        return false;
    }
    const BoundArgumentSite site{ast::callSiteOf(call).boundArguments(), ast::callSiteOf(call).argumentCasts(), ast::callSiteOf(call).templateArguments(),
                                 defaultScope};
    return emitMaterializedBoundDeps(*bound, call, emitBody, [&](std::size_t slot) { emitBoundDefaultSlot(site, slot); });
}

// Область видимости default-аксессора выводится ЕДИНОЙ формулой из фактов выбора ([call.single-entity-and-axes]):
//   - оператор — значение операнда (decltype);
//   - конструкция (ctor/aggregate) — тип-владелец (resultType либо материализованный тип-имя callee);
//   - member-форма (`methodOwner` задан) — C++-имя владельца;
//   - именуемая свободная функция/расширение — namespace объявления (`DeclFacts::functionScopeOf`).
// Текст callee/получатель не переразрешаются.
std::string ExprEmitter::callDefaultScope(const CallExpr& n) {
    if (isOperatorCall(ast::callSiteOf(n).axes())) {
        if (!n.m_callee) {
            return {};
        }
        m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
        return "std::remove_reference_t<decltype((" + m_driver.renderExprToString(n.m_callee.get()) + "))>";
    }
    if (isValueCalleeCall(ast::callSiteOf(n).axes())) {
        // Вызов значения (call-operator типа значения/косвенный): именованной области нет.
        return {};
    }
    const CallCalleeKind kind = ast::callSiteOf(n).axes().calleeKind;
    if (kind == CallCalleeKind::kConstructor || kind == CallCalleeKind::kAggregate) {
        TypeId constructed = n.resultType;
        if (constructed == INVALID_TYPE_ID && n.m_callee != nullptr && n.m_callee->is<IdentName>()) {
            constructed = n.m_callee->as<IdentName>()->resolvedTypeId;
        }
        EXPECT(constructed != INVALID_TYPE_ID && "callDefaultScope: construction call requires a materialized constructed type");
        if (auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(constructed)); cpp.has_value() && !cpp->empty()) {
            return *cpp;
        }
        return {};
    }
    if (ast::callSiteOf(n).methodOwner() != INVALID_TYPE_ID) {
        if (auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(ast::callSiteOf(n).methodOwner())); cpp.has_value() && !cpp->empty()) {
            return *cpp;
        }
        return {};
    }
    if (ast::callSiteOf(n).callee().isValid()) {
        return std::string(m_ectx.m_declFacts.functionScopeOf(ast::callSiteOf(n).callee()));
    }
    return {};
}

void ExprEmitter::visit_CallExpr(const CallExpr& n) {
    if (emitCallWithMaterializedDeps(n)) {
        return;
    }
    // Явная функциональная форма instance-метода `X::m(x, args)` ([call.single-resolver]): кодоген печатает
    // обычный вызов метода `(x).m(args)` по факту семантики; `boundArguments` — полной арности
    // (слот 0 — получатель), аргументы метода — слоты 1...
    if (isExplicitInstanceCall(ast::callSiteOf(n).axes())) {
        const AstNodeBase* receiver = ast::explicitInstanceReceiver(n);
        EXPECT(receiver != nullptr && "explicit instance method call requires a receiver argument");
        // Идентичность метода — выбранная сущность `selection` ([call.single-entity-and-axes]), без разбора строки `callee`.
        const std::string defaultScope = callDefaultScope(n);
        const TypeId receiverType = ast::materializedValueType(*receiver).getTypeId();
        const TypeId receiverCanon = receiverType != INVALID_TYPE_ID ? m_ectx.m_services.readTypes().store().desugaredTypeId(receiverType) : INVALID_TYPE_ID;
        // CPlain-enum: синтетические helper-методы — свободные функции / статические члены владельца.
        {
            const DeclId calleeId = ast::callSiteOf(n).callee();
            const std::string_view calleeName = m_ectx.m_services.declCppFacts().cppNameOf(calleeId);
            if (receiverCanon != INVALID_TYPE_ID && isCRepresentationEnum(receiverCanon, m_ectx.m_services.readTypes()) &&
                m_ectx.m_services.declNodes().find(calleeId) == nullptr && isEnumHelperMethodName(calleeName)) {
                if (auto enumCpp = m_driver.m_names.emitTypeName(receiverCanon); enumCpp.has_value()) {
                    m_ectx.append(cEnumHelperCpp(*enumCpp, isNestedTypeInOwner(m_ectx.m_services.readTypes(), receiverCanon), calleeName) + "(");
                    emitCallArgsWithCasts(n, *enumCpp);
                    return;
                }
            }
        }
        const MethodTargetProjection target = projectMethodTarget(receiverCanon, ast::callSiteOf(n).callee(), ast::callSiteOf(n).methodOwner());
        if (target.freeForm) {
            m_ectx.append(target.callee + "(");
            m_ectx.append("(");
            m_driver.emitExpr(receiver);
            m_ectx.append(")");
            if (ast::argumentCount(n) > 0) {
                m_ectx.append(", ");
            }
            emitCallArgsWithCasts(n, defaultScope);
            m_ectx.append(")");
            return;
        }
        m_ectx.append("(");
        m_driver.emitExpr(receiver);
        m_ectx.append(").");
        m_ectx.append(target.callee);
        if (!ast::callSiteOf(n).templateArguments().empty()) {
            emitTemplateTypeArgList(ast::callSiteOf(n).templateArguments());
        }
        m_ectx.append("(");
        emitCallArgsWithCasts(n, defaultScope);
        return;
    }
    // Категория callee — запись `Callable` по `DeclId` ([call.single-entity-and-axes]), НЕ форма вызова:
    // интринсик — компиляторно-разворачиваемая builtin-операция; runtime-символ — обычный
    // именованный вызов (C++-имя проецирует `projectCallee`).
    const BuiltinOp* builtin = m_ectx.m_services.readTypes().callables().builtinOpOf(ast::callSiteOf(n).callee());
    if (builtin != nullptr && builtin->intrinsic().has_value()) {
        emitIntrinsic(*builtin->intrinsic(), n);
        return;
    }
    std::optional<RuntimeSymbolId> runtimeSymbol;
    if (builtin != nullptr && builtin->runtime().has_value()) {
        runtimeSymbol = *builtin->runtime();
        m_driver.m_includes.recordRuntimeSymbolHeaders(*runtimeSymbol);
    }
    // Формат-вызов — обычный вызов выбранной функции ([call.single-entity-and-axes]): callee проецирует `projectCallee`,
    // аргументы (формат-строка — аргумент 0) эмитятся общим каналом по факту `Callable::argumentLowering`.
    // Контроль переполнения стека: если callee - защищаемая функция (@[stack_check@]*), оборачиваем
    // вызов в comma-выражение `(check(), call)`, чтобы вставка работала и в выражении, и в statement.
    const std::optional<std::string> guard = stackCheckExpr(n);
    if (guard) {
        m_driver.m_includes.recordRequiredInclude("@trust/stack_check.hpp");
    }
    // Перегруженный оператор `()` (member): `(obj)(static_cast<...>(args...))`. Выбор сделан
    // семантикой; C++ не должен разрешать набор повторно.
    if (isOperatorCall(ast::callSiteOf(n).axes())) {
        EXPECT(ast::callSiteOf(n).callee().isValid() && "call operator '()': operator selection has no DeclId ([call.single-entity-and-axes])");
        StackGuardScope guardScope(m_ectx, guard);
        m_ectx.append("(");
        m_driver.emitExpr(n.m_callee.get());
        m_ectx.append(")(");
        // Default-аксессор оператора `()` — static-член типа получателя; тип берётся БЕЗ вычисления
        // выражения (`decltype` — unevaluated context).
        std::string operatorScope;
        if (n.m_callee) {
            m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
            operatorScope = "std::remove_reference_t<decltype((" + m_driver.renderExprToString(n.m_callee.get()) + "))>";
        }
        emitCastCallArgs(n, operatorScope);
        m_ectx.append(")");
        return;
    }
    // Конструктор НАТИВНОГО шаблона-типа (`Iterator<T>(...)`): callee - абстрактный native-шаблон,
    // а n.resultType - конкретная инстанциация (Iterator<Int32>). Эмитим C++-имя инстанциации
    // (trust::IteratorCore<int32_t, 2, 0>) + on-use инклуд; без манглинга `c_Iterator`.
    TypeId calleeType = INVALID_TYPE_ID;
    if (n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident) {
        calleeType = n.m_callee->as<IdentName>()->resolvedTypeId;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType == INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType)) {
        FAULT("constructor of native template '{}' requires the generic template form: write ':<Template><...>(...)' "
              "(the instance-alias name '{}' is not a constructor), or annotate the target with an explicit type",
              requiredText(*n.m_callee), requiredText(*n.m_callee));
        return;
    }
    if (calleeType != INVALID_TYPE_ID && n.resultType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isNativeTemplateType(calleeType) &&
        !m_ectx.m_services.readTypes().store().isNativeTemplateType(n.resultType)) {
        FAULT("constructor of native template '{}' must produce a native template instance, got '{}'", requiredText(*n.m_callee),
              m_ectx.m_services.readTypes().printer().typeNameOf(n.resultType));
        return;
    }

    // Конструктор НАТИВНОГО класса: `MyStr(...)` - callee - имя класса, зарегистрированного как
    // нативный класс (ClassDecl, Group::kNativeClass). Эмитим нативное C++-имя `std::string(...)`
    // (без мэнглинга `c_MyStr`, т.к. C++-struct НЕ генерируется) + инклуд класса on-use.
    if (calleeType != INVALID_TYPE_ID) {
        if (m_ectx.m_services.readTypes().store().isNativeClassType(calleeType)) {
            const std::string_view cpp = m_ectx.cppFactsView().declaredCppName(calleeType);
            if (!cpp.empty()) {
                m_driver.m_includes.recordUsedType(calleeType); // инклуд @[include@] on-use
                if (isAggregateInitCall(ast::callSiteOf(n).axes()) && ast::callSiteOf(n).boundArgumentList() != nullptr) {
                    emitAggregateInit(cpp, *ast::callSiteOf(n).boundArgumentList(), calleeType);
                    return;
                }
                emitGuardedCall(guard, cpp, n);
                return;
            }
        }
    }
    // Конструктор пользовательского record-шаблона (`Box(...)`): семантика записала инстанциацию
    // в `CallExpr::resultType` (по типу-цели объявления/присваивания) → эмитим `c_Box<int32_t>(args)`
    // (в т.ч. ПУСТОЙ список). Без типа-цели - обычный путь (CTAD `c_Box(5)` для непустых).
    if (n.resultType != INVALID_TYPE_ID) {
        auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(n.resultType));
        if (cpp && !cpp->empty()) {
            if (isAggregateInitCall(ast::callSiteOf(n).axes()) && ast::callSiteOf(n).boundArgumentList() != nullptr) {
                emitAggregateInit(*cpp, *ast::callSiteOf(n).boundArgumentList(), n.resultType);
                return;
            }
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Конструктор по ВТОРОМУ имени типа (`:A ::- T;` → `A(...)`): собственного C++-типа у алиаса
    // нет, поэтому имя берётся из РАЗРЕШЁННОГО типа, а не из spelling callee (`c_A` не существует).
    if (n.resultType == INVALID_TYPE_ID && calleeType != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().fieldsOf(calleeType) != nullptr) {
        auto cpp = m_driver.m_names.emitTypeName(getUnqualifiedType(calleeType));
        if (cpp && !cpp->empty()) {
            if (isAggregateInitCall(ast::callSiteOf(n).axes()) && ast::callSiteOf(n).boundArgumentList() != nullptr) {
                emitAggregateInit(*cpp, *ast::callSiteOf(n).boundArgumentList(), calleeType);
                return;
            }
            emitGuardedCall(guard, *cpp, n);
            return;
        }
    }
    // Вызов свободной функции: имя НЕ манглируется — конкретную C++-перегрузку различает C++-ABI,
    // а ВЫБОР перегрузки фиксируют приведения аргументов к её сигнатуре (иначе литералы/конверсии
    // дали бы другую перегрузку). Прямой вызов свободной системной функции (`_eq_(a,b)`): эмитится
    // как C++-оператор (`operator==(a,b)`), а не как несуществующая C++-функция `_eq_`
    // (идентификаторы с `__` зарезервированы).
    const bool calleeIsIdent = n.m_callee && n.m_callee->kind() == ParserToken::Kind::Ident;
    if (calleeIsIdent && ast::callSiteOf(n).callee().isValid()) {
        // Прямой вызов свободного оператора по dunder-имени (`_add_(a,b)`): признак — типизированный
        // факт объявления `FuncDecl::m_isOperator` по `DeclId` ([call.single-entity-and-axes]), C++-имя глифа — единый
        // целевой кодек от канонического имени объявления.
        const AstNodeBase* operatorDecl = m_ectx.m_services.declNodes().find(ast::callSiteOf(n).callee());
        const FuncDecl* operatorFn = (operatorDecl != nullptr && operatorDecl->is<FuncDecl>()) ? operatorDecl->as<FuncDecl>() : nullptr;
        if (operatorFn != nullptr && operatorFn->m_isOperator && operatorFn->as_text() != nullptr) {
            EXPECT(ast::callSiteOf(n).effectiveSignature() != INVALID_TYPE_ID && "free operator call: semantic must resolve a signature");
            StackGuardScope guardScope(m_ectx, guard);
            m_ectx.append(m_ectx.cppName(requiredText(*operatorFn), CppEntityKind::kOperator) + "(");
            emitCastCallArgs(n);
            m_ectx.append(")");
            return;
        }
    }
    // Нативный импорт-алиас: ключ — ОБЪЯВЛЕНИЕ callee (`resolvedDecl`), а не текст (одноимённые
    // импорты разных модулей дают разные записи).
    // Обёртка защиты стека охватывает ВЕСЬ вызов этого пути (callee → template-args → args).
    StackGuardScope guardScope(m_ectx, guard);
    bool nativeCall = false;
    // C++-имя callee — единая проекция по выбору семантики (`selection.callee`, [call.single-entity-and-axes]): ни текст
    // callee, ни поиск по MethodTable в кодогене не участвуют.
    if (ast::callSiteOf(n).callee().isValid() && !isValueCalleeCall(ast::callSiteOf(n).axes())) {
        // Обязательные `#include` выбранной целевой функции (напр. `std::format` → `<format>`) —
        // целевые факты владельца `target`, читаются только через `DeclId`.
        for (const std::string& include : m_ectx.m_services.declCppFacts().requiredIncludesOf(ast::callSiteOf(n).callee())) {
            m_driver.m_includes.recordRequiredInclude(include);
        }
        const CalleeProjection projection = projectCallee(ast::callSiteOf(n).selection());
        if (projection.cppName.empty()) {
            return; // диагностика уже выдана единым принтером типа
        }
        nativeCall = projection.native;
        const bool nativeAlias = ast::callSiteOf(n).callee().isValid() && !m_ectx.m_services.declCppFacts().cppNameOf(ast::callSiteOf(n).callee()).empty();
        m_ectx.append(projection.cppName);
        const std::span<const TypeId> templateArguments = ast::callSiteOf(n).templateArguments();
        if (calleeIsIdent && (!nativeAlias || ast::callSiteOf(n).isExplicitTemplateArgsRequired()) && !templateArguments.empty()) {
            bool hasClosureTemplateArg = false;
            for (const TypeId tid : templateArguments) {
                if (m_ectx.m_services.readTypes().store().isClosureType(tid)) {
                    hasClosureTemplateArg = true;
                    break;
                }
            }
            if (!hasClosureTemplateArg) {
                emitTemplateTypeArgList(templateArguments);
            }
        }
    } else {
        // Косвенный вызов значения-функции / вызов call-operator'а (`f(args)`, `:Function`/closure):
        // callee — выражение-значение (`selection.callee` — идентичность объявленного call-operator'а).
        m_driver.emitExpr(n.m_callee.get());
    }
    // Подстановленный default вызывается как `<scope>::<accessor>()`: область берётся из
    // типа-цели/квалифицированного spelling вызываемой функции (аксессор определён в области объявления).
    const std::string defaultScope = callDefaultScope(n);
    // Граница нативного вызова: `shared` лоуэрится в `std::shared_ptr` — тот же C++-тип, что у
    // нативного импорта, поэтому адаптер не нужен (refcount/dynamic type сохраняются сами).
    m_ectx.append("(");
    // Печать (`_print_`/`_eprint_`): значения понижаются единым входом печати (языковой тип → toString,
    // нативный — своим std::formatter); форматная строка остаётся нативным std::format_string.
    if (runtimeSymbol && (*runtimeSymbol == RuntimeSymbolId::kTrustPrint || *runtimeSymbol == RuntimeSymbolId::kTrustPrintErr)) {
        // `@print`/`@eprint` (их рантайм `@trust/io.hpp`) печатают через `std::format`/`std::format_string`
        // (C++20): под низким целевым стандартом — декларативная диагностика версии C++ (fail-closed),
        // а не падение в g++ на заголовке io.hpp.
        emitPrintCallArgs(n);
        return;
    }
    // Нативный вызов передаёт аргументы в C++-слой без trust-приведений (делегирование
    // преобразований целевому контракту, [fact.delegated]); выбор перегрузки при этом уже зафиксирован
    // семантикой (`CallSelection`/`effectiveSignature`). Остальные вызовы фиксируют выбор
    // перегрузки приведениями аргументов к объявленным типам (C++-имена не манглируются).
    if (nativeCall && !(ast::callSiteOf(n).isNativeOverloadResolved() && ast::callSiteOf(n).effectiveSignature() != INVALID_TYPE_ID)) {
        emitCallArgs(n, defaultScope);
    } else {
        emitCallArgsWithCasts(n, defaultScope);
    }
}

// Запись определяет opt-in метод `data()` (нестатический метод с таким именем)? Тогда печать записи
// использует ЕГО (разработчик кладёт в класс метод из модуля reflection, чтобы печатать приватные поля).
static bool recordHasPrintDataMethod(const TypeStore& store, TypeId recId) {
    const auto* methods = store.methodsOf(recId);
    if (methods == nullptr) {
        return false;
    }
    for (const auto& [key, info] : *methods) {
        (void)info;
        if (!key.isStatic && std::string_view(key.name) == op::printDataFunctionName()) {
            return true;
        }
    }
    return false;
}

// Элемент-запись контейнера печати: `Array<Rec>`/`Vector<Rec>`/`Optional<Rec>` → TypeId записи;
// иначе INVALID_TYPE_ID. `isOptional` — контейнер `Optional<T>` (элемент через `*`).
static TypeId recordContainerElement(const TypeReadModel& types, TypeId tid, bool& isOptional) {
    isOptional = false;
    const TypeStore& store = types.store();
    if (store.isArrayType(tid)) {
        const TypeId elem = store.arrayElementType(tid);
        return (elem != INVALID_TYPE_ID && !typeRefOf(elem).has_value() && store.isRecordType(elem)) ? elem : INVALID_TYPE_ID;
    }
    if (isOptionalCppTarget(types, tid)) {
        const auto* nt = store.getTypeDataAs<NativeTemplateTypeData>(store.desugaredTypeId(tid));
        if (nt != nullptr && !nt->args.empty()) {
            const TypeId elem = nt->args[0];
            if (elem != INVALID_TYPE_ID && !typeRefOf(elem).has_value() && store.isRecordType(elem)) {
                isOptional = true;
                return elem;
            }
        }
    }
    return INVALID_TYPE_ID;
}

// Понижение аргумента печати: языковой тип (enum/variant) отдаёт текстовую форму через ADL-точку
// `printData` (`trust::printArg`); ЗАПИСЬ рендерится ИНЛАЙН в точке печати по статической рефлексии
// (публичные поля; приватные → `_`). КОНТЕЙНЕР ЗАПИСЕЙ (`Array<Rec>`/`Vector<Rec>`/`Optional<Rec>`)
// рендерится тем же входом (элементы — рендером записи); прочие типы проходят неизменными (свой
// std::formatter). Заголовок подтягивается on-use.
void ExprEmitter::emitPrintArg(const AstNodeBase* value) {
    const QualType qt = ast::materializedValueType(*value);
    const TypeId tid = qt.getTypeId();
    const TypeReadModel& types = m_ectx.m_services.readTypes();
    const TypeStore& store = types.store();
    if (tid != INVALID_TYPE_ID && !typeRefOf(qt).has_value()) {
        if (store.isRecordType(tid)) {
            // Opt-in printable form: разработчик определил в классе метод `_data_` (модуль reflection) —
            // используется ОН (может включать приватные поля). Иначе — публичные поля по рефлексии.
            if (recordHasPrintDataMethod(store, tid)) {
                m_ectx.append("(");
                m_driver.emitExpr(value);
                m_ectx.append(")." + utils::cppDeclName(op::printDataFunctionName()) + "()");
                return;
            }
            emitRecordPrintValue(value, tid);
            return;
        }
        bool isOptional = false;
        const TypeId elem = recordContainerElement(types, tid, isOptional);
        if (elem != INVALID_TYPE_ID) {
            emitRecordContainerPrintValue(value, elem, isOptional);
            return;
        }
    }
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_ectx.append("trust::printArg(");
    m_driver.emitExpr(value);
    m_ectx.append(")");
}

// Печать ЗНАЧЕНИЯ контейнера записей: инлайн-рендер элементов ТЕМ ЖЕ входом, что и прямой
// аргумент-запись (публичные поля по рефлексии, приватные → `_`). НЕ полагается на нативный
// range-форматтер (он требует `std::formatter<запись>`, которого нет). Тело класса НЕ меняется.
void ExprEmitter::emitRecordContainerPrintValue(const AstNodeBase* value, TypeId elemType, bool isOptional) {
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_driver.m_includes.recordRequiredInclude("#include <string>");
    m_ectx.append("([&]{ const auto& __trust_c = (");
    m_driver.emitExpr(value);
    m_ectx.append("); ");
    bool anyPrivate = false;
    if (isOptional) {
        m_ectx.append("if (!__trust_c.has_value()) { return std::string(\"_\"); } return ");
        anyPrivate = emitRecordStringExpr(elemType, "(*__trust_c)", 0);
        m_ectx.append("; }())");
    } else {
        m_ectx.append("std::string __trust_s = \"[\"; for (std::size_t __trust_i = 0; __trust_i < __trust_c.size(); ++__trust_i) { if (__trust_i != 0) { "
                      "__trust_s += \", \"; } __trust_s += ");
        anyPrivate = emitRecordStringExpr(elemType, "__trust_c[__trust_i]", 0);
        m_ectx.append("; } __trust_s += \"]\"; return __trust_s; }())");
    }
    if (anyPrivate) {
        reportPrivateFieldsWarning(value->range(), elemType);
    }
}

// Печать ЗНАЧЕНИЯ записи единым входом без члена класса: кодоген рендерит значения ПУБЛИЧНЫХ полей по
// статической рефлексии в точке печати; приватные поля недоступны в рантайме → `_` + предупреждение.
void ExprEmitter::emitRecordPrintValue(const AstNodeBase* value, TypeId recId) {
    m_driver.m_includes.recordRequiredInclude("@trust/print_arg.hpp");
    m_driver.m_includes.recordRequiredInclude("#include <string>");
    m_ectx.append("([&]{ const auto& __trust_r0 = (");
    m_driver.emitExpr(value);
    m_ectx.append("); return ");
    const bool anyPrivate = emitRecordStringExpr(recId, "__trust_r0", 0);
    m_ectx.append("; }())");
    if (anyPrivate) {
        reportPrivateFieldsWarning(value->range(), recId);
    }
}

// Предупреждение о приватных полях печатаемой записи (публичные → значения, приватные → `_`).
void ExprEmitter::reportPrivateFieldsWarning(MapperRange range, TypeId recId) {
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    m_ectx.m_services.report(range, trust::transpiler::DiagId::RecordPrivateFields,
                             "record '{}' has private fields; printing public fields only ('_' for private). "
                             "Add a reflection-module _data_() method to print private fields",
                             std::string(store.nameOf(recId)));
}

bool ExprEmitter::emitRecordStringExpr(TypeId recId, const std::string& var, int depth) {
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    const std::vector<TupleElementData>* fields = store.fieldsOf(recId);
    EXPECT(fields != nullptr && "record print: form must be materialized by semantic");
    m_ectx.append("(std::string(\"{\")");
    bool anyPrivate = false;
    for (std::size_t i = 0; i < fields->size(); ++i) {
        const TupleElementData& f = (*fields)[i];
        m_ectx.append(std::string(i == 0 ? " + \"" : " + \", ") + f.name + "=\"");
        if (f.access != Visibility::Public) {
            anyPrivate = true;
            m_ectx.append(" + \"_\"");
            continue;
        }
        const std::string cname = utils::cppDeclName(f.name);
        const TypeId ft = f.type.getTypeId();
        if (ft != INVALID_TYPE_ID && !typeRefOf(f.type).has_value() && store.isRecordType(ft)) {
            const std::string sub = "__trust_r" + std::to_string(depth + 1);
            m_ectx.append(" + ([&]{ const auto& " + sub + " = (" + var + "." + cname + "); return ");
            emitRecordStringExpr(ft, sub, depth + 1);
            m_ectx.append("; }())");
        } else {
            m_ectx.append(" + trust::printText(" + var + "." + cname + ")");
        }
    }
    m_ectx.append(" + \"}\")");
    return anyPrivate;
}

// Аргументы вызова печати (`_print_`/`_eprint_`): первый аргумент — форматная строка std::format
// (без понижения), остальные — через `emitPrintArg`. Включает закрывающую ')'.
void ExprEmitter::emitPrintCallArgs(const CallExpr& call) {
    const std::size_t n = ast::argumentCount(call);
    for (std::size_t i = 0; i < n; ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        const AstNodeBase* value = ast::argumentValueAt(call, i);
        EXPECT(value != nullptr && "print call argument wrapper has no value");
        if (i == 0) {
            m_driver.emitExpr(value);
        } else {
            emitPrintArg(value);
        }
    }
    m_ectx.append(")");
}

// ЕДИНАЯ эмиссия аргументов вызова (функции и метода): `a, b, c` + закрывающая ')'. Семейство
// многоточия (`... expr ...`/`...`) раскрыто (материализовано) СЕМАНТИКОЙ (semantic/ellipsis),
// поэтому кодоген видит обычный список аргументов - без логики заполнения.
void ExprEmitter::emitCastBoundValue(const AstNodeBase* value, TypeId castTarget) {
    EXPECT(value != nullptr && "bound argument has no value");
    if (castTarget == INVALID_TYPE_ID) {
        m_driver.emitExpr(value);
        return;
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    if (isAnyType(castTarget, reg) || isTypeSetType(castTarget, reg)) {
        m_driver.emitValueForTarget(value, castTarget);
    } else {
        emitCastOperand(value, castTarget);
    }
}

// ЕДИНАЯ эмиссия подставленного default-аргумента (CallExpr, `:T(...)`, `[]`): аксессор в
// области объявления; зависимости-предыдущие параметры передаются значениями bound-слотов, а
// материализованные в lambda-IIFE слоты подставляются локальным именем (однократное вычисление).
void ExprEmitter::emitBoundDefaultSlot(const BoundArgumentSite& site, std::size_t parameterIndex) {
    const std::size_t boundSlot = parameterIndex;
    EXPECT(boundSlot < site.bound.size() && "bound default slot is out of range");
    const BoundArgument& arg = site.bound[boundSlot];
    EXPECT(arg.isDefault() && "bound default slot expected");
    const AstNodeBase* declNode = m_ectx.m_services.declNodes().find(arg.defaultDecl);
    const FuncDecl* declFn = (declNode != nullptr && declNode->is<FuncDecl>()) ? declNode->as<FuncDecl>() : nullptr;
    EXPECT(declFn != nullptr && "default accessor: defaultDecl must address a function declaration");
    const std::vector<const Parameter*> slotParams = ast::parameterSlotsOf(*declFn);
    const Parameter* slotParam = parameterIndex < slotParams.size() ? slotParams[parameterIndex] : nullptr;
    EXPECT(slotParam != nullptr && slotParam->m_value != nullptr && "default accessor: slot must own a default expression");
    if (const auto it = m_argOverrides.find(slotParam->m_value.get()); it != m_argOverrides.end()) {
        m_ectx.append(it->second);
        return;
    }
    const bool globalAccessor = declFn->m_nativeInterfaceMember || declFn->isNativeImport();
    if (!site.defaultScope.empty() && !globalAccessor) {
        m_ectx.append(site.defaultScope);
        m_ectx.append("::");
    }
    m_ectx.append(defaultAccessorName(arg.defaultDecl, parameterIndex));
    if (!site.templateArguments.empty()) {
        m_ectx.append("<");
        for (std::size_t i = 0; i < site.templateArguments.size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            auto cpp = m_driver.m_names.emitTypeName(site.templateArguments[i]);
            EXPECT(cpp.has_value() && "default accessor: template argument type must render");
            m_ectx.append(*cpp);
        }
        m_ectx.append(">");
    }
    m_ectx.append("(");
    bool first = true;
    for (const std::uint32_t dep : slotParam->defaultParamRefs) {
        if (dep >= parameterIndex) {
            continue;
        }
        const std::size_t depSlot = static_cast<std::size_t>(dep);
        EXPECT(depSlot < site.bound.size() && "default accessor: dependency slot is out of bound range");
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        const BoundArgument& depRecord = site.bound[depSlot];
        if (depRecord.isDefault()) {
            emitBoundDefaultSlot(site, dep);
        } else {
            const TypeId castTarget = depSlot < site.argumentCasts.size() ? site.argumentCasts[depSlot] : INVALID_TYPE_ID;
            emitCastBoundValue(depRecord.value, castTarget);
        }
    }
    m_ectx.append(")");
}

void ExprEmitter::emitDefaultAccessorArg(const BoundArgument& arg, const CallExpr& call, std::uint32_t parameterIndex, std::string_view defaultScope) {
    (void)arg;
    const std::vector<BoundArgument>* bound = ast::callSiteOf(call).boundArgumentList();
    EXPECT(bound != nullptr && "call without bound arguments cannot emit a default accessor");
    const BoundArgumentSite site{ast::callSiteOf(call).boundArguments(), ast::callSiteOf(call).argumentCasts(), ast::callSiteOf(call).templateArguments(),
                                 defaultScope};
    emitBoundDefaultSlot(site, parameterIndex);
}

void ExprEmitter::emitCallArgValues(const CallExpr& call, std::string_view defaultScope, std::size_t startSlot) {
    const std::size_t n = ast::argumentCount(call);
    // Понижение аргументов выбранной операции ([call.single-entity-and-axes]): print-формат (`std::format`/`formatDynamic`)
    // print-рендерит все аргументы, КРОМЕ аргумента 0 (контракт `format(fmt, args...)` — формат-строка
    // всегда первый аргумент); прочие операции — обычный `emitExpr`.
    const auto& callables = m_ectx.m_services.readTypes().callables();
    const ArgumentLowering lowering = callables.argumentLoweringOf(ast::callSiteOf(call).callee());
    bool first = true;
    for (std::size_t i = startSlot; i < n; ++i) {
        const BoundArgument* record = ast::boundArgumentAt(call, i);
        if (record != nullptr && record->isDefault()) {
            if (!first) {
                m_ectx.append(", ");
            }
            first = false;
            emitDefaultAccessorArg(*record, call, static_cast<std::uint32_t>(i), defaultScope);
            continue;
        }
        const AstNodeBase* value = ast::argumentValueAt(call, i);
        EXPECT(value != nullptr && "call argument wrapper has no value");
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        if (lowering == ArgumentLowering::kPrintFormatArgs && i != 0) {
            emitPrintArg(value);
        } else {
            m_driver.emitExpr(value);
        }
    }
}

void ExprEmitter::emitCallArgs(const CallExpr& call, std::string_view defaultScope, std::size_t startSlot) {
    emitCallArgValues(call, defaultScope, startSlot);
    m_ectx.append(")");
}

void ExprEmitter::emitCallArgsWithCasts(const CallExpr& call, std::string_view defaultScope, std::size_t startSlot) {
    const std::size_t argc = ast::argumentCount(call);
    // Понижение аргументов выбранной операции (print/format/варargs-runtime): приведения из
    // `argumentCasts` не применяются — аргументы эмитит общий канал по факту `Callable::argumentLowering`.
    if (m_ectx.m_services.readTypes().callables().argumentLoweringOf(ast::callSiteOf(call).callee()) != ArgumentLowering::kDeclared) {
        emitCallArgs(call, defaultScope, startSlot);
        return;
    }
    if (ast::callSiteOf(call).argumentCasts().size() == argc) {
        emitCastCallArgs(call, defaultScope, startSlot);
        m_ectx.append(")");
    } else {
        emitCallArgs(call, defaultScope, startSlot);
    }
}

void ExprEmitter::emitCommaSeparatedExprs(const std::vector<const AstNodeBase*>& values) {
    bool first = true;
    for (const AstNodeBase* value : values) {
        if (value == nullptr) {
            continue;
        }
        if (!first) {
            m_ectx.append(", ");
        }
        first = false;
        m_driver.emitExpr(value);
    }
}

void ExprEmitter::emitIntrinsic(IntrinsicId id, const CallExpr& call) {
    // Требуемые заголовки - единый источник (реестр интринсиков, types/intrinsics.hpp).
    for (const auto h : intrinsicHeaders(id)) {
        m_driver.m_includes.recordRequiredInclude(h);
    }
    switch (id) {
    case IntrinsicId::kTrustAssert:
        m_driver.m_contract.emitRuntimeAssertCheck(call);
        return;
    case IntrinsicId::kTrustStackCheck:
        // trust_stack_check(N) -> trust::stack_check::check_overflow(N) (free >= N + reserve).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::check_overflow(");
            if (call.m_args && !call.m_args->empty()) {
                m_driver.emitExpr((*call.m_args)[0].get());
            }
            m_ectx.append(")");
        }
        return;
    case IntrinsicId::kTrustStackCheckLimit:
        // trust_stack_check() -> trust::stack_check::check_stack_limit() (free >= m_stack_limit + reserve).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::check_stack_limit()");
        }
        return;
    case IntrinsicId::kTrustStackCheckReserve:
        // trust_stack_check_set_reserve(N) -> trust::stack_check::set_reserve(N) (мин. резерв для всех функций).
        if (analysis::stackCheckActive(m_ectx.m_behavioral)) {
            m_ectx.append("trust::stack_check::set_reserve(");
            if (call.m_args && !call.m_args->empty()) {
                m_driver.emitExpr((*call.m_args)[0].get());
            }
            m_ectx.append(")");
        }
        return;
    case IntrinsicId::kIif: {
        const AstNodeBase* cond = ast::argumentValueAt(call, 0);
        const AstNodeBase* thenNode = ast::argumentValueAt(call, 1);
        const AstNodeBase* elseNode = ast::argumentValueAt(call, 2);
        EXPECT(cond != nullptr && thenNode != nullptr && elseNode != nullptr && "iif intrinsic requires three arguments");
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        const auto emitBranch = [&](const AstNodeBase* node, TypeId castTarget) {
            if (castTarget == INVALID_TYPE_ID) {
                m_driver.emitExpr(node);
            } else if (isAnyType(castTarget, reg)) {
                m_driver.emitValueForTarget(node, castTarget);
            } else if (isTypeSetType(castTarget, reg)) {
                m_driver.emitValueForTarget(node, castTarget);
            } else {
                emitCastOperand(node, castTarget);
            }
        };
        const std::span<const TypeId> casts = ast::callSiteOf(call).argumentCasts();
        const TypeId castThen = casts.size() > 1 ? casts[1] : INVALID_TYPE_ID;
        const TypeId castElse = casts.size() > 2 ? casts[2] : INVALID_TYPE_ID;
        m_ectx.append("(");
        m_driver.emitExpr(cond);
        m_ectx.append(" ? ");
        emitBranch(thenNode, castThen);
        m_ectx.append(" : ");
        emitBranch(elseNode, castElse);
        m_ectx.append(")");
        return;
    }
    case IntrinsicId::kSizeof:
    case IntrinsicId::kAlignof: {
        const bool align = id == IntrinsicId::kAlignof;
        m_ectx.append(align ? "alignof(" : "sizeof(");
        const AstNodeBase* value = ast::argumentValueAt(call, 0);
        if (value != nullptr) {
            const auto* ident = value->kind() == ParserToken::Kind::Ident ? value->as<IdentName>() : nullptr;
            const bool typeOperand = value->kind() == ParserToken::Kind::TypeName || (ident != nullptr && ident->isTypeName());
            if (typeOperand) {
                TypeId tid = INVALID_TYPE_ID;
                if (value->kind() == ParserToken::Kind::TypeName) {
                    const auto& it = static_cast<const IdentType&>(*value);
                    tid = it.resolvedState.isValid() ? it.resolvedState.getTypeId() : it.resolvedTypeId;
                } else {
                    tid = ident->resolvedTypeId;
                }
                if (auto cpp = m_driver.m_names.emitTypeName(tid)) {
                    m_ectx.append(*cpp);
                }
            } else {
                m_driver.emitExpr(value);
            }
        }
        m_ectx.append(")");
        return;
    }
    case IntrinsicId::kStackCheckCall:
    case IntrinsicId::kStackCheckSetReserve:
    case IntrinsicId::kStackCheckGetReserve:
    case IntrinsicId::kStackCheckGetLimit:
    case IntrinsicId::kStackCheckSetLimit:
        // Явные функции контроля стека: раскрытие — в handleStackCheckNative (единый список имён).
        handleStackCheckNative(call);
        return;
    case IntrinsicId::kSharedFromThis:
        m_ectx.append("this->shared_from_this()");
        return;
    case IntrinsicId::kWeakFromThis:
        m_ectx.append("this->weak_from_this()");
        return;
    case IntrinsicId::kToShared:
    case IntrinsicId::kToUnique: {
        const AstNodeBase* arg = ast::argumentValueAt(call, 0);
        EXPECT(arg != nullptr && "ownership conversion intrinsic requires one argument");
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_driver.m_includes.recordRequiredInclude("#include <utility>");
        m_ectx.append(id == IntrinsicId::kToShared ? "trust::to_shared(std::move(" : "trust::to_unique(std::move(");
        m_driver.emitExpr(arg);
        m_ectx.append("))");
        return;
    }
    case IntrinsicId::kCount:
        break;
    }
}

} // namespace trust
