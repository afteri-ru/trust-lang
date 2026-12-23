// Анализ объявлений функций: сигнатура (проверки - semantic/func_signature_check.*), параметры,
// defaults, лямбда-захваты и шаблонные native-импорты (функции-алиасы).
// Зоны `analyzeFuncDecl` (порядок вызовов = порядок проверок). `fatal` - при ошибке объявление не
// регистрируется и дальнейшие зоны НЕ выполняются; `report-only` - объявление продолжается;
// `control` - не проверка. Реализация проверок сигнатуры - src/semantic/decl/func_signature_check.cpp.
//   Z1  системное имя                                   fatal
//   Z2  generic-операторы (не поддержаны)                fatal
//   Z3  type-set в типе возврата                        fatal
//   Z4  type-set в типе параметра                       fatal
//   Z5  форма оператора (member/free)                    fatal, вычисляет isMemberOperator
//   Z6  нативный forward без типа возврата               fatal
//   Z7  аргумент @[stack_check@]                          report-only
//   Z8  deleter/lifetime/pin на типе возврата             report-only (порядок = порядок атрибутов)
//   Z9  короткие ref-маркеры на возврате                  report-only
//   Z10 member-оператор: выход без регистрации            control
//   Z11 несколько pack-параметров / конфликт с `...`      fatal
//   Z12 форма pack-слота (trailing, объявлен, один)       fatal (ДО buildFuncType)
//   Z13 buildFuncType + типовой параметр в сигнатуре      предусловие + fatal
//   Z14 свободный оператор: пользовательский операнд     fatal
//   Z15 использование pack в типах сигнатуры             fatal
//   Z16 символ/declareOrComplete/onDeclare                регистрация
//   Z17 потоковые атрибуты @[thread@]/@[thread_safe@]     report-only (пост-тело, validateThreadAttrs)
// Порядок закреплён lit-кейсами test/lit/pipeline/diag/funcdecl/order_*.src.
#include "semantic/decl/func_decl_analyzer.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/decl/type_completeness.hpp"
#include "semantic/ref/thread_check.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/type_inference.hpp"
#include "symbols/decl_binders.hpp"
#include "symbols/symbol_table.hpp"
#include "module_api/module_resolver.hpp"
#include "types/call.hpp"
#include "types/call/method_signatures.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/ident_name.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "utils/utils.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include "semantic/diag.hpp"
#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace trust {

namespace {

void collectDefaultParamRefs(const AstNodeBase* node, const std::unordered_map<const AstNodeBase*, std::uint32_t>& slotByParam,
                             std::vector<std::uint32_t>& out) {
    if (node == nullptr) {
        return;
    }
    if (node->kind() == ParserToken::Kind::Ident) {
        const AstNodeBase* decl = node->as<IdentName>()->resolvedDecl;
        if (decl != nullptr) {
            if (const auto it = slotByParam.find(decl); it != slotByParam.end()) {
                out.push_back(it->second);
            }
        }
    }
    for (const auto& child : node->children()) {
        if (child) {
            collectDefaultParamRefs(child.get(), slotByParam, out);
        }
    }
}

bool defaultExprReferencesSelf(const AstNodeBase* node) {
    if (node == nullptr) {
        return false;
    }
    if (node->kind() == ParserToken::Kind::SelfExpr) {
        return true;
    }
    for (const auto& child : node->children()) {
        if (child && defaultExprReferencesSelf(child.get())) {
            return true;
        }
    }
    return false;
}

/// Свободный оператор над НАТИВНЫМ типом (напр. `_eq_` для `std::string`): trust-тела нет, а
/// C++-символ — сам оператор C++ (`operator==`, разрешается через ADL по операнду). true означает,
/// что объявление следует пометить НАТИВНОЙ привязкой: генерируемый C++ не содержит ни реализации,
/// ни делегатора, а вызов эмитится как C++-оператор.
bool freeOperatorHasNativeOperand(Context& ctx, TypeId func_type) {
    const auto* sig = ctx.readTypes().store().getTypeDataAs<FunctionTypeData>(func_type);
    if (sig == nullptr) {
        return false;
    }
    for (const TypeId param : sig->paramTypes) {
        const TypeId operand = ctx.readTypes().store().desugaredTypeId(boundViewOf(ctx.readTypes(), param));
        if (operand != INVALID_TYPE_ID && (ctx.readTypes().store().isNativeClassType(operand) || ctx.readTypes().store().isNativeTemplateType(operand))) {
            return true;
        }
    }
    return false;
}

} // namespace

// АЛИАС имени: `f :- g;` / `f :- ns::g;`. Имя `f` адресует НАБОР перегрузок цели; объявление-цель
// остаётся единственной идентичностью (вызовы нормализуются на него, C++-функция не эмитится).
void FuncDeclAnalyzer::analyzeNamespaceAlias(FuncDecl& func_node) {
    EXPECT(func_node.aliasKind() == AliasKind::Namespace && "analyzeNamespaceAlias requires a namespace alias");
    semantic::checkAttrApplicability(m_actx.ctx(), {&func_node}, semantic::AttrCarrier::FunctionAlias);
    // LHS — обычное имя (`a :- ns::;`): префикс алиаса без `::`, цель-область — с `::`.
    const std::string_view alias = utils::namespaceAliasName(func_node.text());
    const AstNodeBase* target_node = func_node.aliasTarget().get();
    const auto* target = target_node != nullptr && target_node->is<IdentName>() ? target_node->as<IdentName>() : nullptr;
    if (target == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceAliasRequires, func_node.range(), alias);
        return;
    }
    const std::string_view path = utils::namespaceAliasName(target->text());
    if (alias.empty() || path.empty()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceAliasRequiresBoth, func_node.range());
        return;
    }
    // Цепочка алиасов: целью служит уже привязанный namespace-алиас этого модуля (`a :- b::`).
    // Запись хранит КОНЕЧНУЮ цель (один хоп); цикл недостижим — семантика однопроходна (цель
    // объявлена до алиаса), порядок создания строго убывает.
    const NamespaceAliasRecord* aliasTarget = nullptr;
    m_actx.symbols().forEachScope([&](const Scope& scope) {
        if (aliasTarget != nullptr) {
            return;
        }
        for (const std::size_t ref : scope.aliasRefs) {
            const NamespaceAliasRecord& candidate = m_actx.symbols().aliases().aliasAt(ref);
            if (candidate.owner == m_actx.symbols().currentModule() && candidate.alias == path) {
                aliasTarget = &candidate;
                return;
            }
        }
    });
    ModuleIndex module = ModuleIndex::invalid();
    std::size_t matches = 0;
    std::string_view effectivePath = path;
    if (aliasTarget != nullptr) {
        if (alias == path) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespace, func_node.range(), alias);
            return;
        }
        // Цепочка уже схлопнута на конечную цель записи; невалидный targetModule — отложенный резолв.
        module = aliasTarget->targetModule;
        effectivePath = aliasTarget->path;
        matches = 1;
    } else {
        // Область резолвится по ВИДИМЫМ модулям: цель обязана быть ОДНОЗНАЧНОЙ (иначе неизвестно, чью
        // область подставлять). Модульная квалификация в синтаксисе не требуется.
        ModuleResolver* resolver = m_actx.ctx().moduleResolver();
        EXPECT(resolver != nullptr && "namespace alias requires a module resolver");
        for (std::size_t i = 0; i < resolver->moduleCount(); ++i) {
            if (m_actx.symbols().hasNamespaceInModule(ModuleIndex{i}, path)) {
                module = ModuleIndex{i};
                ++matches;
            }
        }
        if (matches == 0) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceNot, target->range(), path);
            return;
        }
    }
    // matches > 1: область есть в нескольких модулях — ОТЛОЖЕННЫЙ резолв (targetModule невалиден):
    // префикс раскрывается, и имя решается обычным поиском (неоднозначность ловится им же).
    const ModuleIndex deferred = ModuleIndex::invalid();
    const ModuleIndex recordModule = matches == 1 ? module : deferred;
    if (recordModule.isValid() && recordModule == m_actx.symbols().currentModule() && alias == effectivePath) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespace, func_node.range(), alias);
        return;
    }
    const NamespaceAliasRecord record{m_actx.symbols().currentModule(),     internText(alias), recordModule, internText(effectivePath),
                                      m_actx.symbols().currentScopeRange(), AliasOrigin::Local};
    if (!m_actx.symbols().aliases().recordAlias(m_actx.symbols().current(), record)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNamespaceAlias, func_node.range(), alias);
        return;
    }
}

void FuncDeclAnalyzer::analyzeNameAlias(FuncDecl& func_node) {
    EXPECT(func_node.aliasKind() == AliasKind::Name && "analyzeNameAlias requires a name alias");
    semantic::checkAttrApplicability(m_actx.ctx(), {&func_node}, semantic::AttrCarrier::FunctionAlias);
    const AstNodeBase* target_node = func_node.aliasTarget().get();
    EXPECT(target_node != nullptr && "function alias must carry its target");
    if (!target_node->is<IdentName>()) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAliasRequires, func_node.range());
        return;
    }
    const auto& target = *target_node->as<IdentName>();
    // Цель — в ТЕКУЩЕМ модуле: qualified-имя области (`ns::h`) либо простое имя. C++-имя вызова
    // берётся из выбранной перегрузки (`CallableOverload::namespacePath`), поэтому путь области
    // не требуется в узле.
    const Symbol* target_sym = m_actx.symbols().resolve(requiredText(target));
    if (target_sym == nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUndefinedName, target.range(), requiredText(target));
        return;
    }
    // Цель импортирована из другого модуля: фиксируем модуль-владельца на узле цели, чтобы кодоген
    // подтянул заголовок владельца (объявление C++-функции — у цели).
    if (target_sym->decl != nullptr && target_sym->decl->module.isValid()) {
        const_cast<IdentName&>(target).moduleRef = target_sym->decl->module;
    }
    // Алиас имени — второе имя ФУНКЦИИ или ЗНАЧЕНИЯ/КОНСТАНТЫ. Для типов используется `::-`.
    const bool valueTarget = target_sym->decl != nullptr && target_sym->decl->is<VarDecl>();
    if (target_sym->decl == nullptr || (!target_sym->decl->is<FuncDecl>() && !valueTarget)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticName, target.range(), requiredText(target));
        return;
    }
    if (target_sym->decl != nullptr && target_sym->decl->is<FuncDecl>()) {
        const auto& fn = *target_sym->decl->as<FuncDecl>();
        if (fn.m_templateParams.has_value() && !fn.m_templateParams->empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAlias, func_node.range(), fn.text());
            return;
        }
    }
    if (!m_actx.symbols().bindAlias(func_node.text(), *target_sym, func_node)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAlias, func_node.range(), func_node.text());
        return;
    }
    // Хуки видят АЛИАС как объявление: имя/диапазон/документация — узла-алиаса, тип и набор
    // перегрузок — цели (сам символ в таблице остаётся привязанным к объявлению-цели: ссылка
    // нормализуется на неё). Без уведомления имя-алиас отсутствует в SymbolIndex (LSP).
    Symbol alias_sym = *target_sym;
    alias_sym.name = stableSymbolName(func_node.text());
    alias_sym.decl = &func_node;
    for (auto& hook : m_core.hooks()) {
        hook->onDeclare(alias_sym);
    }
}

void FuncDeclAnalyzer::analyzeFuncDecl(FuncDecl& func_node) {
    switch (func_node.aliasKind()) {
    case AliasKind::None:
        break;
    case AliasKind::Name:
        analyzeNameAlias(func_node);
        return;
    case AliasKind::Namespace:
        analyzeNamespaceAlias(func_node);
        return;
    }
    // Драйверное состояние вычисляется ОДИН раз и передаётся проверкам значением.
    const bool in_type_body = m_actx.namespaces().insideTypeBody();
    // `@[dependent@]` на СВОБОДНОЙ функции помечает контракт результата (см. dependent_flow):
    // метка регистрируется по DeclId, чтобы анализ видел функции ИМПОРТИРУЕМЫХ модулей. Методы
    // типов метит владелец объявления (`applyMethodAnalyticAttrs`).
    if (!in_type_body && func_node.has_attr(m_actx.ctx().attrs(), attr::Dependent)) {
        m_actx.registry().annotations().markDependentFunction(func_node.declId());
    }
    // `@[releases@]`/`@[container@]` — атрибуты метода/типа: у свободной функции невалидны.
    if (!in_type_body && func_node.has_attr(m_actx.ctx().attrs(), attr::Releases)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReleasesNotMethod, func_node.range(), func_node.text());
    }
    if (!in_type_body && func_node.has_attr(m_actx.ctx().attrs(), attr::Container)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticContainerNotTemplate, func_node.range(), func_node.text());
    }
    // Стандартные C++-атрибуты функции/метода и параметров: единая матрица применимости.
    // Нативный импорт не порождает C++-декларации — C++-атрибуты на нём невыразимы (явная ошибка).
    const semantic::AttrCarrier func_carrier =
        func_node.isNativeImport() ? semantic::AttrCarrier::NativeImport : (in_type_body ? semantic::AttrCarrier::Method : semantic::AttrCarrier::Function);
    semantic::checkAttrApplicability(m_actx.ctx(), {&func_node}, func_carrier);
    // nodiscard на деструкторе/void-функции C++ принимает, но игнорирует (и предупреждает):
    // контракт «результат нельзя отбросить» без результата невыразим — явная ошибка.
    if (func_node.has_attr(m_actx.ctx().attrs(), attr::NoDiscard)) {
        const std::string_view name = func_node.text();
        if (!name.empty() && name.front() == '~') {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeNodiscard, func_node.range());
        } else if (func_node.m_type && (requiredText(*func_node.m_type) == "Void" || requiredText(*func_node.m_type) == "None")) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAttributeNodiscardRequires, func_node.range());
        }
    }

    // Применимость атрибутов хранения/полиморфизма и параметров — единая матрица.
    if (func_node.m_params) {
        for (const auto& pnode : *func_node.m_params) {
            if (!pnode || !pnode->is<Parameter>()) {
                continue;
            }
            const auto& param = *pnode;
            semantic::checkAttrApplicability(m_actx.ctx(), {&param}, semantic::AttrCarrier::Parameter);
            semantic::checkAttrApplicability(m_actx.ctx(), {pnode->as<Parameter>()->m_type.get()}, semantic::AttrCarrier::TypeUsage);
        }
    }

    // Ошибка сигнатуры: объявление помечается невалидным (recovery-факт прогона) — тело не
    // анализируется, имя свободной функции остаётся занятым (без каскада `undefined name`).
    const auto markInvalidSignature = [&]() {
        m_actx.state().markInvalidSignature(&func_node);
        if (in_type_body || func_node.m_isOperator) {
            return;
        }
        const std::string fname{func_node.text()};
        if (fname.empty() || m_actx.symbols().resolve(fname) != nullptr) {
            return;
        }
        Symbol invalidSym;
        invalidSym.name = stableSymbolName(fname);
        invalidSym.decl = &func_node;
        invalidSym.declaredInvalid = true;
        (void)m_actx.symbols().declare(invalidSym);
    };

    if (!semantic::validateReservedFuncName(m_actx.ctx(), func_node)) {
        markInvalidSignature();
        return;
    }
    if (!semantic::desugarTypeSetSignature(m_actx, func_node)) {
        markInvalidSignature();
        return;
    }

    // Перегружаемый оператор (системное dunder-имя: `_eq_`, `_getitem_`, ...).
    const bool isMemberOperator = func_node.m_isOperator && in_type_body;
    if (!semantic::validateOperatorForm(m_actx.ctx(), func_node, in_type_body, m_actx.namespaces().currentFunc() != nullptr)) {
        markInvalidSignature();
        return;
    }

    if (!semantic::validateNativeForwardDecl(m_actx.ctx(), func_node)) {
        markInvalidSignature();
        return;
    }
    if (!semantic::validateDelegationTarget(m_actx.ctx(), func_node)) {
        markInvalidSignature();
        return;
    }

    semantic::checkStackCheckAttr(m_actx.ctx(), func_node);
    semantic::checkCoroutineAttr(m_actx.ctx(), func_node);
    semantic::checkReturnTypeQualifiers(m_actx.ctx(), func_node);
    semantic::checkReturnRefMarkers(m_actx.ctx(), func_node);

    // Оператор-МЕТОД регистрируется анализатором ТИПА как метод типа (MethodTable::addMethod) и в
    // таблицу символов НЕ попадает: системное имя не адресуемо как значение, а резолв использования
    // member-оператора идёт по типу операнда (findMethodInfo). Свободный оператор - обычный путь
    // функции: валидация выше + регистрация в скоупе (модуль), откуда его резолвит типизация.
    if (isMemberOperator) {
        return;
    }

    const semantic::PackParamInfo pack_info = semantic::collectPackParams(func_node);
    if (!semantic::validatePackDeclCount(m_actx.ctx(), func_node, pack_info)) {
        markInvalidSignature();
        return;
    }
    if (!semantic::validatePackSlotShape(m_actx.ctx(), func_node, pack_info)) {
        markInvalidSignature();
        return;
    }
    const TypeId func_type = m_actx.types().buildFuncType(func_node);
    EXPECT(func_type != INVALID_TYPE_ID && "buildFuncType must always produce a function type");
    if (!semantic::validateTemplateParamsUsed(m_actx.types(), m_actx.registry(), m_actx.ctx(), func_node, func_type)) {
        markInvalidSignature();
        return;
    }
    if (!semantic::validateFreeOperatorOperand(m_actx.ctx(), func_node, func_type)) {
        markInvalidSignature();
        return;
    }
    // Свободный оператор над НАТИВНЫМ типом (напр. `==` для `std::string`): trust-тела нет, его
    // C++-символ задаёт сам C++ (`operator==` через ADL). Помечаем нативной привязкой — кодоген
    // не эмитит ни реализацию, ни делегатор, а вызов эмитится как C++-оператор (ADL).
    if (func_node.m_isOperator && func_node.isForwardDeclaration() && !func_node.bindsNativeCpp() && freeOperatorHasNativeOperand(m_actx.ctx(), func_type)) {
        func_node.m_bindsNativeCpp = true;
    }
    if (!semantic::validateCoroutineReturn(m_actx, func_node, func_type)) {
        markInvalidSignature();
        return;
    }
    if (!semantic::validatePackUsage(m_actx.ctx(), func_node, func_type, pack_info)) {
        markInvalidSignature();
        return;
    }
    // S1: file-private тип в сигнатуре экспортируемой функции недопустим (в TU импортёра
    // forward-decl ссылается на C++-имя из anonymous namespace).
    semantic::checkDeclarationExportVisibility(m_actx, func_type, func_node.range(), "function '" + std::string(func_node.text()) + "'");
    // Неполный (forward) тип возврата: значение передаётся как объявлено, поэтому полнота
    // обязательна в ОПРЕДЕЛЕНИИ (объявление-прототип легально; параметры - в declareFuncParams).
    if (func_node.hasBody()) {
        if (const auto* signature = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(func_type)) {
            semantic::requireCompleteValueType(m_actx, func_node.m_type.get(), QualType::fromTypeId(signature->returnType), func_node.range(),
                                               "return type of function '" + std::string(func_node.text()) + "'");
        }
    }
    registerFuncSymbol(func_node, func_type);
    checkTypeScopeExtension(func_node, func_type);
    // Тип-ключевой факт (владелец `types`): тип-операнд ПРЕДОСТАВЛЯЕТ объявленный СВОБОДНЫЙ
    // оператор. Нужен проверке интерфейсной границы (`<~ :IComparable>`/`:IEquatable`) независимо
    // от области видимости места проверки — как lookup реализаций trait/инстансов в других языках.
    // Регистрируются конкретные операнды; generic-оператор (`<T> _lt_(a:T,b:T)`) пропускается
    // (операнд — типовой параметр, конкретного типа-носителя нет).
    if (func_node.m_isOperator && op::isOperatorFunctionName(func_node.text())) {
        const TypeStore& store = m_actx.registry().read().store();
        const auto* sig = store.getTypeDataAs<FunctionTypeData>(store.desugaredTypeId(func_type));
        if (sig != nullptr) {
            for (const TypeId pt : sig->paramTypes) {
                const TypeId operand = store.desugaredTypeId(store.getPointeeType(pt));
                if (operand == INVALID_TYPE_ID || store.isTemplateParamType(operand)) {
                    continue;
                }
                m_actx.registry().methods().addTypeOperator(operand, std::string(func_node.text()));
            }
        }
    }
}

void FuncDeclAnalyzer::checkTypeScopeExtension(const FuncDecl& func_node, TypeId func_type) {
    if (func_node.m_isOperator || m_actx.namespaces().insideTypeBody()) {
        return;
    }
    const TypeReadModel& reg = m_actx.registry().read();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(func_type));
    if (fd == nullptr || fd->paramTypes.empty()) {
        return;
    }
    const TypeId recv = reg.store().desugaredTypeId(fd->paramTypes.front());
    if (recv == INVALID_TYPE_ID || reg.store().isTemplateParamType(recv)) {
        return;
    }
    const bool marked = func_node.has_attr(m_actx.ctx().attrs(), attr::Supersede);
    const std::string scopeName = typeScopeNamespaceOf(reg, recv);
    const std::string declarationScope = m_actx.namespaces().namespacePath();
    const std::string extName = scopeName.empty() ? std::string(func_node.text()) : utils::qualifyTrustName(scopeName, func_node.text());
    if (scopeName.empty() || declarationScope != scopeName) {
        if (marked) {
            const std::string declaredName =
                declarationScope.empty() ? std::string(func_node.text()) : utils::qualifyTrustName(declarationScope, func_node.text());
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSupersedeNotMember, func_node.range(), declaredName);
        }
        return;
    }
    const std::optional<MethodRef> mi = reg.methods().findMethodInfo(recv, func_node.text());
    const CallableOverload* matching = nullptr;
    if (mi.has_value() && !mi->entries.empty() && !mi->key.isStatic) {
        for (const CallableOverload& entry : mi->entries) {
            if (extensionSignatureShadowsMember(reg, func_type, entry.signature, recv)) {
                matching = &entry;
                break;
            }
        }
    }
    if (marked) {
        if (matching == nullptr) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSupersedeNoTarget, func_node.range(), extName, func_node.text(),
                                            reg.printer().typeNameOf(recv));
            return;
        }
        m_actx.ctx().report(func_node.range(), semantic::DiagId::MemberSuperseded,
                            "member '{}' of type '{}' is superseded by the type-scope extension '{}'; the extension replaces the member implementation",
                            func_node.text(), reg.printer().typeNameOf(recv), extName);
    } else if (matching != nullptr) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSupersedeAttributeRequired, func_node.range(), extName,
                                        reg.printer().typeNameOf(recv), func_node.text());
    }
}

// Z16: символ функции в текущем скоупе + уведомление хуков. Ошибки дубля/несовпадения forward-
// объявления решает ЕДИНЫЙ код SymbolTable::declareOrComplete (с binder-контекстом конкретного
// FuncDecl), поэтому повторных проверок здесь нет.
void FuncDeclAnalyzer::registerFuncSymbol(FuncDecl& func_node, TypeId func_type) {
    const std::string func_name{func_node.text()};
    Symbol sym;
    sym.name = stableSymbolName(func_name);
    sym.type = QualType::fromTypeId(func_type);
    sym.decl = &func_node;
    // [call.single-entity-and-axes]/D-C2: запись перегрузки принадлежит единому реестру `CallableRegistry`; символ хранит
    // только её `CallableId` (= `DeclId`). Метод уже зарегистрирован анализатором типа в
    // MethodTable — запись одна (тот же конструктор), повторно не перезаписываем.
    CallableOverload record = semantic::callableRecordOfFuncDecl(m_actx.ctx().attrs(), func_node, func_type);
    const CallableId callableId = record.decl;
    if (!m_actx.registry().callables().contains(callableId)) {
        m_actx.registry().callables().add(std::move(record));
    } else {
        EXPECT(m_actx.registry().callables().get(callableId).signature == record.signature &&
               "registerFuncSymbol: callable record signature differs from method registration");
    }
    sym.overloads.push_back(callableId);

    // Forward-объявление (без тела) может быть завершено последующим определением.
    switch (m_actx.symbols().declareOrComplete(sym)) {
    case DeclResult::AlreadyRegistered:
        return; // идемпотентная повторная регистрация (ромбовидный/повторный импорт)
    case DeclResult::Duplicate:
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateDeclaration, func_node.range(), func_name);
        return;
    case DeclResult::SignatureMismatch:
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefinition, func_node.range(), func_name);
        return;
    default:
        break;
    }
    TRUST_DEBUG("declare", "func '{}' depth={}", func_name, m_actx.symbols().depth());
    for (auto& hook : m_core.hooks()) {
        hook->onDeclare(sym);
    }
}

// `@[thread@]` на функции/методе — признак потокобезопасности (анализ тела — semantic/verify/
// function_attrs); здесь проверяется только применимость атрибутов объявления.
void FuncDeclAnalyzer::validateThreadAttrs(const FuncDecl& func_node) {
    checkThreadAttrApplicability(m_actx, func_node);
}

// Проверка параметров со значениями по умолчанию после анализа тела: defaults только в хвосте,
// default ссылается только на предыдущие параметры (не на self и не на параметры лямбды из C++-
// ограничения default-аргумента) и его тип совместим с типом параметра.
void FuncDeclAnalyzer::validateFuncDefaults(const FuncDecl& func_node) {
    if (!func_node.m_params) {
        return;
    }
    std::vector<const Parameter*> paramNodes;
    (void)callableParamInfo(func_node, &paramNodes);
    std::unordered_map<const AstNodeBase*, std::uint32_t> slotByParam;
    slotByParam.reserve(paramNodes.size());
    for (std::uint32_t i = 0; i < paramNodes.size(); ++i) {
        slotByParam.emplace(paramNodes[i], i);
    }
    bool sawDefault = false;
    forEachArgParam<Parameter>(func_node.m_params, [&](const Parameter& pd, std::size_t) {
        if (isVariadicParamMarker(&pd) || pd.isTypePack) {
            return;
        }
        if (!pd.m_value) {
            if (sawDefault) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticParameterWithout, pd.range(), pd.text());
            }
            return;
        }
        sawDefault = true;
        if (defaultExprReferencesSelf(pd.m_value.get())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultSelfReference, pd.m_value->range(), pd.text());
            return;
        }
        // Default может ссылаться только на ПРЕДЫДУЩИЕ параметры: факт зависимостей
        // материализуется на Parameter (кодоген строит параметризованный аксессор).
        std::vector<std::uint32_t> refs;
        collectDefaultParamRefs(pd.m_value.get(), slotByParam, refs);
        const auto ownIt = slotByParam.find(&pd);
        const std::uint32_t ownSlot = ownIt != slotByParam.end() ? ownIt->second : static_cast<std::uint32_t>(slotByParam.size());
        bool refsValid = true;
        for (const std::uint32_t ref : refs) {
            if (ref >= ownSlot) {
                refsValid = false;
                break;
            }
        }
        if (!refsValid) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultValueFor, pd.m_value->range(), pd.text());
            return;
        }
        if (func_node.isLambda() && !refs.empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultLambdaParameterReference, pd.m_value->range(), pd.text());
            return;
        }
        std::sort(refs.begin(), refs.end());
        refs.erase(std::unique(refs.begin(), refs.end()), refs.end());
        const_cast<Parameter&>(pd).defaultParamRefs = std::move(refs);
        const TypeId defaultType = m_actx.facts().exprType(*pd.m_value);
        const Symbol* param = m_actx.symbols().resolve(pd.text());
        if (param == nullptr || param->type.getTypeId() == INVALID_TYPE_ID) {
            return; // отсутствие/невалидность типа параметра уже диагностированы
        }
        if (defaultType == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDetermine, pd.m_value->range(), pd.text());
            return;
        }
        if (overloadConversionRank(m_actx.registry(), defaultType, param->type.getTypeId()) < 0) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultValue, pd.m_value->range(),
                                            m_actx.ctx().readTypes().printer().typeNameOf(defaultType), pd.text(),
                                            m_actx.ctx().readTypes().printer().typeNameOf(param->type.getTypeId()));
            return;
        }
        checkArgumentFamilyMismatchForValue(m_actx.ctx(), pd.m_value.get(), param->type.getTypeId(), ownSlot + 1, /*fromDefault=*/false);
    });
}

// Регистрация параметров в текущем (функционном) скоупе - вызывается из analyzeNode
// ВНУТРИ enterScope() скоупа функции, чтобы имена в теле функции резолвились.
void FuncDeclAnalyzer::declareFuncParams(FuncDecl& func_node) {
    if (!func_node.m_params) {
        return;
    }
    for (const auto& p : *func_node.m_params) {
        if (!p || !p->is<Parameter>()) {
            continue;
        }
        auto& pd = static_cast<Parameter&>(*p);
        if (!pd.text().empty() && pd.text().front() == '%') {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticParameter, p->range(), pd.text());
            continue;
        }
        if (utils::isCppReservedIdent(utils::encodeIdent(pd.text()))) {
            m_actx.ctx().report(p->range(), semantic::DiagId::ReservedIdentifier,
                                "parameter identifier '{}' is reserved in C++ ('__' or '_' followed by an uppercase letter); rename it", pd.text());
        }
        if (op::isSystemName(pd.text())) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSystem, p->range(), pd.text());
            // Продолжаем объявление, чтобы не давать каскад «undefined name» в теле функции.
        }
        // Граница API: короткие (символьные) маркеры в типе параметра запрещены - сигнатура
        // функции является контрактом API; используйте явный @[reftype(...)@]. Правило относится ко
        // ВСЕМ видам, имеющим короткий маркер (`&`/`&!`/`&*`/`&?`).
        if (const auto pk = refKindOfTypeNode(pd.m_type.get()); pk.has_value() && hasShortRefMarker(*pk)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticShort, pd.m_type->range());
        }
        Symbol ps;
        ps.name = stableSymbolName(std::string(pd.text()));
        TypeId ptype = INVALID_TYPE_ID;
        if (pd.m_type) {
            if (const auto resolved = m_actx.types().resolveTypeRef(*pd.m_type); resolved.has_value()) {
                ptype = *resolved;
            } else {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeNot, pd.m_type->range(), requiredText(*pd.m_type));
            }
        }
        // Квалификаторы аннотации (const/reftype/policy/impl) уже материализованы resolveTypeRef.
        QualType pstate = QualType::fromTypeId(ptype);
        if (pd.m_type && pd.m_type->kind() == ParserToken::Kind::TypeName) {
            const auto& annotation = static_cast<const IdentType&>(*pd.m_type);
            if (annotation.resolvedState.isValid()) {
                pstate = annotation.resolvedState;
            }
        }
        // Параметр-пакет: тип символа - маркер PackExpansion(T). Как значение он недопустим
        // (диагностика в lookupOrError); раскрытие в `T... xs` делает кодоген.
        if (pd.isTypePack && pstate.isValid()) {
            ptype = m_actx.registry().interner().getOrCreatePackExpansionType(pstate.getTypeId());
            pstate = pstate.withIdentity(ptype);
        }
        // Optional-параметр (`a? : T`): тип символа в теле функции — Optional<T>.
        // Ref-вид уже материализован в pstate; обёртка применяется поверх (как у VarDecl).
        if (!pd.isTypePack && pd.has_attr(m_actx.ctx().attrs(), attr::Optional) && pstate.isValid()) {
            pstate = QualType::fromTypeId(makeOptionalType(m_actx.registry(), pstate.getTypeId()));
        }
        ps.type = pstate;
        ps.decl = &pd;
        ps.storage = Storage::Local; // параметры функции - стек
        const DeclResult declareResult = m_actx.symbols().declare(ps);
        if (declareResult == DeclResult::Duplicate) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateParameter, p->range(), pd.text());
            continue;
        }
        // Неполный (forward) тип параметра допустим только за невладеющей ссылкой
        // (вид ссылки уже применён в `pstate`). Проверяется только ОПРЕДЕЛЕНИЕ: объявление
        // (C++ prototype) с неполным параметром легально, ошибка возникает при определении.
        if (!pd.isTypePack && func_node.hasBody()) {
            semantic::requireCompleteValueType(m_actx, pd.m_type.get(), pstate, pd.range(),
                                               "parameter '" + std::string(pd.text()) + "' of '" + std::string(func_node.text()) + "'");
        }
        for (auto& hook : m_core.hooks()) {
            hook->onDeclare(ps);
        }
    }
    // Value-параметры шаблона (`<N:Int32>`) видны в теле функции как compile-time ЗНАЧЕНИЯ своего
    // типа (не типы): регистрируем одноимённые символы в скоупе тела, чтобы `N` резолвилось как
    // значение. В C++-шапке такой параметр эмитится `template <int32_t N>` (decl_emit_common).
    if (func_node.m_templateParams.has_value()) {
        for (const auto& p : *func_node.m_templateParams) {
            if (!p || !p->is<TemplateParam>()) {
                continue;
            }
            const TemplateParam& binder = *p->as<TemplateParam>();
            if (!binder.isValueTemplateParam) {
                continue;
            }
            const std::optional<TypeId> valueType = semantic::valueTemplateParamType(m_actx.types(), binder);
            EXPECT(valueType.has_value() && "value template parameter must resolve to a value type");
            Symbol vs;
            vs.name = stableSymbolName(std::string(binder.text()));
            vs.type = QualType::fromTypeId(*valueType);
            vs.decl = p.get();
            vs.storage = Storage::Local;
            if (m_actx.symbols().declare(vs) == DeclResult::Duplicate) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateParameter, binder.range(), binder.text());
                continue;
            }
            for (auto& hook : m_core.hooks()) {
                hook->onDeclare(vs);
            }
        }
    }
}

// Лямбда-выражение: резолв захватов в ОБЪЁМЛЮЩЕМ скоупе (вызывается ДО enterScope лямбды).
// Захват — имя переменной: по значению (копия) или по ссылке (`[&name]`, алиас value-источника).
// Некопируемый (unique/move-only) захват (в любой форме) — ошибка (без молчаливого move).
void FuncDeclAnalyzer::analyzeLambdaCaptures(FuncDecl& func_node) {
    if (!func_node.m_captures) {
        return;
    }
    std::unordered_set<std::string> seen;
    // Параметры лямбды известны до `declareFuncParams`: конфликт имени захвата и параметра —
    // невалидный C++ (`declaration of 'x' shadows a lambda capture`), поэтому ошибка анализатора.
    std::unordered_set<std::string> paramNames;
    if (func_node.m_params) {
        for (const auto& p : *func_node.m_params) {
            if (p && p->is<Parameter>()) {
                std::string pn(requiredText(*p));
                if (!pn.empty() && pn.front() == '$') {
                    pn.erase(0, 1);
                }
                if (!pn.empty()) {
                    paramNames.insert(std::move(pn));
                }
            }
        }
    }
    const auto bareName = [](std::string name) {
        if (!name.empty() && name.front() == '$') {
            name.erase(0, 1);
        }
        return name;
    };
    for (const auto& cap : *func_node.m_captures) {
        if (!cap || !cap->is<Capture>()) {
            continue;
        }
        auto& c = static_cast<Capture&>(*cap);
        const std::string name(c.text());
        if (name.empty()) {
            continue;
        }
        // Локальные имена нормализованы в '$name' - резолвим оба варианта.
        const Symbol* s = m_actx.symbols().resolve(name);
        if (s == nullptr && name[0] != '$') {
            s = m_actx.symbols().resolve("$" + name);
        }
        if (s == nullptr) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCaptured, c.range(), name);
            continue;
        }
        if (s->decl != nullptr && s->decl->is<FuncDecl>()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCaptureFunction, c.range(), name, name);
            continue;
        }
        if (m_actx.types().typeNameOfSymbol(*s) != INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCaptureType, c.range(), name);
            continue;
        }
        // C++-лямбда захватывает только automatic-переменные; глобальные/статические имена
        // видны в теле напрямую, но в capture-списке невыразимы (иначе невалидный C++).
        if (s->storage != Storage::Local) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCaptureIn, c.range(), name);
            continue;
        }
        const std::string key = s->name.empty() ? bareName(name) : std::string(s->name);
        if (paramNames.contains(bareName(key))) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLambda, c.range(), name);
            continue;
        }
        if (!seen.insert(key).second) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDuplicateLambda, c.range(), name);
            continue;
        }
        // Эксклюзивное владение (unique/move-only) нельзя захватить по значению; по ссылке —
        // тем более (у unique нет займа/наблюдателя, REFType §15.2).
        const TypeId sourceType = s->type.getTypeId();
        if (c.isReferenceCapture()) {
            if (sourceType != INVALID_TYPE_ID && refAxisOf(sourceType) == RefAxis::Unique) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCapture, c.range(), name);
                continue;
            }
            if (sourceType != INVALID_TYPE_ID && typeRefOf(sourceType).has_value()) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCaptureSmart, c.range(), name, name);
                continue;
            }
        } else if (sourceType != INVALID_TYPE_ID && refAxisOf(sourceType) == RefAxis::Unique) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCaptureExclusive, c.range(), name);
            continue;
        }
        c.resultType = s->type;   // тип захваченной переменной (для ref-захвата — тип источника)
        c.resolvedDecl = s->decl; // стабильная ссылка для пост-проходного DA
    }
}

} // namespace trust