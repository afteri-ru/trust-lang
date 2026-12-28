#include "semantic/core/type_materialization.hpp"
#include "semantic/core/name_resolution.hpp"
#include "analysis/builtin_catalog.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/core/local_name.hpp"
#include "semantic/core/namespace_hint.hpp"
#include "semantic/core/deprecated_use.hpp"
#include "semantic/core/reflect_expander.hpp"
#include "semantic/core/type_predicates.hpp"
#include "types/registry/type_predicates.hpp"
#include "diag/flag_values.hpp"
#include "semantic/typer/ellipsis.hpp"
#include "ast/value_slots.hpp"
#include "semantic/solver.hpp"
#include "semantic/ref/stack_check.hpp"
#include "symbols/symbol_table.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/typer/binary_typer.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/binary_op.hpp"
#include "symbols/table/symbol.hpp"
#include "semantic/ref/ref_kind.hpp"
#include "ast/token.hpp"
#include "ast/enum_variant_decl.hpp"
#include "ast/declaration_ids.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "diag/registry.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "utils/strings.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/names.hpp"
#include "utils/utils.hpp"
#include <algorithm>
#include <format>
#include <string>

namespace trust {
namespace {

/// Frame-тип текущей корутинной функции: аннотация возврата материализована семантикой
/// (`IdentType::resolvedTypeId`) при построении сигнатуры — повторного резолва имени нет ([fact.single-derivation]).
TypeId coroutineFrameTypeOf(const FuncDecl& fn) {
    if (fn.m_type == nullptr || fn.m_type->kind() != ParserToken::Kind::TypeName) {
        return INVALID_TYPE_ID;
    }
    return fn.m_type->as<IdentType>()->resolvedTypeId;
}

/// Объявленный тип возврата функции/лямбды — с учётом квалификаторов аннотации (`IdentType::
/// resolvedState`, напр. `@[reftype(ptr)@] Char^` → `const char*`): resolveTypeRef возвращает
/// только базу. Единый владелец разбора аннотации возврата (целевой тип для `return` и проверка
/// возвращаемого значения). nullopt — аннотации нет или она не разрешилась.
std::optional<TypeId> declaredFunctionReturnType(AnalysisContext& actx, const FuncDecl& func) {
    if (func.m_type == nullptr) {
        return std::nullopt;
    }
    const std::optional<TypeId> targetBase = actx.types().resolveTypeRef(*func.m_type);
    if (!targetBase.has_value() || *targetBase == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    TypeId targetId = *targetBase;
    if (func.m_type->kind() == ParserToken::Kind::TypeName) {
        const auto& it = static_cast<const IdentType&>(*func.m_type);
        if (it.resolvedState.isValid() && it.resolvedState.getTypeId() != INVALID_TYPE_ID) {
            targetId = it.resolvedState.getTypeId();
        }
    }
    return targetId;
}

/// Целевой тип аргументов вызова до их типизации: единственный владелец правила «позиция/`.name`
/// аргумента → объявленный тип параметра» для свободных/статических функций, методов,
/// конструкторов и call-операторов. Цель ставится только для конкретных (без типовых параметров)
/// типов параметров; дедукция шаблонных параметров остаётся за разрешением вызова.
void setExpectedFromCallParams(AnalysisContext& actx, const CallExpr& call, TypeId signature, const CallableParamInfo& info) {
    if (!call.m_args || call.m_args->empty() || signature == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& read = actx.ctx().readTypes();
    const auto* fd = read.store().getTypeDataAs<FunctionTypeData>(read.store().desugaredTypeId(signature));
    if (fd == nullptr) {
        return;
    }
    const std::size_t slotCount = info.slots.size();
    std::size_t positional = 0;
    for (const AstNodePtr& raw : *call.m_args) {
        const ast::SyntaxArgumentView view = ast::syntaxArgumentViewOf(raw);
        std::size_t slot = slotCount;
        if (!view.name.empty()) {
            for (std::size_t i = 0; i < slotCount; ++i) {
                if (info.slots[i].name == view.name) {
                    slot = i;
                    break;
                }
            }
        } else {
            slot = positional++;
        }
        if (view.value == nullptr || slot >= fd->paramTypes.size()) {
            continue;
        }
        const TypeId paramType = fd->paramTypes[slot];
        if (paramType == INVALID_TYPE_ID) {
            continue;
        }
        std::vector<TypeId> templateParams;
        collectTemplateParams(read, paramType, templateParams);
        if (templateParams.empty()) {
            actx.state().setExpectedType(view.value, paramType);
        }
    }
}

/// Тип получателя для `receiver.method(...)` без полной типизации выражения (только простой
/// идентификатор локального/глобального значения или `$0`).
[[nodiscard]] TypeId simpleReceiverType(AnalysisContext& actx, const AstNodeBase* receiver) {
    if (receiver == nullptr) {
        return INVALID_TYPE_ID;
    }
    if (receiver->kind() == ParserToken::Kind::SelfExpr) {
        if (const Symbol* self = actx.symbols().resolve("$0"); self != nullptr) {
            return self->type.getTypeId();
        }
        return INVALID_TYPE_ID;
    }
    if (receiver->kind() == ParserToken::Kind::ArgRefExpr && receiver->as<ArgRefExpr>()->argIndex == 0) {
        if (const Symbol* self = actx.symbols().resolve("$0"); self != nullptr) {
            return self->type.getTypeId();
        }
        return INVALID_TYPE_ID;
    }
    if (receiver->kind() != ParserToken::Kind::Ident) {
        return INVALID_TYPE_ID;
    }
    const std::string name(requiredText(*receiver));
    const Symbol* sym = actx.symbols().resolve("$" + name);
    if (sym == nullptr) {
        sym = actx.symbols().resolve(name);
    }
    return sym != nullptr ? sym->type.getTypeId() : INVALID_TYPE_ID;
}

/// Ищет единственную сигнатуру и метаданные параметров вызываемой сущности для
/// предварительной передачи целевого типа аргументам: свободные/статические функции,
/// методы `x.m(...)`, конструкторы `T(...)` и call-операторы значения.
[[nodiscard]] bool callParamSource(AnalysisContext& actx, const CallExpr& call, const Symbol* sym, TypeId& signatureOut, CallableParamInfo& paramsOut) {
    const TypeReadModel& read = actx.ctx().readTypes();
    const auto fromRecord = [&](const CallableOverload& record) -> bool {
        if (record.signature == INVALID_TYPE_ID) {
            return false;
        }
        signatureOut = record.signature;
        paramsOut = record.params;
        return true;
    };
    if (sym != nullptr && sym->overloads.size() == 1) {
        if (const CallableOverload* record = read.callables().find(sym->overloads.front()); record != nullptr && fromRecord(*record)) {
            return true;
        }
    }
    if (call.m_callee == nullptr) {
        return false;
    }
    if (call.m_callee->kind() == ParserToken::Kind::MemberAccess) {
        const auto* access = call.m_callee->as<Binary>();
        if (access == nullptr || access->m_left == nullptr || access->m_right == nullptr || access->m_right->kind() != ParserToken::Kind::Ident) {
            return false;
        }
        const TypeId receiverType = simpleReceiverType(actx, access->m_left.get());
        if (receiverType == INVALID_TYPE_ID) {
            return false;
        }
        const TypeId canonical = read.store().desugaredTypeId(receiverType);
        if (const std::optional<MethodRef> info = read.methods().findMethodInfo(canonical, requiredText(*access->m_right));
            info.has_value() && info->entries.size() == 1) {
            return fromRecord(info->entries.front());
        }
        return false;
    }
    if (call.m_callee->kind() != ParserToken::Kind::Ident) {
        return false;
    }
    const std::string name(requiredText(*call.m_callee));
    // Конструктор по имени типа: `C(...)` / `C(.a=...)` — набор конструкторов владельца.
    if (const auto typeId = actx.types().lookupTypeName(name); typeId.has_value() && *typeId != INVALID_TYPE_ID) {
        const TypeId canonical = read.store().desugaredTypeId(*typeId);
        const std::vector<CallableId> ctors = read.methods().constructorDecls(canonical);
        if (ctors.size() == 1) {
            if (const CallableOverload* record = read.callables().find(ctors.front()); record != nullptr) {
                return fromRecord(*record);
            }
        }
        return false;
    }
    // Вызов значения с call-оператором (`g(...)`): тип символа-значения — запись с `_call_`.
    if (sym != nullptr && sym->type.isValid() && (sym->decl == nullptr || !sym->decl->is<FuncDecl>())) {
        const TypeId canonical = read.store().desugaredTypeId(sym->type.getTypeId());
        if (const std::optional<MethodRef> info = read.methods().findMethodInfo(canonical, op::callFunctionName());
            info.has_value() && info->entries.size() == 1) {
            return fromRecord(info->entries.front());
        }
    }
    return false;
}

void propagateMethodArgumentExpectedTypes(AnalysisContext& actx, const Binary& access) {
    if (access.m_left == nullptr || access.m_right == nullptr || !access.m_right->is<CallExpr>()) {
        return;
    }
    const CallExpr& call = *access.m_right->as<CallExpr>();
    if (call.m_callee == nullptr || call.m_callee->kind() != ParserToken::Kind::Ident) {
        return;
    }
    TypeId receiverType = simpleReceiverType(actx, access.m_left.get());
    if (receiverType == INVALID_TYPE_ID) {
        receiverType = actx.facts().exprType(*access.m_left);
    }
    if (receiverType == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& read = actx.ctx().readTypes();
    const TypeId canon = read.store().desugaredTypeId(receiverType);
    const std::optional<MethodRef> info = read.methods().findMethodInfo(canon, requiredText(*call.m_callee));
    if (info.has_value() && info->entries.size() == 1) {
        const CallableOverload entry = info->entries.front();
        setExpectedFromCallParams(actx, call, entry.signature, entry.params);
    }
}

void propagateCallArgumentExpectedTypes(AnalysisContext& actx, const CallExpr& call, const Symbol* sym) {
    if (!call.m_args || call.m_args->empty()) {
        return;
    }
    TypeId signature = INVALID_TYPE_ID;
    CallableParamInfo params;
    if (callParamSource(actx, call, sym, signature, params)) {
        setExpectedFromCallParams(actx, call, signature, params);
    }
}

} // namespace

namespace semantic {

/// Условие управляющей конструкции (`if`/`while`/`do-while`) обязано иметь ЛОГИЧЕСКОЕ значение
/// (Bool либо определённая конверсия к bool — как у `!x`). Механического приведения к
/// несуществующему логическому значению нет: иначе — ошибка (а оператор, дающий признак, сам
/// возвращает `:Bool`).
bool checkConditionHasLogicalValue(AnalysisContext& actx, const AstNodeBase* cond, std::string_view construct) {
    if (cond == nullptr || isNoneMarker(cond)) {
        return true; // `if consteval` — маркер `_`, не значение
    }
    const TypeId type = actx.facts().exprType(*cond);
    if (type == INVALID_TYPE_ID) {
        return true; // тип не выведен — диагностика уже выдана выше
    }
    const TypeReadModel& reg = actx.ctx().readTypes();
    const TypeId canon = reg.store().desugaredTypeId(type);
    // `Optional`-значение как УСЛОВИЕ (if/while/do-while) — НЕ допускается неявно: «отсутствует»
    // нельзя молча трактовать как bool. Преобразование `Optional`→bool РАЗРЕШЕНО и должно быть
    // ЯВНЫМ (`!!opt` / `:Bool(opt)` / `opt.has_value()`); оператор `!` сам выполняет это
    // преобразование, поэтому `!!opt` корректен. Числовые/строковые/контейнерные собственные bool —
    // как раньше (ниже).
    if (isOptionalTypeId(reg, canon)) {
        DiagnosticEntry* entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOptionalCondition, cond->range(), std::string(construct),
                                                               std::string(reg.printer().typeNameOf(canon)));
        if (entry != nullptr && !cond->range().isInvalid()) {
            const std::string_view text = actx.ctx().source().textOf(cond->range());
            if (!text.empty()) {
                actx.ctx().diag().fixit(entry, cond->range(), "!!(" + std::string(text) + ")");
            }
        }
        return false;
    }
    // Скаляры/строки/Optional/`:Any`/контейнеры и native-типы несут собственный C++-bool и
    // эмитятся как есть. От trust-класса/записи требуется ОБЪЯВЛЕННАЯ логическая конверсия
    // (`Bool`): иначе условие недопустимо (механического приведения к несуществующему значению нет).
    if (!reg.store().isRecordType(canon)) {
        return true;
    }
    if (hasLogicalValue(actx, type)) {
        return true;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticConditionNotBool, cond->range(), std::string(construct),
                                  std::string(reg.printer().typeNameOf(canon)));
    return false;
}

} // namespace semantic

// Регистрирует на static-init severity-диагностики и feature-флаги, которыми владеет
// компонент semantic (сообщаются в name_resolution.cpp / lint.cpp / pass_runner.cpp).
namespace {

/// Валидатор `--stack-check-functions`: список квалифицированных идентификатор-путей.
bool isStackCheckFunctionList(std::string_view value) {
    return semantic::parseStackCheckFunctionNames(value).has_value();
}

// Регистрирует на static-init severity-диагностики и feature-флаги, которыми владеет
// компонент semantic (сообщаются в name_resolution.cpp / lint.cpp / pass_runner.cpp).
struct SemanticDiagnosticsRegistrar {
    SemanticDiagnosticsRegistrar() {
        registerDiagnostics([](Options& opts) {
            // Авто-регистрация ВСЕХ severity-диагностик из SEMANTIC_DIAG_LIST (без ручного
            // списка opts.add(...)): каждая строка списка → `opts.add(semantic::DiagId::X)`.
            SEMANTIC_DIAG_LIST(SEMANTIC_DG_ADD_OPT)
            // `-Wclass-member-dot` (поле/метод класса зарегистрированы без ведущей '.') по умолчанию
            // ВЫКЛЮЧЕН (Severity::Ignore): включается явно `-Wclass-member-dot=warning|error` (или
            // -Wextra, т.к. член группы WG_Wextra). Остальные severity-диагностики - по умолчанию Warning.
            opts.set(semantic::DiagId::ClassMemberDot, Severity::Ignore);
            // Авто-регистрация ВСЕХ флагов из SEMANTIC_FLAG_LIST: `opts.addFlag(FlagKind::X)` +
            // (если задано значение по умолчанию в списке) `opts.setFlagValue(...)`.
            // `-Wsolver=...` (severity) и `--solver-mode`/`-Wsolver-loop`/`-fsolver-loop-unroll`/
            // `--keywords` (поведенческие флаги) регистрируются здесь автоматически.
            SEMANTIC_FLAG_LIST(SEMANTIC_FL_ADD_OPT)
            // Валидаторы допустимых значений value-флагов (функции, не данные - остаются ручными;
            // гарантируют «no silent fallback»: потребитель видит только валидные значения).
            opts.setFlagValidator(semantic::FlagKind::SolverMode, [](std::string_view v) { return analysis::parseSolverMode(v).has_value(); });
            opts.setFlagValidator(semantic::FlagKind::SolverLoop, [](std::string_view v) { return analysis::parseSolverLoopMode(v).has_value(); });
            opts.setFlagValidator(semantic::FlagKind::SolverLoopUnroll, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            opts.setFlagValidator(semantic::FlagKind::RuntimeTypeInfo, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            opts.setEnabled(semantic::FlagKind::RuntimeTypeInfo, true);
            opts.setFlagValidator(semantic::FlagKind::MethodTables, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            opts.setEnabled(semantic::FlagKind::MethodTables, true);
            opts.setFlagValidator(semantic::FlagKind::Reflection, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            opts.setEnabled(semantic::FlagKind::Reflection, false);
            // Контроль переполнения стека: режим (off|explicit|recursion|auto), резерв (десятичное число)
            // и перечень функций (comma-separated trust-имена).
            opts.setFlagValidator(semantic::FlagKind::StackCheck, [](std::string_view v) { return analysis::parseStackCheckMode(v).has_value(); });
            opts.setFlagValidator(semantic::FlagKind::StackCheckReserve, [](std::string_view v) {
                if (v.empty()) {
                    return false;
                }
                for (const char c : v) {
                    if (c < '0' || c > '9') {
                        return false;
                    }
                }
                return true;
            });
            opts.setFlagValidator(semantic::FlagKind::StackCheckFunctions, isStackCheckFunctionList);
            // Режим по умолчанию - explicit (безопасность по умолчанию): флаг включён, значение "explicit".
            opts.setEnabled(semantic::FlagKind::StackCheck, true);
        });
    }
};
const SemanticDiagnosticsRegistrar kSemanticDiagnostics;
} // namespace

namespace {
// Метка именованного исхода без ':' (для сравнения с именем функции).
std::string outcomeLabelName(std::string_view raw) {
    std::string s(utils::stripNativePrefix(raw));
    s.erase(std::remove(s.begin(), s.end(), ':'), s.end());
    return s;
}
// Имя функции без ':' (как funcNameOf в lowering) - для валидации меток исходов.
std::string outcomeFuncName(const FuncDecl* fd) {
    if (!fd) {
        return {};
    }
    std::string s(utils::stripNativePrefix(requiredText(*fd)));
    s.erase(std::remove(s.begin(), s.end(), ':'), s.end());
    return s;
}
} // namespace

// namespace

NameResolutionPass::NameResolutionPass(AnalysisContext& actx)
: m_actx(actx)
, m_decl(actx, *this)
, m_typer(actx, *this)
, m_access(actx, *this)
, m_trust(actx, *this) {
}

void NameResolutionPass::addHook(std::unique_ptr<InlineAnalysisHook> hook) {
    if (hook) {
        m_hooks.push_back(std::move(hook));
    }
}

void NameResolutionPass::finalize() {
    for (auto& hook : m_hooks) {
        hook->finalize();
    }
}

void NameResolutionPass::enterScope(const AstNodeBase& node) {
    m_actx.symbols().push(&node);
    TRUST_DEBUG("scope", "enter {} depth={}", ParserToken::name(node.kind()), m_actx.symbols().depth());
    for (auto& hook : m_hooks) {
        hook->enterScope();
    }
}

void NameResolutionPass::exitScope() {
    // Namespace-контейнер (`::`/`name::`) на уровне модуля: объявления должны пережить
    // выход из лексического блока и стать доступными квалифицированно (`name::x`) из любого
    // места модуля/импортёра. Переносим их в КОРНЕВОЙ скоуп под полным namespace-путём.
    const AstNodeBase* creator = m_actx.symbols().currentCreator();
    const ScopeBlock* namespaceBlock = creator != nullptr && creator->is<ScopeBlock>() ? creator->as<ScopeBlock>() : nullptr;
    const bool exportedNamespace =
        namespaceBlock != nullptr && !namespaceBlock->is_hidden() &&
        (namespaceBlock->isModuleInterface() ||
         (!namespaceBlock->is_anonymous() && (namespaceBlock->text() == "::" || namespaceBlock->text().find("::") != std::string_view::npos)));
    if (exportedNamespace && m_actx.namespaces().currentFunc() == nullptr && !m_actx.namespaces().insideTypeBody()) {
        const std::string prefix = m_actx.namespaces().namespacePath();
        // Перенос читает ТЕКУЩИЙ скоуп и пишет в КОРНЕВОЙ (другой map): копия скоупа не нужна.
        for (const auto& [scopeKey, sym] : m_actx.symbols().current().symbols) {
            Symbol qualified = sym;
            // Ключ блока внутри области имён - плоский (path пуст): квалифицируем короткое имя.
            const std::string name = utils::qualifyTrustName(prefix, scopeKey.name);
            qualified.name = stableSymbolName(name);
            const DeclResult result = m_actx.symbols().declareInRoot(qualified);
            if (result == DeclResult::Duplicate || result == DeclResult::SignatureMismatch) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicate, creator->range(), name);
            }
        }
        // Namespace-алиас — тоже объявление области: квалифицированный (`outer::ns`) он переживает
        // выход из блока и участвует в longest-prefix-резолве.
        const Scope& leaving = m_actx.symbols().current();
        for (const std::size_t ref : leaving.aliasRefs) {
            const NamespaceAliasRecord& alias = m_actx.symbols().aliases().aliasAt(ref);
            NamespaceAliasRecord promoted = alias;
            promoted.alias = internText(utils::qualifyTrustName(prefix, alias.alias));
            if (!m_actx.symbols().aliases().promoteAliasToRoot(m_actx.symbols().moduleRootScope(), promoted)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceAlias, creator->range(), promoted.alias);
            }
        }
    }
    // `... = X` на выходе из скоупа: область обязана существовать и быть NAMESPACE-областью
    // (защита от опечаток); все объявления блока к этому моменту известны.
    {
        const Scope& leaving = m_actx.symbols().current();
        for (const std::size_t ref : leaving.usingRefs) {
            checkSearchScope(m_actx.symbols().aliases().usingAt(ref));
        }
    }
    TRUST_DEBUG("scope", "exit {} depth={}",
                ParserToken::name(m_actx.symbols().currentCreator() ? m_actx.symbols().currentCreator()->kind() : ParserToken::Kind::Program),
                m_actx.symbols().depth());
    for (auto& hook : m_hooks) {
        hook->exitScope();
    }
    m_importKeys.erase(m_actx.symbols().depth());
    m_actx.symbols().pop();
}

void NameResolutionPass::checkSearchScope(const UsingScopeRecord& search) {
    // Область поиска — NAMESPACE: имена под префиксом `ns::name`. Тип владеет ЧЛЕНСКИМ скоупом
    // (`T::member`) и namespace-областью не является; значение/функция области не создают.
    const Symbol* owner = m_actx.symbols().resolve(search.path);
    if (owner != nullptr && m_actx.types().typeNameOfSymbol(*owner) != INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTargetIs, search.operatorRange, search.path, search.path);
        return;
    }
    const bool exists = m_actx.symbols().hasNamespaceInScopes(search.path);
    if (exists) {
        return;
    }
    if (owner != nullptr && owner->decl != nullptr && owner->decl->is<FuncDecl>()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTarget, search.operatorRange, search.path);
        return;
    }
    if (owner != nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTargetIsValue, search.operatorRange, search.path);
        return;
    }
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceHas, search.operatorRange, search.path);
}

void NameResolutionPass::run(std::vector<AstNodePtr>& ast_nodes) {
    for (auto& node : ast_nodes) {
        if (node) {
            analyzeNode(node);
        }
    }
    // Пост-проход: нераскрытые многоточия в СПИСКОВЫХ позициях (аргументы вызова/элементы
    // коллекций) - явные диагностики. Разворот выполняется по ходу анализа (где известно число
    // позиций); оставшиеся случаи (нет размера/сигнатуры, `... <источник>`) диагностируются здесь.
    reportUnresolvedEllipsis(m_actx, ast_nodes);
}

// Однопроходный обход: имя должно быть объявлено до использования. Модуль, блоки
// и ScopeBlock открывают вложенный скоуп; объявления регистрируются в текущем скоупе;
// Ident разрешается поиском вверх по стеку. Раскрытие контекст-макросов выполняет
// всегда-подключённый хук ContextMacroExpander (в начале обработки каждого узла).
void NameResolutionPass::analyzeNode(AstNodePtr& self) {
    // KIND_DISPATCH_GUARD_BEGIN - внутри блока запрещены if/switch по kind() (см. cmake guard).
    if (!self) {
        return;
    }

    // `optional` — квалификатор объявления; иной носитель в финальном AST (функция/тип/
    // выражение) — явная ошибка. Роли аргументов/элементов проверяются в своих местах.
    if (const auto* attrNode = self->as_attr();
        attrNode != nullptr && attrNode->has_attr(m_actx.ctx().attrs(), attr::Optional) && !self->is<VarDecl>() && !self->is<Parameter>()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeOptional, self->range());
    }

    // Раскрытие контекст-макросов (ContextMacro → Literal/IdentName, квалификатор @::
    // в именах) выполняет всегда-подключённый хук ContextMacroExpander. Он вызывается
    // ДО обработки ядра, чтобы имя объявления было раскрыто до регистрации, а ContextMacro
    // - заменён до резолва. Возврат true означает, что узел заменён хук-ом (ядро его
    // не обрабатывает, но продолжает обход детей).
    bool consumed = false;
    for (auto& hook : m_hooks) {
        if (hook->onNode(self)) {
            consumed = true;
        }
    }

    // КЛАССИФИКАЦИЯ РОЛИ образца: список справа у `~~`/`~~~` — ПЕРЕЧИСЛЕНИЕ ТРЕБОВАНИЙ к членам,
    // а не значение. Ставится ДО обхода детей (единственная точка), поэтому ни этот проход, ни
    // последующие (типизация/проверки) не видят элементы образца как выражения.
    if (self && self->kind() == ParserToken::Kind::CompareOp) {
        if (Binary* b = self->as<Binary>(); b != nullptr && (b->m_op == BinaryOp::TypeFields || b->m_op == BinaryOp::TypeFieldsStrict) && b->m_right &&
                                            b->m_right->kind() == ParserToken::Kind::DictLiteral) {
            b->m_right->as<DictLiteralNode>()->isRequirement = true;
        }
    }

    // РОЛЬ образца в позиции НАБОРА/границы (`~~ ( n: Int32, )`): член-ЛИТЕРАЛ набора — требования к
    // ПОЛЯМ, а не значения. Ставится ДО обхода детей (как для CompareOp выше), поэтому ни этот проход,
    // ни последующие не видят элементы как выражения.
    if (self && self->kind() == ParserToken::Kind::TypeSet) {
        for (AstNodePtr& member : static_cast<Sequence&>(*self).m_body) {
            if (member && member->is<TypeSetMember>()) {
                auto& arg = static_cast<TypeSetMember&>(*member);
                if (arg.m_type && arg.m_type->kind() == ParserToken::Kind::DictLiteral) {
                    arg.m_type->as<DictLiteralNode>()->isRequirement = true;
                }
            }
        }
    }

    // Kind → действие: partial pass, решение - ДАННЫЕ (таблица, ast/kind_dispatch.hpp).
    // Default - doTraverse; переопределены только реальные действия. Таблица заполнена целиком.
    (this->*(semaActions()[kindIndex(self->kind())]))(self, consumed);
    // KIND_DISPATCH_GUARD_END
}

// Обход реальных детей через единый источник AstNodeBase::collectChildren (ссылки на
// слоты, чтобы хук мог заменять узлы). Не открывает скоупы - это делает analyzeNode.
void NameResolutionPass::analyzeChildren(AstNodePtr& self) {
    if (!self) {
        return;
    }
    std::vector<AstNodePtr*> slots;
    self->collectChildren(slots);
    for (auto* child : slots) {
        if (child) {
            analyzeNode(*child);
        }
    }
}

// ОДНА таблица: fill(default) + точечные переопределения. Полнота по построению,
// «незаполненного» kind не существует; поведение на новом kind задано default'ом явно.

const NameResolutionPass::NodeHandlerTable& NameResolutionPass::semaActions() {
    using K = ParserToken::Kind;
    static constexpr NodeHandlerTable kTable = [] {
        NodeHandlerTable t;
        t.fill(&NameResolutionPass::doTraverse);
        t[kindIndex(K::END)] = &NameResolutionPass::doReject;
        t[kindIndex(K::ModuleDecl)] = &NameResolutionPass::doModuleDecl;
        t[kindIndex(K::ScopeBlock)] = &NameResolutionPass::doScopeBlock;
        t[kindIndex(K::sequence)] = &NameResolutionPass::doScopeContainer;
        t[kindIndex(K::TryCatchStmt)] = &NameResolutionPass::doScopeContainer;
        t[kindIndex(K::WhileStmt)] = &NameResolutionPass::doLoop;
        t[kindIndex(K::DoWhileStmt)] = &NameResolutionPass::doDoWhile;
        t[kindIndex(K::WithStmt)] = &NameResolutionPass::doWith;
        t[kindIndex(K::FuncDecl)] = &NameResolutionPass::doFuncDecl;
        t[kindIndex(K::ClassDecl)] = &NameResolutionPass::doSkip;
        t[kindIndex(K::StructDecl)] = &NameResolutionPass::doSkip;
        t[kindIndex(K::CatchBlock)] = &NameResolutionPass::doCatch;
        t[kindIndex(K::DestructureDecl)] = &NameResolutionPass::doDestructure;
        t[kindIndex(K::DictLiteral)] = &NameResolutionPass::doDict;
        t[kindIndex(K::ArrayInit)] = &NameResolutionPass::doArray;
        t[kindIndex(K::RangeExpr)] = &NameResolutionPass::doRange;
        t[kindIndex(K::CheckAreaStmt)] = &NameResolutionPass::doCheckArea;
        t[kindIndex(K::DebugStmt)] = &NameResolutionPass::doDebug;
        t[kindIndex(K::TrustContract)] = &NameResolutionPass::doTrustContract;
        t[kindIndex(K::TrustElem)] = &NameResolutionPass::doTrustElem;
        t[kindIndex(K::MemberAccess)] = &NameResolutionPass::doAccess;
        t[kindIndex(K::SafeField)] = &NameResolutionPass::doAccess;
        t[kindIndex(K::ArrayAccess)] = &NameResolutionPass::doAccess;
        t[kindIndex(K::WalrusExpr)] = &NameResolutionPass::doWalrus;
        t[kindIndex(K::AssignOp)] = &NameResolutionPass::doAssign;
        t[kindIndex(K::IfStmt)] = &NameResolutionPass::doBranch;
        t[kindIndex(K::MatchingStmt)] = &NameResolutionPass::doBranch;
        t[kindIndex(K::VarDecl)] = &NameResolutionPass::doVarDecl;
        t[kindIndex(K::TypeDecl)] = &NameResolutionPass::doTypeDecl;
        t[kindIndex(K::ReturnStmt)] = &NameResolutionPass::doReturnStmt;
        t[kindIndex(K::AwaitExpr)] = &NameResolutionPass::doCoroutineTransfer;
        t[kindIndex(K::CoroutineYield)] = &NameResolutionPass::doCoroutineTransfer;
        t[kindIndex(K::WhenAll)] = &NameResolutionPass::doWhen;
        t[kindIndex(K::WhenAny)] = &NameResolutionPass::doWhen;
        t[kindIndex(K::Ident)] = &NameResolutionPass::doIdentOrArg;
        t[kindIndex(K::LastResultRef)] = &NameResolutionPass::doSystemRef;
        t[kindIndex(K::ParentRef)] = &NameResolutionPass::doSystemRef;
        t[kindIndex(K::ArgsDictRef)] = &NameResolutionPass::doSystemRef;
        t[kindIndex(K::ArgRefExpr)] = &NameResolutionPass::doArgRef;
        t[kindIndex(K::SelfExpr)] = &NameResolutionPass::doSelfExpr;
        t[kindIndex(K::ContextTypeValue)] = &NameResolutionPass::doContextTypeValue;
        t[kindIndex(K::TypeInfoRef)] = &NameResolutionPass::doTypeInfoRef;
        t[kindIndex(K::EmbedExpr)] = &NameResolutionPass::doEmbedExpr;
        t[kindIndex(K::SystemName)] = &NameResolutionPass::doSystemName;
        t[kindIndex(K::AppendStmt)] = &NameResolutionPass::doAppendStmt;
        t[kindIndex(K::CallExpr)] = &NameResolutionPass::doCall;
        return t;
    }();
    return kTable;
}

void NameResolutionPass::doReject(AstNodePtr& self, bool) {
    // END - не узел (default-конструктор AstNodeBase); молчаливый обход недопустим.
    faultUnexpectedKind("NameResolutionPass", *self);
}

void NameResolutionPass::doScopeContainer(AstNodePtr& self, bool) {
    // Скоуп-контейнеры (модуль/блок) открывают вложенный скоуп на время обхода тела.
    // ЛЮБОЙ блок (в т.ч. цикл while/do-while) создаёт скоуп - это локальность переменных.
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()}, semantic::AttrCarrier::Statement);
    analyzeScopeContainer(self);
}

void NameResolutionPass::doLoop(AstNodePtr& self, bool) {
    // CFG/dataflow-пост-проход вычисляет DA; здесь - обход тела в отдельном скоупе.
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()}, semantic::AttrCarrier::Statement);
    enterScope(*self);
    analyzeChildren(self);
    semantic::checkConditionHasLogicalValue(m_actx, static_cast<WhileStmt&>(*self).m_cond.get(), "while");
    exitScope();
}

void NameResolutionPass::doDoWhile(AstNodePtr& self, bool) {
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()}, semantic::AttrCarrier::Statement);
    enterScope(*self);
    analyzeChildren(self);
    semantic::checkConditionHasLogicalValue(m_actx, static_cast<DoWhileStmt&>(*self).m_cond.get(), "do-while");
    exitScope();
}

void NameResolutionPass::doWith(AstNodePtr& self, bool) {
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()}, semantic::AttrCarrier::Statement);
    analyzeWithStmt(self);
}

void NameResolutionPass::doFuncDecl(AstNodePtr& self, bool) {
    const std::string_view name = requiredText(*self);
    const bool typeMemberDecl = m_actx.namespaces().insideTypeBody() && m_actx.namespaces().currentFunc() == nullptr;
    if (!typeMemberDecl && !name.empty() && name.front() == '.') {
        m_actx.ctx().report(self->range(), semantic::DiagId::FieldSelectorWithoutObject,
                            "field selector '{}' requires an object ('obj{}'); implicit-this access is only available inside an instance method", name, name);
        return;
    }
    analyzeFuncDeclNode(self);
}

void NameResolutionPass::doSkip(AstNodePtr& self, bool) {
    // Forward-объявление (нативного) класса / Struct-Class обрабатывается целиком в analyzeTypeDecl
    // (регистрирует тип + члены). Здесь как дочерний узел TypeDecl - осознанный Skip: детей (членов)
    // НЕ обходим, иначе они стали бы отдельными объявлениями верхнего уровня, а не членами.
    skipNode(*self);
}

void NameResolutionPass::doCatch(AstNodePtr& self, bool) {
    analyzeCatchBlockNode(self);
}

void NameResolutionPass::doDestructure(AstNodePtr& self, bool) {
    // Деструктуризация `item, dict := ... source;`: цели не обходим общим механизмом.
    m_decl.analyzeDestructure(*self->as<DestructureDecl>());
}

void NameResolutionPass::doDict(AstNodePtr& self, bool) {
    // ОБРАЗЕЦ (`~~`/`~~~`): тело перечисляет ТРЕБОВАНИЯ к членам, а не значения — значения
    // элементов НЕ анализируются (имя поля и тип читает построитель требования).
    if (self && self->as<DictLiteralNode>()->isRequirement) {
        // ОБРАЗЕЦ: тело — ТРЕБОВАНИЯ к членам, а не объявления; стандартные атрибуты невыразимы.
        for (const AstNodePtr& el : self->as<DictLiteralNode>()->m_body) {
            if (el && el->is<ElementMember>()) {
                semantic::checkAttrApplicability(m_actx.ctx(), {el.get()}, semantic::AttrCarrier::LiteralElement);
            }
        }
        return;
    }
    // Литерал словаря: анализируем значения элементов (имена-метки не резолвим).
    auto& dict = *self->as<DictLiteralNode>();
    m_typer.analyzeDictLiteral(dict);
    // Члены `:Enum`/`:Variant` — объявления (атрибуты проверяет их анализатор); элемент обычного
    // литерала объявлением не является, поэтому стандартные атрибуты на нём отвергаются.
    // Форму различает единый предикат `enumVariantDeclKindOf` ([fact.single-derivation]): префикс `:Enum(...)` — type-call.
    if (enumVariantDeclKindOf(dict) == EnumVariantDeclKind::None) {
        for (const AstNodePtr& el : dict.m_body) {
            if (el && el->is<ElementMember>()) {
                semantic::checkAttrApplicability(m_actx.ctx(), {el.get()}, semantic::AttrCarrier::LiteralElement);
            }
        }
    }
}

void NameResolutionPass::doArray(AstNodePtr& self, bool) {
    // Литерал массива `[1,2,3,]` / `[1,2,3,]:Int32`: анализ элементов + вывод элемента.
    auto& array = *self->as<DictLiteralNode>();
    m_typer.analyzeArrayInit(array);
    for (const AstNodePtr& el : array.m_body) {
        if (el && el->is<ElementMember>()) {
            semantic::checkAttrApplicability(m_actx.ctx(), {el.get()}, semantic::AttrCarrier::LiteralElement);
        }
    }
}

void NameResolutionPass::doCall(AstNodePtr& self, bool consumed) {
    // Встроенный рефлектор `_name_(...)`: контракт — reflect_expander.hpp.
    if (!consumed && self) {
        const ReflectExpandResult result = expandReflectCall(m_actx, *this, self);
        if (result == ReflectExpandResult::kReplaced) {
            analyzeNode(self); // замена типизируется штатным конвейером
            return;
        }
        if (result == ReflectExpandResult::kFailed) {
            return; // ErrorExpr уже содержит причину
        }
    }
    // `@[deprecated@]` на вызываемой сущности: предупреждение об использовании (дедупликация — в
    // `reportDeprecatedUse`).
    if (self) {
        AstNodeBase* callee = self->as<CallExpr>()->m_callee.get();
        if (callee != nullptr && callee->kind() == ParserToken::Kind::Ident) {
            if (const Symbol* s = resolveSimple(callee, requiredText(*callee)); s != nullptr && s->decl != nullptr) {
                semantic::reportDeprecatedUse(m_actx.ctx(), *s->decl, self->range());
            }
        }
        // Целевой тип аргумента вложенного свободного вызова (`g(f())`): контекст вычисляет
        // именованный помощник; обход узла остаётся ответственностью прохода.
        auto& call = static_cast<CallExpr&>(*self);
        if (!consumed) {
            const Symbol* sym = nullptr;
            if (callee != nullptr && callee->kind() == ParserToken::Kind::Ident) {
                sym = resolveSimple(callee, requiredText(*callee));
            }
            propagateCallArgumentExpectedTypes(m_actx, call, sym);
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doRange(AstNodePtr& self, bool) {
    // Литерал диапазона: резолв/типизация операндов + элементный тип (join).
    m_typer.analyzeRangeExpr(*self->as<RangeExpr>());
}

void NameResolutionPass::doCheckArea(AstNodePtr& self, bool) {
    // `@_CHECK_AREA_(area[, behavior][, attrs...])`: проверяет область и УДАЛЯЕТ маркер.
    analyzeCheckAreaStmt(self);
}

void NameResolutionPass::doDebug(AstNodePtr& self, bool) {
    // `@_DEBUG_`/`@_DEBUG_SCOPE_`: применяет эффект и УДАЛЯЕТ маркер.
    analyzeDebugStmt(self);
}

void NameResolutionPass::doTrustContract(AstNodePtr& self, bool) {
    // Автономный trust-контракт `@{ [kind:] expr @};` (не привязан к объявлению).
    m_trust.processTrustConditions({self}, *self);
}

void NameResolutionPass::doTrustElem(AstNodePtr& self, bool) {
    analyzeTrustElemNode(self);
}

void NameResolutionPass::doAccess(AstNodePtr& self, bool) {
    // Доступ к элементу словаря: объект анализируется, поле-имя не резолвится.
    auto& access = *self->as<Binary>();
    if (self->kind() == ParserToken::Kind::MemberAccess && !access.m_left) {
        // Dot-сигил без объекта: имя защищено от макроса (лексический слой). В экземплярном
        // методе это член текущего объекта `$0.member`; вне приёмника — явная ошибка.
        std::string memberName;
        if (access.m_right != nullptr) {
            if (access.m_right->kind() == ParserToken::Kind::Ident) {
                memberName = std::string(utils::stripMemberDotSigil(requiredText(*access.m_right)));
            } else if (access.m_right->kind() == ParserToken::Kind::CallExpr && access.m_right->as<CallExpr>()->m_callee != nullptr) {
                memberName = std::string(utils::stripMemberDotSigil(requiredText(*access.m_right->as<CallExpr>()->m_callee)));
            }
        }
        if (!m_actx.namespaces().hasImplicitReceiver()) {
            const TypeId current = m_actx.namespaces().currentTypeBodyId();
            bool isInstanceMember = false;
            if (current != INVALID_TYPE_ID && !memberName.empty()) {
                const TypeReadModel& read = m_actx.ctx().readTypes();
                const TypeId canon = read.store().desugaredTypeId(current);
                const auto info = read.methods().findMethodInfo(canon, memberName);
                isInstanceMember =
                    read.store().findFieldAccess(canon, memberName).has_value() || (info.has_value() && !info->key.isStatic && !info->entries.empty());
            }
            if (isInstanceMember) {
                const TypeReadModel& read = m_actx.ctx().readTypes();
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticInstanceMemberWithoutReceiver, self->range(), memberName,
                                                std::string(read.printer().typeNameOf(current)));
            } else {
                m_actx.ctx().report(self->range(), semantic::DiagId::FieldSelectorWithoutObject, "field selector '.{}' requires an object ('obj.{}')",
                                    memberName, memberName);
            }
            self = std::make_shared<ErrorExpr>(std::move(self));
            return;
        }
        auto selfExpr = std::make_shared<SelfExpr>(ParserToken::Kind::SelfExpr, "$0");
        selfExpr->setRange(access.range());
        access.m_left = std::move(selfExpr);
        propagateMethodArgumentExpectedTypes(m_actx, access);
        m_access.analyzeAccess(access);
        return;
    }
    propagateMethodArgumentExpectedTypes(m_actx, access);
    m_access.analyzeAccess(access);
}

void NameResolutionPass::doWalrus(AstNodePtr& self, bool) {
    // Walrus `(name := expr)` разворачивается ПРЕ-семантически (captureLastResult) в объявление +
    // ссылку на имя. Выживший узел (напр. внутри условия управляющей конструкции, где разворот не
    // применяется) - явная ошибка, а не тихая типизация.
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWalrus, self->range());
    m_actx.facts().setExprType(self.get(), INVALID_TYPE_ID);
}

void NameResolutionPass::doAssign(AstNodePtr& self, bool consumed) {
    // `... = X` (using): регистрирует области имён RHS для поиска, RHS не резолвится как значение;
    // узел заменяется пустой sequence-нодой (kind != END) - compile-time директива, кода не даёт.
    // Иначе - обычное присваивание: общий обход.
    if (handleUsingImport(*self)) {
        self = std::make_shared<Sequence>(ParserToken::Kind::sequence);
        return;
    }
    // Простое присваивание: LHS типизируем ДО RHS, чтобы целевой тип присваивания (`x = make()`
    // при явном типе `x`) был известен и передан вложенному вызову как ожидаемый (target-directed).
    if (!consumed && self && self->is<Binary>()) {
        auto& assign = *self->as<Binary>();
        if (isPlainAssignOp(assign.m_op) && assign.m_left && assign.m_right) {
            analyzeNode(assign.m_left);
            TypeId target = INVALID_TYPE_ID;
            if (assign.m_left->kind() == ParserToken::Kind::Ident) {
                if (const Symbol* sym = m_actx.symbols().resolve(requiredText(*assign.m_left));
                    sym != nullptr && sym->type.isValid() && !sym->type.isInferred()) {
                    target = sym->type.getTypeId();
                }
            } else {
                const QualType lhsState = m_actx.facts().exprState(*assign.m_left);
                if (lhsState.isValid() && !lhsState.isInferred()) {
                    target = lhsState.getTypeId();
                }
            }
            if (target != INVALID_TYPE_ID) {
                m_actx.state().setExpectedType(assign.m_right.get(), target);
            }
            analyzeNode(assign.m_right);
            // Остальные traversed-слоты узла (например, индексы при доступе/trust-условия) — как в
            // общем `analyzeChildren`, без повторного обхода уже разобранных left/right.
            std::vector<AstNodePtr*> remainingSlots;
            self->collectChildren(remainingSlots);
            for (AstNodePtr* child : remainingSlots) {
                if (child == nullptr || !*child) {
                    continue;
                }
                if (child->get() == assign.m_left.get() || child->get() == assign.m_right.get()) {
                    continue;
                }
                analyzeNode(*child);
            }
            analyzeNodeTail(self);
            return;
        }
    }
    doTraverse(self, consumed);
}

void NameResolutionPass::doBranch(AstNodePtr& self, bool) {
    // Ветвящиеся statement'ы (if / match) открывают вложенный скоуп НА ВРЕМЯ обхода детей:
    // маркер @_CHECK_AREA_(if/match) и локальные объявления видят область конструкта.
    // Flow-факты (DA/became-const) вычисляет CFG/dataflow-пост-проход; здесь — только
    // последовательный обход условий/паттернов и тел в собственных скоупах.
    enterScope(*self);
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()},
                                     self->kind() == ParserToken::Kind::IfStmt ? semantic::AttrCarrier::IfStatement : semantic::AttrCarrier::Statement);
    if (self->kind() == ParserToken::Kind::IfStmt) {
        auto& n = static_cast<IfStmt&>(*self);
        // Init-объявления — ДО условия; вложенный else-if — отдельный IfStmt в m_else,
        // его doBranch откроет собственный вложенный скоуп (видимость как в C++).
        for (auto& init : n.m_init) {
            analyzeNode(init);
        }
        if (n.m_cond) {
            analyzeNode(n.m_cond);
            semantic::checkConditionHasLogicalValue(m_actx, n.m_cond.get(), "if");
        }
        if (n.m_body) {
            analyzeNode(n.m_body);
        }
        if (n.m_else) {
            analyzeNode(n.m_else);
        }
    } else { // MatchingStmt
        auto& m = static_cast<MatchStmt&>(*self);
        for (auto& init : m.m_init) {
            analyzeNode(init);
        }
        if (m.m_value) {
            analyzeNode(m.m_value);
        }
        // Проход 1: паттерны (типы/значения материализуются до синтеза планов и биндингов).
        for (auto& c : m.m_cases) {
            for (auto& pattern : c.patterns) {
                AstNodePtr& p = pattern.node;
                if (!p) {
                    continue;
                }
                if (p->kind() == ParserToken::Kind::TypeName) {
                    // Тип-паттерн (`match(x){ :Int32 => ... }`): материализуем разрешённый тип
                    // для кодогена (тот рендерит паттерн без повторного резолва имени).
                    if (!m_actx.types().resolveTypeRef(*p).has_value()) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeIn, p->range(), requiredText(*p));
                    }
                } else if (p->kind() == ParserToken::Kind::MemberAccess) {
                    // Вариант-паттерн `Shape.Member`: резолвим ТИП-имя слева; сам паттерн
                    // НЕ является значением-выражением (план проверки строит analyzeMatchTypeBranches).
                    auto* b = p->as<Binary>();
                    if (b && b->m_left) {
                        analyzeNode(b->m_left);
                    }
                    const auto* li = (b && b->m_left && b->m_left->kind() == ParserToken::Kind::Ident) ? b->m_left->as<IdentName>() : nullptr;
                    const bool variantPattern = li != nullptr && li->isTypeName() && li->resolvedTypeId != INVALID_TYPE_ID &&
                                                m_actx.registry().read().store().getTypeDataAs<VariantTypeData>(li->resolvedTypeId) != nullptr;
                    if (!variantPattern) {
                        analyzeNode(p); // обычный value-паттерн (доступ к полю и т.п.)
                    }
                } else {
                    analyzeNode(p);
                }
            }
        }
        // Синтез scrutinee-временной, matcher, планов type-ветвей и биндингов — ДО тел ветвей:
        // тело ветки использует биндинг `case(x:T)` с уже суженным статическим типом.
        prepareMatchAnalysis(m);
        // Проход 2: тела ветвей — каждая в своём скоупе; биндинг виден только в теле своей ветки.
        for (auto& c : m.m_cases) {
            if (!c.body) {
                continue;
            }
            enterScope(*c.body);
            for (auto& pattern : c.patterns) {
                declareMatchBinding(pattern);
            }
            analyzeNode(c.body);
            exitScope();
        }
        if (m.m_default) {
            analyzeNode(m.m_default);
        }
    }
    exitScope();
    analyzeNodeTail(self);
}

void NameResolutionPass::doTraverse(AstNodePtr& self, bool) {
    // Реакции на сам узел нет (default partial pass) - только дети и пост-обработка.
    finishTraverse(self);
}

void NameResolutionPass::finishTraverse(AstNodePtr& self) {
    analyzeChildren(self);
    // Пост-порядковая типизация и синтетические временные ($^ / match / return).
    analyzeNodeTail(self);
}

void NameResolutionPass::doVarDecl(AstNodePtr& self, bool consumed) {
    const std::string_view name = requiredText(*self);
    const bool typeMemberDecl = m_actx.namespaces().insideTypeBody() && m_actx.namespaces().currentFunc() == nullptr;
    if (!typeMemberDecl && !name.empty() && name.front() == '.') {
        // `.x := ...` вне тела класса: dot-сигил обозначает поле/метку, а не имя переменной.
        m_actx.ctx().report(self->range(), semantic::DiagId::FieldSelectorWithoutObject,
                            "field selector '{}' requires an object ('obj{}'); implicit-this access is only available inside an instance method", name, name);
        return;
    }
    if (!consumed) {
        handleVarDecl(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::doTypeDecl(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        handleTypeDecl(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::doReturnStmt(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        handleReturnStmt(self);
    }
    finishTraverse(self);
    checkFunctionReturnValue(*self->as<JumpStmt>());
}

void NameResolutionPass::doCoroutineTransfer(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        handleCoroutineTransfer(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::doWhen(AstNodePtr& self, bool consumed) {
    semantic::checkAttrApplicability(m_actx.ctx(), {self.get()}, semantic::AttrCarrier::Statement);
    if (!consumed) {
        handleWhen(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::doIdentOrArg(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        // `$^` - псевдопеременная «результат последней операции» (read-only). Простой случай
        // переписан ПРЕ-семантически (captureLastResult); этот guard - страховка для листа,
        // который проход не покрыл (напр. `$^` в составе составного sink).
        if (self->is<IdentName>()) {
            if (tryImplicitMemberReference(self)) {
                return;
            }
            handleIdent(self);
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doArgRef(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        auto* ref = self->as<ArgRefExpr>();
        EXPECT(ref != nullptr && "doArgRef: node must be ArgRefExpr");
        if (ref->argIndex == 0) {
            // `$0` в методе экземпляра — текущий объект. Роль определяет семантика, не парсер:
            // при доступном приёмнике узел понижается до семантического SelfExpr.
            Symbol* selfSym = m_actx.namespaces().hasImplicitReceiver() ? m_actx.symbols().resolveMutable("$0") : nullptr;
            if (selfSym != nullptr) {
                auto selfExpr = std::make_shared<SelfExpr>(ParserToken::Kind::SelfExpr, "$0");
                selfExpr->setRange(self->range());
                m_actx.facts().setExprState(selfExpr.get(), selfSym->type);
                self = selfExpr;
                return;
            }
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::Semantic0Current, self->range());
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgRefUnavailable, self->range(), std::format("${}", ref->argIndex));
            m_actx.facts().setExprType(self.get(), INVALID_TYPE_ID);
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doSystemRef(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        if (self->kind() == ParserToken::Kind::LastResultRef) {
            reportResultCaptureError(self);
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystemRefUnavailable, self->range(), requiredText(*self));
            m_actx.facts().setExprType(self.get(), INVALID_TYPE_ID);
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doSelfExpr(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        // Текущий объект: тип - из символа `$0`, объявленного в класс-скоупе метода.
        Symbol* selfSym = m_actx.namespaces().hasImplicitReceiver() ? m_actx.symbols().resolveMutable("$0") : nullptr;
        if (selfSym != nullptr) {
            m_actx.facts().setExprState(self.get(), selfSym->type);
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::Semantic0Current, self->range());
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doContextTypeValue(AstNodePtr& self, bool consumed) {
    // `:$0` — значение рантайм-дескриптора текущего объекта (`typeid(*this)`), тип — нативный
    // `:TypeInfo`. Текущий объект доступен только в теле метода (символ `$0` в класс-скоупе).
    if (!consumed) {
        if (m_actx.namespaces().hasImplicitReceiver() && m_actx.symbols().resolveMutable("$0") != nullptr) {
            const TypeId typeInfo = m_actx.ctx().readTypes().getType(type::TypeInfo);
            if (auto* arg = self->as<ContextTypeValue>(); arg != nullptr) {
                arg->resultType = QualType::fromTypeId(typeInfo);
            }
            m_actx.facts().setExprType(self.get(), typeInfo);
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::Semantic0Runtime, self->range());
        }
    }
    finishTraverse(self);
}

void NameResolutionPass::doTypeInfoRef(AstNodePtr& self, bool consumed) {
    // Значение `:MetaInfo` отражаемого типа (статика типового рефлектора). Дети отсутствуют;
    // тип выражения — нативный `:MetaInfo`.
    if (!consumed) {
        const TypeId metaInfo = m_actx.ctx().readTypes().getType(type::MetaInfo);
        if (auto* arg = self->as<TypeInfoExpr>(); arg != nullptr) {
            arg->resultType = QualType::fromTypeId(metaInfo);
        }
        m_actx.facts().setExprType(self.get(), metaInfo);
    }
    finishTraverse(self);
}

void NameResolutionPass::reportResultCaptureError(const AstNodePtr& self) {
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticPseudo, self->range());
}

void NameResolutionPass::doEmbedExpr(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        handleEmbedExpr(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::doSystemName(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystemNameLiteral, self->range());
    }
    finishTraverse(self);
}

void NameResolutionPass::doAppendStmt(AstNodePtr& self, bool consumed) {
    if (!consumed) {
        handleAppendNode(self);
    }
    finishTraverse(self);
}

void NameResolutionPass::handleVarDecl(AstNodePtr& self) {
    m_decl.analyzeVarDecl(*self->as<VarDecl>());
}

void NameResolutionPass::handleTypeDecl(AstNodePtr& self) {
    m_decl.analyzeTypeDecl(*self->as<Binary>());
}

void NameResolutionPass::handleReturnStmt(AstNodePtr& self) {
    // Помечаем return ссылкой на определение функции (для пост-условий в кодогенерации:
    // узел самодостаточен, транспилятору не нужен текущий контекст функции).
    auto& js = *self->as<JumpStmt>();
    js.m_funcDecl = m_actx.namespaces().currentFunc();
    const bool returnHasValue = js.m_value != nullptr && !isNoneMarker(js.m_value.get());
    // Целевой (ожидаемый) тип возвращаемого значения: объявленный возврат функции/лямбды —
    // цель для выражения `return` (`return make()` в `f(): T` выводит типовые параметры,
    // встречающиеся в возврате вызова, из T). Регистрируется ДО обхода выражения.
    if (js.m_funcDecl != nullptr && js.m_value != nullptr && js.m_funcDecl->m_type != nullptr) {
        if (const std::optional<TypeId> declaredReturn = declaredFunctionReturnType(m_actx, *js.m_funcDecl);
            declaredReturn.has_value() && *declaredReturn != INVALID_TYPE_ID) {
            m_actx.state().setExpectedType(js.m_value.get(), *declaredReturn);
        }
    }
    // Форма co_return vs протокол frame-типы: значение требует return_value, пустая — return_void
    // (у генератора — только пустая форма, у frame над Void — только пустая). Проверка ДО кодогена.
    if (js.m_funcDecl != nullptr && js.m_funcDecl->has_attr(m_actx.ctx().attrs(), attr::Coroutine)) {
        const TypeId frame = coroutineFrameTypeOf(*js.m_funcDecl);
        if (frame != INVALID_TYPE_ID) {
            const TypeSystem& reg = m_actx.registry();
            const bool yieldable = reg.isYieldableFrameType(frame);
            const TypeId voidType = reg.read().getType(type::Void);
            const TypeId element = reg.frameResultTypeOf(frame); // frame-тип всегда даёт тип результата
            if (returnHasValue) {
                if (yieldable) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineFrameTypeProduces, js.range(),
                                                    m_actx.ctx().readTypes().printer().typeNameOf(frame));
                } else if (element == voidType) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineFrameTypeIs, js.range(),
                                                    m_actx.ctx().readTypes().printer().typeNameOf(frame));
                }
            } else if (!yieldable && element != voidType) {
                // Пустая форма требует `return_void` — он есть только у Void-специализации.
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineFrameTypeRequires, js.range(),
                                                m_actx.ctx().readTypes().printer().typeNameOf(frame));
            }
        }
    }
    // Именованный исход `name %| value %|` = return по имени функции:
    // метка обязана быть текущей функцией либо глобальной `::` (exit/проброс). Иначе ошибка.
    // Неименованный `%| value |%` = возбуждение исключения (ThrowStmt), валидно всегда.
    if (js.m_label) {
        const std::string labelText = std::string(requiredText(*js.m_label));
        if (labelText != "::") {
            const std::string fn = outcomeFuncName(js.m_funcDecl);
            if (fn.empty() || outcomeLabelName(labelText) != fn) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamedOutcome, js.m_label->range(), labelText, fn);
            }
        }
    }
}

void NameResolutionPass::checkFunctionReturnValue(const JumpStmt& jump) {
    if (!jump.m_value || jump.m_funcDecl == nullptr || !jump.m_funcDecl->m_type) {
        return;
    }
    const std::optional<TypeId> declaredReturn = declaredFunctionReturnType(m_actx, *jump.m_funcDecl);
    if (!declaredReturn.has_value() || *declaredReturn == INVALID_TYPE_ID) {
        return;
    }
    const TypeId targetId = *declaredReturn;
    const TypeReadModel& reg = m_actx.ctx().readTypes();
    const TypeId targetCanon = reg.store().desugaredTypeId(targetId);
    // `return _;`: `_` — none-литерал. Пустое значение допустимо для собственных обёрток
    // (`Optional`/`shared`/`weak`/`unique`) и как пустой возврат в `Void`; для значения — ошибка.
    if (isNoneMarker(jump.m_value.get())) {
        if (jump.m_funcDecl->has_attr(m_actx.ctx().attrs(), attr::Coroutine)) {
            return; // пустая форма корутины уже проверена протоколом frame-типа
        }
        const bool optionalTarget = isOptionalTypeId(reg, targetCanon);
        const bool voidTarget = typeGroupOf(getTypeKind(targetCanon)) == Group::kVoid;
        if (!isNoneLiteralTargetType(reg, targetCanon) && !voidTarget) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoneUnsupported, jump.m_value->range(), reg.printer().typeNameOf(targetCanon));
        }
        return;
    }
    // Target-directed литерал-массив в `return`: тип элемента берётся из объявленного возврата.
    if (jump.m_value != nullptr && jump.m_value->kind() == ParserToken::Kind::ArrayInit && reg.store().isArrayType(getUnqualifiedType(targetId))) {
        m_typer.materializeArrayLiteralForTarget(*const_cast<DictLiteralNode*>(static_cast<const DictLiteralNode*>(jump.m_value.get())), targetId);
    }
    const TypeId source = m_actx.facts().exprType(*jump.m_value);
    if (source == INVALID_TYPE_ID) {
        return; // тип значения уже диагностирован
    }
    // Объявленный тип возврата — СТРУКТУРНЫЙ Tuple, а значение — позиционный литерал `(a, b,)`:
    // типизируем его как КОРТЕЖ объявленного типа (TL-B002). Позиционная форма без префиксной
    // аннотации в позиции Tuple не должна становиться словарём; число элементов обязано совпасть
    // (иначе — явная диагностика, а не невалидный C++).
    if (reg.store().getTypeDataAs<TupleTypeData>(targetCanon) != nullptr && jump.m_value->kind() == ParserToken::Kind::DictLiteral) {
        auto& dl = *const_cast<DictLiteralNode*>(jump.m_value->as<DictLiteralNode>());
        bool positional = !dl.prefix && dl.m_type == nullptr && !dl.m_body.empty();
        std::size_t provided = 0;
        for (const auto& el : dl.m_body) {
            if (!el || !el->is<ElementMember>() || !static_cast<const ElementMember&>(*el).text().empty()) {
                positional = false;
                break;
            }
            ++provided;
        }
        if (positional) {
            const auto* td = reg.store().getTypeDataAs<TupleTypeData>(targetCanon);
            if (provided != td->elements.size()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTupleArity, dl.range(), provided, td->elements.size());
                m_actx.facts().setExprType(&dl, INVALID_TYPE_ID);
            } else {
                dl.setKind(ParserToken::Kind::Tuple);
                m_actx.facts().setExprType(&dl, targetId);
            }
            return;
        }
    }
    // Возврат элемента-`Char` (значение, не view/указатель): односимвольный строковый литерал
    // коэрцируется в символ СВОЕЙ семьи; чужая семья/размер≠1/не-литерал — явная диагностика
    // (иначе C++ получил бы `return " ";` в `char f()`). Символ-не-число: арифметики нет.
    if (typeGroupOf(targetCanon) == Group::kChars && !typeRefOf(getTypeKind(targetCanon)).has_value()) {
        const Group sg = reg.groupOf(source);
        if (sg == Group::kStrings) {
            if (is_string_literal_kind(jump.m_value->kind())) {
                const auto& lit = static_cast<const Literal&>(*jump.m_value);
                const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, reg, m_actx.ctx().target());
                if (cls.has_value()) {
                    if (reg.store().stringFamilyCodeOf(cls->element) != reg.store().stringFamilyCodeOf(targetCanon)) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, jump.m_value->range(),
                                                        reg.printer().typeNameOf(source), reg.printer().typeNameOf(targetId));
                    } else if (cls->count != 1) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharLiteral, jump.m_value->range(), cls->count,
                                                        reg.printer().typeNameOf(targetId));
                    } else {
                        const_cast<Literal&>(lit).convertedCharType = targetCanon;
                    }
                }
            } else {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, jump.m_value->range(), reg.printer().typeNameOf(source),
                                                reg.printer().typeNameOf(targetId));
            }
        } else if (sg == Group::kChars && reg.store().desugaredTypeId(source) != targetCanon) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, jump.m_value->range(), reg.printer().typeNameOf(source),
                                            reg.printer().typeNameOf(targetId));
        }
        return;
    }
    if (reg.store().getTypeDataAs<FunctionTypeData>(targetCanon) == nullptr) {
        // Референциальные/optional-конверсии и `self` → owning shared проверяются ЕДИНЫМ
        // правилом позиции (как присваивание/инициализация): иначе ошибка доходила до кодогена.
        const std::optional<RefType> srt = typeRefOf(getTypeKind(source));
        const std::optional<RefType> drt = typeRefOf(getTypeKind(targetCanon));
        const bool targetOptional = isOptionalTypeId(reg, targetCanon);
        const bool selfToShared = jump.m_value->kind() == ParserToken::Kind::SelfExpr && drt.has_value() && refOwnershipOf(*drt) == RefOwnership::kShared;
        if (srt.has_value() || drt.has_value() || targetOptional || selfToShared) {
            m_typer.checkAssignmentType(jump.m_value.get(), source, targetId, "return value");
        }
        return;
    }
    if (!functionValueTypesCompatible(reg, source, targetId)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctional, jump.m_value->range(), reg.printer().typeNameOf(source),
                                        reg.printer().typeNameOf(targetId));
    }
}

void NameResolutionPass::handleCoroutineTransfer(AstNodePtr& self) {
    // Маркер корутины в TrustLang — атрибут @[coroutine@] функции, а НЕ наличие `co_*`-операции
    // (обратно C++). await/yield вне такой функции — ошибка.
    const FuncDecl* fn = m_actx.namespaces().currentFunc();
    const bool coroutine = fn != nullptr && fn->has_attr(m_actx.ctx().attrs(), attr::Coroutine);
    const bool isYield = self->kind() == ParserToken::Kind::CoroutineYield;
    const char* what = isYield ? "yield" : "await";
    if (!coroutine) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineIs, self->range(), what);
    } else if (isYield) {
        // `co_yield` требует `yield_value` у promise frame-типы (capability `yieldable`).
        const TypeId frame = coroutineFrameTypeOf(*fn);
        if (frame != INVALID_TYPE_ID && !m_actx.registry().isYieldableFrameType(frame)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineFrameType, self->range(),
                                            m_actx.ctx().readTypes().printer().typeNameOf(frame));
        }
    }
    const bool hasValue = isYield ? (self->as<JumpStmt>()->m_value != nullptr) : (self->as<AwaitExpr>()->m_value != nullptr);
    if (!hasValue) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineRequires, self->range(), what);
    }
}

void NameResolutionPass::handleWhen(AstNodePtr& self) {
    // Комбинатор ожидания — оператор корутинной функции; типы операндов проверяются пост-порядково.
    const auto& when = *self->as<Sequence>();
    const char* what = self->kind() == ParserToken::Kind::WhenAll ? "when_all" : "when_any";
    const FuncDecl* fn = m_actx.namespaces().currentFunc();
    const bool coroutine = fn != nullptr && fn->has_attr(m_actx.ctx().attrs(), attr::Coroutine);
    if (!coroutine) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutine, self->range(), what);
    }
    if (when.m_body.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCoroutineCombinator, self->range(), what);
    }
}

bool NameResolutionPass::tryImplicitMemberReference(AstNodePtr& self) {
    if (!self || !self->is<IdentName>()) {
        return false;
    }
    const std::string name(requiredText(*self));
    if (name.empty() || name.front() == '$' || name.front() == '@' || utils::isQualifiedName(name)) {
        return false;
    }
    const TypeId current = m_actx.namespaces().currentTypeBodyId();
    if (current == INVALID_TYPE_ID) {
        return false;
    }
    // Локальная переменная/параметр/типовой параметр затеняет член (C++-модель).
    if (const Symbol* local = resolveSimple(nullptr, name); local != nullptr && local->storage == Storage::Local) {
        return false;
    }
    const TypeReadModel& read = m_actx.ctx().readTypes();
    const TypeId canon = read.store().desugaredTypeId(current);
    const bool hasField = read.store().findFieldAccess(canon, name).has_value();
    bool hasInstanceMethod = false;
    if (const std::optional<MethodRef> info = read.methods().findMethodInfo(canon, name); info.has_value() && !info->key.isStatic && !info->entries.empty()) {
        hasInstanceMethod = true;
    }
    if (!hasField && !hasInstanceMethod) {
        return false;
    }
    if (!m_actx.namespaces().hasImplicitReceiver()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticInstanceMemberWithoutReceiver, self->range(), name,
                                        std::string(read.printer().typeNameOf(canon)));
        self = std::make_shared<ErrorExpr>(std::move(self));
        return true;
    }
    if (!hasField) {
        return false; // метод-вызов (`m(args)`) разрешается штатным implicit-member-путём
    }
    // Своё поле уже разрешено символом класс-скоупа (Storage::Field): сохраняем штатный путь
    // (монотонный вывод типа поля, потоковые проверки), не подменяя его доступом через `$0`.
    if (const Symbol* own = resolveSimple(nullptr, name); own != nullptr && own->storage == Storage::Field) {
        return false;
    }
    auto selfExpr = std::make_shared<SelfExpr>(ParserToken::Kind::SelfExpr, "$0");
    selfExpr->setRange(self->range());
    auto member = std::make_shared<IdentName>(name);
    member->setRange(self->range());
    auto access = std::make_shared<Binary>(ParserToken::Kind::MemberAccess, selfExpr, member);
    access->setRange(self->range());
    m_access.analyzeAccess(*access);
    self = access;
    return true;
}

void NameResolutionPass::handleIdent(AstNodePtr& self) {
    // Квалификатор @:: foo уже раскрыт хук-ом ContextMacroExpander (в analyzeNode);
    // здесь только резолвим имя.
    lookupOrError(*self);
}

void NameResolutionPass::handleEmbedExpr(AstNodePtr& self) {
    // Опция -Wembed (default Warning): предупреждение за сам факт использования C++-вставки
    // {% ... %} независимо от имён внутри. `-Wembed=ignore` подавляет вывод. Вызывается
    // ровно один раз на узел (обход семантики), в отличие от кодогенерации (рекурсия через emitExpr).
    auto& embed = static_cast<RawText&>(*self);
    embed.embedNames.clear(); // идемпотентность повторного прогона семантики
    m_actx.ctx().report(embed.range(), semantic::DiagId::Embed, "C++ code embedding {{% ... %}} is used");
    // C++-вставка ({% ... %}): trust-имена, на которые ссылается вставка ($name/@name),
    // проверяются на доступность в таблице символов; отсутствующие - предупреждение.
    // Найденный модуль объявления СОХРАНЯЕТСЯ: кодоген конвертирует маркер в C++-имя с
    // модульной изоляцией (иначе `@x` импортированного файла дал бы короткое `c_x`).
    for (const auto& nm : utils::extractEmbedNames(embed.text())) {
        const Symbol* found = m_actx.symbols().resolve(nm);
        // Квалифицированное имя (ns::x): таблица - плоский стек скоупов, поэтому полное
        // имя не находится; проверяем по последнему сегменту (грубая проверка доступности).
        if (!found) {
            if (utils::isQualifiedName(nm)) {
                found = m_actx.symbols().resolve(utils::shortNameOf(nm));
            }
        }
        if (!found) {
            m_actx.ctx().diag().report(Severity::Warning, embed.range(), semantic::DiagId::Embed, "embed references name '{}' not declared in trust code", nm);
        }
        EmbedNameRef ref;
        ref.sigil = (!nm.empty() && nm.front() == '$') ? '$' : '@';
        const std::string_view bare = ref.sigil == '$' ? std::string_view(nm).substr(1) : std::string_view(nm);
        ref.name = stableSymbolName(bare);
        ref.module = found != nullptr && found->decl != nullptr ? found->decl->module : ModuleIndex::invalid();
        embed.embedNames.push_back(ref);
    }
}

void NameResolutionPass::handleAppendNode(AstNodePtr& self) {
    handleAppendStmt(*self->as<Binary>());
}

void NameResolutionPass::handleAppendStmt(const Binary& append) {
    // Учёт `[]=` в статическом составе словаря: `d []= v` добавляет элемент в известный набор
    // (`dictElements`) целевого словаря - чтобы статическая проверка `d.N` далее по тексту видела
    // выросший размер. LHS - простой Ident (вложенный отклонён в typeExpr); engaged `dictElements`
    // означает «словарь с известным составом».
    // Spread-merge `d []= ... dict` (RHS - Ellipsis): добавляются ВСЕ элементы словаря-
    // операнда, поэтому набор расширяется элементами операнда. Без `...` - одиночный элемент:
    // регистрируется запись с пустым именем и типом (позиционный).
    if (append.m_left && append.m_left->kind() == ParserToken::Kind::Ident) {
        if (Symbol* s = resolveSimple(append.m_left.get(), requiredText(*append.m_left))) {
            if (!s->dictElements.has_value()) {
                return; // статический состав цели неизвестен - отслеживать нечего
            }
            const AstNodeBase* rhs = append.m_right.get();
            if (rhs && rhs->kind() == ParserToken::Kind::Ellipsis) {
                const auto& ell = *rhs->as<Sequence>();
                const AstNodeBase* operand = ell.m_body.empty() ? nullptr : ell.m_body[0].get();
                if (operand && operand->kind() == ParserToken::Kind::DictLiteral) {
                    // Компиляционно известный словарь-литерал: каждый элемент - новый элемент.
                    const auto& dl = *operand->as<Sequence>();
                    for (const auto& el : dl.m_body) {
                        if (!el) {
                            continue;
                        }
                        std::string fname;
                        const AstNodeBase* val = nullptr;
                        collectionElementNameValue(el.get(), fname, val);
                        s->dictElements->push_back(DictSlot{fname, val ? m_typer.dictElementType(val) : QualType{}});
                    }
                } else if (operand && operand->kind() == ParserToken::Kind::Ident) {
                    // Словарь-переменная: переносим её известный состав.
                    // Простое имя могло быть объявлено как локальная `$x` (опция -Wsigil).
                    if (Symbol* src = resolveSimple(nullptr, requiredText(*operand))) {
                        if (isDictTypeId(m_actx.registry(), src->type.getTypeId()) && src->dictElements.has_value()) {
                            s->dictElements->insert(s->dictElements->end(), src->dictElements->begin(), src->dictElements->end());
                        }
                    }
                }
                // Прочий dict-операнд (выражение): статический состав неизвестен - не меняем.
                return;
            }
            // Одиночный элемент (не spread): регистрация записи по позиции. Для литерала тип
            // выводится, для переменной/выражения (до анализа) - Any (INVALID).
            s->dictElements->push_back(DictSlot{"", rhs ? m_typer.dictElementType(rhs) : QualType{}});
        }
    }
    return;
}

const Symbol* NameResolutionPass::lookupOrError(AstNodeBase& node) {
    const std::string name(requiredText(node));
    // `_` (None/underscore) - специальное значение, а не имя переменной: используется как
    // none-значение и как discard в swap-move `var :=: _` → std::move(var). Не резолвим.
    if (name == "_") {
        return nullptr;
    }
    const Symbol* sym = resolveSimple(&node, name);
    // Использование устаревшего объявления (`@[deprecated@]`) — предупреждение с текстом атрибута.
    if (sym != nullptr && sym->decl != nullptr && sym->decl != &node) {
        semantic::reportDeprecatedUse(m_actx.ctx(), *sym->decl, node.range());
    }
    // Параметр-пакет нельзя использовать как значение: он существует только для раскрытия
    // в C++-сигнатуре (`T... xs`) и передаётся целиком, а не поэлементно.
    if (sym && sym->type.getTypeId() != INVALID_TYPE_ID && m_actx.ctx().readTypes().store().isPackExpansionType(sym->type.getTypeId())) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeParameterPackCannot, node.range(), name);
    }
    // Trust-контракты: в пред-условии (kind=Pre) имя самой функции (возвращаемое значение)
    // ЗАПРЕЩЕНО; в пост-условии (kind=Post) - легально (это возврат). Контекст и текущая функция
    // выводятся из стека скоупов (creator), а не из отдельного состояния (см. currentTrustKind).
    if (sym && m_actx.namespaces().currentTrustKind() == PropertyKind::Pre) {
        if (const FuncDecl* f = m_actx.namespaces().currentFunc(); f && sym->decl == f) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotUseFunction, node.range(), name);
        }
    }
    // Встроенные вызываемые операции (интринсики/рантайм-символы) — известные имена: категория и
    // идентичность берутся из единого дескриптора каталога, не из текста потребителей. «undefined
    // name» для них не выдаём; идентичность материализуется на узле (`IdentName::resolvedBuiltin`).
    const std::optional<BuiltinCallableDescriptor> builtin = sym == nullptr ? builtinCallableByName(name) : std::nullopt;
    const bool isRuntime = !sym && builtin.has_value();
    TRUST_DEBUG("resolve", "name '{}' -> {}", name, sym ? "resolved" : (isRuntime ? "runtime" : "undefined"));
    // Владелец квалифицированного члена `Type::member` (статическая или явная instance-форма):
    // тип-получатель резолвится здесь (name resolution) и материализуется на узле; потребители
    // читают факт и не разбирают владельца из текста callee ([call.single-entity-and-axes]).
    TypeId qualifiedOwner = INVALID_TYPE_ID;
    std::optional<MethodRef> qualifiedStaticInfo;
    if (node.kind() == ParserToken::Kind::Ident && utils::isQualifiedName(name)) {
        const std::string_view typePart = utils::namespacePathOf(name);
        const std::string_view memberPart = utils::shortNameOf(name);
        if (!typePart.empty() && !memberPart.empty() && typePart.front() != ':') {
            if (const auto tid = m_actx.types().lookupTypeName(typePart); tid.has_value() && *tid != INVALID_TYPE_ID) {
                qualifiedStaticInfo = m_actx.ctx().readTypes().methods().findStaticMethodInfo(*tid, memberPart);
                if (qualifiedStaticInfo.has_value() && !qualifiedStaticInfo->entries.empty()) {
                    qualifiedOwner = *tid;
                } else if (const auto inst = m_actx.ctx().readTypes().methods().findMethodInfo(*tid, memberPart); inst.has_value() && !inst->key.isStatic) {
                    qualifiedOwner = *tid;
                }
            }
        }
    }
    // Стабильная ссылка на объявление для пост-проходных flow-анализов (DA): SymbolTable
    // после обхода недоступна, а resolvedDecl переживает pop скоупов (узел AST).
    if (node.kind() == ParserToken::Kind::Ident) {
        if (auto* ident = node.as<IdentName>()) {
            if (builtin.has_value()) {
                ident->resolvedBuiltin = builtin->decl;
            }
            if (qualifiedOwner != INVALID_TYPE_ID) {
                ident->resolvedStaticOwner = qualifiedOwner;
            }
            ident->resolvedDecl = sym ? sym->decl : nullptr;
            ident->valueType = QualType{};
            // Идентификатор, обозначающий ТИП (ctor/static/enum/alias-base/имя объявления):
            // материализуем тип для кодогена (он не резолвит имя типа повторно).
            if (sym != nullptr) {
                const TypeId typeNameId = m_actx.types().typeNameOfSymbol(*sym);
                if (typeNameId != INVALID_TYPE_ID) {
                    m_actx.types().recordTypeName(node, typeNameId);
                } else {
                    // Значение: фиксируем type-state В ТОЧКЕ использования (valueType).
                    // Дальнейшее изменение inferred-типа символа ссылку не переписывает.
                    ident->valueType = sym->type;
                }
            }
        }
    }
    for (auto& hook : m_hooks) {
        hook->onResolve(node, sym);
    }
    if (!sym && !isRuntime) {
        // Неоднозначность голого имени: одноимённые экспорты/локальное объявление и импорт.
        // Разрешается квалификацией `\модуль::имя` (диагностика — на сайте использования).
        if (const std::vector<ModuleIndex>* candidates = m_actx.symbols().ambiguousModules(name); candidates != nullptr) {
            m_actx.types().reportAmbiguousName(node, name, *candidates, "name");
            return sym;
        }
        // `Type.Member` — точечный доступ к СТАТИЧЕСКОМУ члену через ИМЯ ТИПА (напр. `C.T` внутри
        // метода `C`): имя типа не является значением, но законно как LHS доступа. Материализуем
        // обозначаемый тип на идентификаторе (`IdentName::resolvedTypeId` → `isTypeName`) и НЕ выдаём
        // «undefined name» — решение о статическом члене принимает семантика доступа (§4.7).
        if (auto* ident = node.as<IdentName>()) {
            if (const auto tid = m_actx.types().lookupTypeName(name); tid.has_value() && *tid != INVALID_TYPE_ID) {
                materializeResolvedTypeId(*ident, *tid);
                return sym;
            }
            // `Type::StaticMember` (напр. `std::string::npos`) / `X::m(...)` (явная instance-форма):
            // владелец материализован выше (`resolvedStaticOwner`); здесь — тип значения статики
            // и отказ от «undefined name» (разрешение вызова выполняет CallTyper).
            if (qualifiedOwner != INVALID_TYPE_ID) {
                if (qualifiedStaticInfo.has_value() && !qualifiedStaticInfo->entries.empty()) {
                    if (const auto* fd = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(qualifiedStaticInfo->entries.front().signature);
                        fd != nullptr && fd->returnType != INVALID_TYPE_ID) {
                        ident->valueType = QualType::fromTypeId(fd->returnType);
                        m_actx.facts().setExprType(ident, fd->returnType);
                        return nullptr;
                    }
                }
                return nullptr;
            }
        }
        if (!m_usingAmbiguityReported) {
            // Член текущего типа без объекта: в экземплярном методе поле уже переписано на `$0.field`
            // (`tryImplicitMemberReference`), а метод (`m(args)`) разрешается общим implicit-member
            // путём типизации вызова — поэтому имя не диагностируется как undefined.
            const TypeId currentType = m_actx.namespaces().currentTypeBodyId();
            if (currentType != INVALID_TYPE_ID && m_actx.namespaces().hasImplicitReceiver() && !name.empty() && name.front() != '@' && name.front() != '$' &&
                name.find("::") == std::string_view::npos) {
                const TypeReadModel& reg = m_actx.ctx().readTypes();
                const TypeId curCanon = reg.store().desugaredTypeId(currentType);
                const std::optional<MethodRef> member = reg.methods().findMethodInfo(curCanon, name);
                if ((member.has_value() && !member->key.isStatic && !member->entries.empty()) || reg.store().findFieldAccess(curCanon, name).has_value()) {
                    return sym;
                }
            }
            auto* undefinedEntry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUndefined, node.range(), name);
            // Имя резолвится позиционно; объявленное ниже требует предварительного объявления (core-форма,
            // не `forward`: DSL-макрос может быть не определён/переопределён; сигнатура ещё не разобрана).
            if (undefinedEntry != nullptr && !name.empty() && name.front() != '@' && name.front() != '$' && name.find("::") == std::string_view::npos) {
                reportQualifiedNamespaceHint(m_actx, node.range(), name);
                m_actx.ctx().diag().reportNote(
                    node.range(),
                    "names are resolved positionally ('{}' must be declared before use); if it is defined later in this file, add a forward "
                    "declaration at module top level with the actual signature and a body of just an ellipsis "
                    "('name(params): Ret := ...;') before its first use",
                    name);
            }
        }
        m_usingAmbiguityReported = false;
    }
    return sym;
}

// Единый алгоритм разрешения простого имени с правилами вывода сигилов.
// Порядок для bare-имени `x`: `$x` (локальная) → `x` (глобал/параметр/объявление).
// Для `$`-имени `$x`: сначала `$x`; если нет - bare `x` (параметр/локальная без сигила): `n` и
// `$n` - одно локальное имя. При попадании на `$x` текст узла-ссылки (node) нормализуется на
// эту форму, чтобы манглинг (nameToCpp срезает `$`) совпал с объявлением.
// Квалифицированные/сигилные имена, найденные напрямую, резолвятся как есть.
// node может быть nullptr (тогда текст не меняется).
void NameResolutionPass::normalizeResolvedRef(AstNodeBase* node, const Symbol& sym) {
    if (node == nullptr || node->kind() != ParserToken::Kind::Ident) {
        return;
    }
    if (sym.decl == nullptr || !sym.decl->module.isValid() || sym.decl->module == m_actx.symbols().currentModule()) {
        return; // объявление своего модуля (в т.ч. локальное) — текст уже верен
    }
    HasText* text = node->as_text();
    if (text == nullptr || text->text() == sym.name) {
        return;
    }
    text->setTextInterned(sym.name);
    if (auto* ident = node->as<IdentName>(); ident != nullptr) {
        ident->moduleRef = sym.decl->module;
    }
}

Symbol* NameResolutionPass::resolveSimple(AstNodeBase* node, std::string_view name) {
    const bool simple = isSimpleVarName(name);
    // bare x: сначала локальная $x (при попадании - нормализуем текст узла на $x).
    if (simple) {
        const std::string sigil_name = "$" + std::string(name);
        if (Symbol* s = m_actx.symbols().resolveMutable(sigil_name)) {
            if (node && node->kind() == ParserToken::Kind::Ident) {
                HasText* text = node->as_text();
                EXPECT(text && "Ident node must carry text");
                text->setTextInterned(sigil_name);
            }
            return s;
        }
    }
    // как есть (глобальная/параметр/квалифицированная/сигилная).
    if (Symbol* s = m_actx.symbols().resolveMutable(name)) {
        if (s->decl != nullptr && s->decl->is<FuncDecl>() && m_actx.types().injectedClassNameType(name).has_value()) {
            return nullptr; // injected-class-name: конструктор не затеняет имя типа
        }
        normalizeResolvedRef(node, *s);
        return s;
    }
    // Правила вывода сигилов:
    //  - $x → локальная/параметр без сигила (n и $n - одно локальное имя).
    if (!simple && !name.empty() && name.front() == '$') {
        if (Symbol* s = m_actx.symbols().resolveMutable(name.substr(1))) {
            return s;
        }
    }
    // Fallback оператора `... = X` (using): голое имя, не найденное напрямую, ищем в
    // зарегистрированных областях имён. Для каждого префикса (от внутреннего скоупа к
    // внешнему) пробуем квалифицированное `prefix::name`; символ должен быть зарегистрирован
    // под ключом `prefix::name`. Действует только для trust-имён (simple).
    if (simple) {
        // Цели `using` резолвятся ОДНИМ проходом: от внутреннего скоупа к внешнему, внутри
        // скоупа — все цели сразу (слияние наборов перегрузок живёт в зоне резолва).
        const UsingResolveResult resolved = m_actx.symbols().names().resolveUsing(name);
        if (resolved.symbol != nullptr) {
            // Текст ссылки НОРМАЛИЗУЕТСЯ на квалифицированное имя (строковая цель): иначе кодоген
            // эмитит неквалифицированный C++-символ (`c_count` вместо `c_MyStr::c_count`).
            if (!resolved.qualifiedText.empty() && node != nullptr && node->kind() == ParserToken::Kind::Ident) {
                HasText* text = node->as_text();
                EXPECT(text != nullptr && "Ident node must carry text");
                if (text != nullptr) {
                    text->setTextInterned(resolved.qualifiedText);
                }
            }
            return resolved.symbol;
        }
        if (resolved.ambiguous) {
            m_usingAmbiguityReported = true;
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAmbiguousName, node != nullptr ? node->range() : MapperRange{}, name);
        }
    }
    // Безквалификационный доступ к СТАТИЧЕСКОМУ члену/вложенному имени текущего типа: `@::N`
    // регистрируется как `Type::N` (class-скоуп), а в теле метода доступен как `N`. Пробуем
    // квалифицировать голое имя путём текущего класса и найти символ по нему.
    if (simple && m_actx.namespaces().insideTypeBody()) {
        const std::string path = m_actx.namespaces().namespacePath();
        if (!path.empty()) {
            const std::string qualified = utils::qualifyTrustName(path, name);
            if (Symbol* s = m_actx.symbols().resolveMutable(qualified)) {
                if (s->decl != nullptr && s->decl->is<FuncDecl>() && m_actx.types().injectedClassNameType(name).has_value()) {
                    return nullptr; // injected-class-name: конструктор не затеняет имя типа
                }
                // Кодоген адресует статический член по квалифицированному имени (`C::N`).
                if (node != nullptr && node->kind() == ParserToken::Kind::Ident) {
                    HasText* text = node->as_text();
                    EXPECT(text != nullptr && "Ident node must carry text");
                    if (text != nullptr) {
                        text->setTextInterned(qualified);
                    }
                    if (auto* ident = node->as<IdentName>(); ident != nullptr && s->decl != nullptr) {
                        ident->moduleRef = s->decl->module;
                    }
                }
                return s;
            }
        }
    }
    return nullptr;
}

// Оператор `... = X` (using): RHS - область(и) имён, регистрируются как префиксы поиска
// в текущем скоупе. Возвращает true, если узел - AssignOp с левым Ellipsis (RHS как значение
// не резолвится). Формы RHS: одиночная `... = ns::name` (right = Ident), несколько
// `... = a, b` (right = CallExpr: callee=первый, args=остальные).
bool NameResolutionPass::handleUsingImport(const AstNodeBase& self) {
    if (self.kind() != ParserToken::Kind::AssignOp) {
        return false;
    }
    const auto& b = static_cast<const Binary&>(self);
    if (!b.m_left || b.m_left->kind() != ParserToken::Kind::Ellipsis || !b.m_right) {
        return false;
    }
    std::vector<const AstNodeBase*> path_nodes;
    const AstNodeBase& rhs = *b.m_right;
    if (rhs.kind() == ParserToken::Kind::CallExpr) {
        const auto& call = static_cast<const CallExpr&>(rhs);
        if (call.m_callee) {
            path_nodes.push_back(call.m_callee.get());
        }
        if (call.m_args) {
            for (const auto& arg : *call.m_args) {
                if (arg) {
                    path_nodes.push_back(arg.get());
                }
            }
        }
    } else {
        path_nodes.push_back(&rhs);
    }
    // Области поиска живут до конца текущей области видимости; `_` — не область имён.
    for (const AstNodeBase* path_node : path_nodes) {
        const std::string_view path = requiredText(*path_node);
        if (path.empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEmpty, path_node->range());
            continue;
        }
        if (path == "_") {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExtended, path_node->range());
            continue;
        }
        m_actx.symbols().aliases().recordUsing(m_actx.symbols().current(), UsingScopeRecord{m_actx.symbols().currentModule(), internText(path),
                                                                                            path_node->range(), m_actx.symbols().currentScopeRange()});
    }
    return true;
}
} // namespace trust
