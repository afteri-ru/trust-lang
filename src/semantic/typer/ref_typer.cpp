// Типизация ссылочных выражений (`ExprTyper` делегирует этот класс семейств).
#include "semantic/typer/ref_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/type_inference.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "symbols/symbol_table.hpp"
#include "types/call.hpp"
#include "types/subst/template_subst.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/type/ref_operation.hpp"
#include "types/type/ref_modifiers.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <array>
#include <vector>

namespace trust {

namespace {

[[nodiscard]] bool hasValueTemplateParam(const TypeResolution& types, const FuncDecl& fn) {
    for (const TemplateParam* binder : ast::templateBindersOf(fn)) {
        if (semantic::valueTemplateParamType(types, *binder).has_value()) {
            return true;
        }
    }
    return false;
}

void setFunctionAddressResult(AnalysisContext& actx, RefMakeExpr& ref, TypeId signature) {
    const QualType pointer = actx.registry().interner().applyRefType(QualType::fromTypeId(signature), RefType::kPtr);
    ref.m_resultType = pointer;
    ref.m_lowering = RefMakeExpr::MakeLowering::kFunctionPointer;
    actx.facts().setExprState(&ref, pointer);
}

/// Символ адресуемой функции: разрешённый `FuncDecl` с непустым набором перегрузок.
/// Общий шаг явной и выведенной форм; nullptr — диагностика уже выдана.
[[nodiscard]] const Symbol* resolveFunctionAddressSymbol(AnalysisContext& actx, MapperRange range, const std::string& name, const Symbol* sym) {
    if (sym == nullptr) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUndefined, range, name);
        return nullptr;
    }
    if (sym->decl == nullptr || !sym->decl->is<FuncDecl>()) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressNotFunction, range, name);
        return nullptr;
    }
    if (sym->declaredInvalid || sym->overloads.empty()) {
        // Объявление с невалидной сигнатурой зарегистрировано как recovery-символ без перегрузок:
        // ошибка объявления уже выдана, каскадная диагностика адреса не требуется.
        return nullptr;
    }
    return sym;
}

/// Узел `FuncDecl` выбранной перегрузки по её `CallableId` (владелец — индекс `DeclId → узел`).
[[nodiscard]] const FuncDecl* callableDeclNode(AnalysisContext& actx, const Symbol& sym, CallableId id) {
    if (const AstNodeBase* node = actx.ctx().declNodes().find(id); node != nullptr && node->is<FuncDecl>()) {
        return node->as<FuncDecl>();
    }
    return sym.decl != nullptr && sym.decl->is<FuncDecl>() ? sym.decl->as<FuncDecl>() : nullptr;
}

/// Владелец статического метода (для C++-проекции адреса `C::st`, а не свободной функции).
[[nodiscard]] TypeId staticOwnerOfFunction(AnalysisContext& actx, const std::string& name, const FuncDecl& fn) {
    const TypeReadModel& read = actx.ctx().readTypes();
    const auto ownerWith = [&](TypeId type, std::string_view member) -> TypeId {
        if (type == INVALID_TYPE_ID) {
            return INVALID_TYPE_ID;
        }
        const std::optional<MethodRef> info = read.methods().findStaticMethodInfo(type, member);
        if (!info.has_value()) {
            return INVALID_TYPE_ID;
        }
        for (const CallableOverload& entry : info->entries) {
            if (entry.decl == fn.declId()) {
                return type;
            }
        }
        return INVALID_TYPE_ID;
    };
    if (utils::isQualifiedName(name)) {
        const std::string_view typePart = utils::namespacePathOf(name);
        const std::string_view memberPart = utils::shortNameOf(name);
        if (!typePart.empty() && !memberPart.empty() && typePart.front() != ':') {
            if (const auto tid = actx.types().lookupTypeName(typePart); tid.has_value() && *tid != INVALID_TYPE_ID) {
                if (const TypeId owner = ownerWith(*tid, memberPart); owner != INVALID_TYPE_ID) {
                    return owner;
                }
            }
        }
    }
    return ownerWith(actx.namespaces().currentTypeBodyId(), name);
}

struct FunctionAddressPick {
    const FuncDecl* fn = nullptr;
    TypeId signature = INVALID_TYPE_ID;
    std::vector<TypeId> deducedTemplateArgs;
    bool generic = false;
};

/// Выбор одной перегрузки адресуемой функции: конкурирующие жизнеспособные кандидаты
/// разрешаются по правилу C++ «не-шаблон предпочтительнее шаблона»; оставшаяся
/// неоднозначность — `SemanticCannotTakeTheAddress`.
[[nodiscard]] const FunctionAddressPick* pickAddressOverload(AnalysisContext& actx, MapperRange range, const std::string& name,
                                                             std::vector<FunctionAddressPick>& picks) {
    if (picks.empty()) {
        return nullptr;
    }
    if (picks.size() > 1) {
        const bool hasNonGeneric = std::any_of(picks.begin(), picks.end(), [](const FunctionAddressPick& p) { return !p.generic; });
        if (hasNonGeneric) {
            std::vector<FunctionAddressPick> filtered;
            for (const FunctionAddressPick& p : picks) {
                if (!p.generic) {
                    filtered.push_back(p);
                }
            }
            picks = std::move(filtered);
        }
    }
    if (picks.size() > 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeTheAddress, range, name);
        return nullptr;
    }
    return &picks.front();
}

/// Явная форма `&:f<:T,...>`: `IdentType` нормализуется в обычную ссылку на функцию (`IdentName`
/// с `resolvedDecl`) — HIR/кодоген/потоковые проверки видят единый вид адреса функции; явный
/// AST-список аргументов сохраняется на узле для кодогена.
void typeExplicitFunctionAddress(AnalysisContext& actx, RefMakeExpr& ref, const IdentType& typeOperand, TypeId expectedType) {
    const std::string name(requiredText(typeOperand));
    if (actx.types().lookupTypeName(name).value_or(INVALID_TYPE_ID) != INVALID_TYPE_ID) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeAddressOfType, ref.range(), name);
        return;
    }
    const Symbol* sym = actx.symbols().resolve(name);
    if (sym == nullptr) {
        // Локальная переменная хранится под `$`-сигилом; `&:` — не value-ссылка, поэтому
        // сообщаем «не функция» (SemanticFunctionAddressNotFunction), а не «undefined name».
        sym = actx.symbols().resolve("$" + name);
    }
    sym = resolveFunctionAddressSymbol(actx, ref.range(), name, sym);
    if (sym == nullptr) {
        return;
    }
    const TypeReadModel& read = actx.ctx().readTypes();
    const CallableRegistry& callables = read.callables();
    const TypeId targetSig = expectedType != INVALID_TYPE_ID ? callableSignatureOf(read, expectedType).value_or(INVALID_TYPE_ID) : INVALID_TYPE_ID;
    TypeSystem& reg = actx.registry();
    std::vector<FunctionAddressPick> picks;
    bool sawNonGeneric = false;
    bool sawGeneric = false;
    bool sawMismatch = false;
    bool hasBindFailure = false;
    semantic::ExplicitTemplateArgBinding bindFailure;
    for (const CallableId id : sym->overloads) {
        const CallableOverload* record = callables.find(id);
        if (record == nullptr || record->signature == INVALID_TYPE_ID) {
            continue;
        }
        const FuncDecl* fn = callableDeclNode(actx, *sym, id);
        if (fn == nullptr) {
            continue;
        }
        const bool generic = fn->m_templateParams.has_value();
        sawGeneric = sawGeneric || generic;
        sawNonGeneric = sawNonGeneric || !generic;
        TypeId instantiated = INVALID_TYPE_ID;
        TemplateBindings bindings;
        if (generic) {
            const semantic::ExplicitTemplateArgBinding bind = semantic::bindExplicitTemplateArgs(actx.types(), *fn, typeOperand);
            if (!bind.arityOk || !bind.resolved) {
                if (!hasBindFailure) {
                    bindFailure = bind;
                    hasBindFailure = true;
                }
                continue;
            }
            bindings = bind.bindings;
            instantiated = instantiateDeclaredSignature(TypeWriteContext{reg.read(), reg.interner()}, record->signature, bindings);
            if (instantiated == INVALID_TYPE_ID) {
                continue;
            }
        } else {
            if (typeOperand.isTemplate()) {
                continue;
            }
            instantiated = record->signature;
        }
        if (targetSig != INVALID_TYPE_ID && !functionValueTypesCompatible(read, instantiated, targetSig)) {
            sawMismatch = true;
            continue;
        }
        picks.push_back(FunctionAddressPick{fn, instantiated, {}, generic});
    }
    if (picks.empty()) {
        if (sawNonGeneric && !sawGeneric && typeOperand.isTemplate()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressNonGeneric, ref.range(), name);
        } else if (hasBindFailure) {
            (void)reportExplicitTemplateArgFailure(actx, ref.range(), name, bindFailure);
        } else if (sawMismatch) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressMismatch, ref.range(), name);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInstantiate, ref.range(), std::format("function '{}'", name));
        }
        return;
    }
    const FunctionAddressPick* pick = pickAddressOverload(actx, ref.range(), name, picks);
    if (pick == nullptr) {
        return;
    }
    auto identNode = std::make_shared<IdentName>(name);
    identNode->setRange(typeOperand.range());
    identNode->resolvedDecl = pick->fn;
    identNode->resolvedStaticOwner = staticOwnerOfFunction(actx, name, *pick->fn);
    identNode->moduleRef = typeOperand.moduleRef;
    ref.m_explicitTemplateArgs = typeOperand.templateArgs();
    ref.m_overloadCast = sym->overloads.size() > 1;
    ref.m_body[0] = std::move(identNode);
    setFunctionAddressResult(actx, ref, pick->signature);
}

/// Адрес функции-идентификатора: не-generic — прямой указатель; generic — вывод типовых
/// аргументов из целевой сигнатуры (явная форма обработана отдельно).
void typeIdentFunctionAddress(AnalysisContext& actx, RefMakeExpr& ref, IdentName& ident, TypeId expectedType) {
    const std::string name(requiredText(ident));
    const Symbol* sym = actx.symbols().resolve(name);
    sym = resolveFunctionAddressSymbol(actx, ref.range(), name, sym);
    if (sym == nullptr) {
        return;
    }
    const TypeReadModel& read = actx.ctx().readTypes();
    const CallableRegistry& callables = read.callables();
    const TypeId target = expectedType != INVALID_TYPE_ID ? callableSignatureOf(read, expectedType).value_or(INVALID_TYPE_ID) : INVALID_TYPE_ID;
    if (sym->overloads.size() > 1 && target == INVALID_TYPE_ID) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeTheAddress, ref.range(), name);
        return;
    }
    TypeSystem& reg = actx.registry();
    std::vector<FunctionAddressPick> picks;
    bool sawGeneric = false;
    bool sawValueParam = false;
    bool sawBound = false;
    bool sawDeduction = false;
    bool sawMismatch = false;
    TemplateDeduction boundDeduction;
    for (const CallableId id : sym->overloads) {
        const CallableOverload* record = callables.find(id);
        if (record == nullptr || record->signature == INVALID_TYPE_ID) {
            continue;
        }
        const FuncDecl* fn = callableDeclNode(actx, *sym, id);
        if (fn == nullptr) {
            continue;
        }
        const bool generic = fn->m_templateParams.has_value();
        if (!generic) {
            if (target != INVALID_TYPE_ID && !functionValueTypesCompatible(read, record->signature, target)) {
                sawMismatch = true;
                continue;
            }
            picks.push_back(FunctionAddressPick{fn, record->signature, {}, false});
            continue;
        }
        sawGeneric = true;
        if (hasValueTemplateParam(actx.types(), *fn)) {
            sawValueParam = true;
            continue;
        }
        if (target == INVALID_TYPE_ID) {
            continue;
        }
        TemplateDeduction deduction;
        if (!deduceTemplateBindingsFromFunctionTarget(read, record->signature, target, deduction)) {
            if (deduction.status == TemplateDeduction::Status::BoundViolation) {
                sawBound = true;
                boundDeduction = deduction;
            } else {
                sawDeduction = true;
            }
            continue;
        }
        const TypeId instantiated = substituteTemplateParams(TypeWriteContext{reg.read(), reg.interner()}, deduction.bindings, record->signature);
        if (instantiated == INVALID_TYPE_ID || !functionValueTypesCompatible(read, instantiated, target)) {
            sawMismatch = true;
            continue;
        }
        std::vector<TypeId> templateArgs;
        semantic::appendResolvedTemplateArgs(actx.types(), actx.registry(), *fn, deduction.bindings, templateArgs);
        picks.push_back(FunctionAddressPick{fn, instantiated, std::move(templateArgs), generic});
    }
    if (picks.empty()) {
        if (sawValueParam) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeThe, ref.range(), name);
        } else if (sawBound) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressBound, ref.range(), name, boundDeduction.failureDetail);
        } else if (sawDeduction) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressDeduction, ref.range(), name);
        } else if (sawMismatch) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionAddressMismatch, ref.range(), name);
        } else if (sawGeneric || target == INVALID_TYPE_ID) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeThe, ref.range(), name);
        }
        return;
    }
    const FunctionAddressPick* pick = pickAddressOverload(actx, ref.range(), name, picks);
    if (pick == nullptr) {
        return;
    }
    ident.resolvedDecl = pick->fn;
    ident.resolvedStaticOwner = staticOwnerOfFunction(actx, name, *pick->fn);
    ref.m_overloadCast = sym->overloads.size() > 1;
    if (!pick->deducedTemplateArgs.empty()) {
        ref.callResolution.setTemplateArguments(pick->deducedTemplateArgs);
    }
    setFunctionAddressResult(actx, ref, pick->signature);
}

} // namespace

void RefTyper::typeRefExpr(AstNodeBase* node, TypeId expectedType) {
    if (node->is<RefMakeExpr>()) {
        // Маркер вида в выражении ЗАДАЁТ создаваемый вид: `&? expr` — weak из shared; `& expr` —
        // заём lvalue (`dependent`, C++ `T&`); `& unique` — ошибка (монопольное владение).
        // `&*`/`&!` — маркеры объявления, в выражении не являются операторами.
        RefMakeExpr& ref = *node->as<RefMakeExpr>();
        if (ref.m_body.empty()) {
            return;
        }
        // Позиция ТИПА аннотации (`x : &*Int32`) уже разрешена `resolveRefAnnotation` и несёт
        // `m_resultType` (lowering не материализован); в expression-позиции до типизации его нет.
        if (ref.isTypeAnnotation()) {
            return;
        }
        const AstNodeBase* operand = ref.m_body[0].get();
        const std::optional<RefType> requested = ref.m_sigilKind;
        // Умный маркер (shared/weak/unique) в ВЫРАЖЕНИИ не является оператором-конструктором;
        // в выражении-операторе допустим только `&?` (weak) — остальные умные маркеры дают
        // `SemanticReferenceMarkerNotExpression` ниже. Проверка формы маркера — по оси владения.
        if (!requested.has_value() || !isSmartRefKind(*requested)) {
            const auto* typeOperand = (operand != nullptr && operand->kind() == ParserToken::Kind::TypeName) ? operand->as<IdentType>() : nullptr;
            IdentName* ident = (operand != nullptr && operand->kind() == ParserToken::Kind::Ident) ? ref.m_body[0]->as<IdentName>() : nullptr;
            // Позиция ТИПА аннотации (`r : &Int32`) уже разрешена `resolveRefAnnotation` и несёт
            // `m_resultType`; expression-узел до типизации `m_resultType` не имеет.
            if (typeOperand != nullptr && !ref.m_resultType.isValid()) {
                typeExplicitFunctionAddress(m_actx, ref, *typeOperand, expectedType);
                return;
            }
            // `& f` — адрес ФУНКЦИИ: результат — указатель на функцию (kPtr поверх функционального
            // типа). В отличие от `&? x` type-state операнда не нужен.
            if (ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>()) {
                typeIdentFunctionAddress(m_actx, ref, *ident, expectedType);
                return;
            }
        }
        TypeSystem& treg = m_actx.registry();
        // `&^ expr`/`&?^ expr` — константная цель: `^` выражен атрибутом Const
        // (applyConstFromCaret) либо m_sigilConst. Запись через неё запрещена.
        const bool constRef = ref.m_sigilConst || (ref.has_attr(m_actx.ctx().attrs(), attr::Const));
        const QualType opState = m_actx.facts().exprState(*operand);
        const TypeId opType = opState.getTypeId();
        if (opType == INVALID_TYPE_ID) {
            return;
        }
        const std::optional<RefType> rt = typeRefOf(opType);
        if (requested.has_value() && isSmartRefKind(*requested) && *requested != RefType::kWeak) {
            // Позиция ТИПА (`x : &*Int32`) имеет невалидный expr-state операнда и отсеяна выше;
            // здесь маркер применён как оператор выражения, где он не является конструктором.
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferenceMarkerNotExpression, node->range());
            return;
        }
        if (requested == RefType::kWeak) {
            const RefOperationRule rule = refOperationRule(rt, RefOperation::kObserveWeak);
            if (!rule.allowed) {
                m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(rule.diagnostic), node->range(), treg.read().printer().typeNameOf(opType));
                return;
            }
            const QualType pointee = treg.read().store().getPointeeType(opState);
            if (!pointee.isValid()) {
                return;
            }
            // Политика/замок shared-владельца наследуются: weak от синхронизированного shared
            // имеет ТОТ ЖЕ AccessShared/замок (иначе `&? x` терял политику и не конвертировался).
            const TypeId wPolicy = refAccessPolicyOf(treg.read().store(), opType);
            const TypeId wImpl = refImplOf(treg.read().store(), opType);
            QualType weak = treg.interner().applyRefType(pointee.withoutInferred(), RefType::kWeak, INVALID_TYPE_ID, wPolicy, wImpl);
            if (constRef) {
                weak = weak.withConst();
            }
            ref.m_resultType = weak; // для кодогенерации (локальные символы недоступны)
            ref.m_lowering = RefMakeExpr::MakeLowering::kWeak;
            m_actx.facts().setExprState(node, weak);
            return;
        }
        const RefOperationRule addrRule = refOperationRule(rt, RefOperation::kAddressOfLvalue);
        const RefOperationRule bindRule = refOperationRule(rt, RefOperation::kBindMutableRef);
        if (!addrRule.allowed || (!constRef && !bindRule.allowed)) {
            const RefOpDiagnostic diagnostic = !addrRule.allowed ? addrRule.diagnostic : bindRule.diagnostic;
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(diagnostic), node->range());
            return;
        }
        EXPECT(addrRule.lowering == RefOpLowering::kMakeReference && "allowed address-of cell must prescribe a lowering");
        // `& value` / `& shared` / `& dependent` -> ЗАВИСИМАЯ ссылка (borrow, C++ `T&`): результат
        // становится представлением, зависимым от источника (инвалидация при мутации/перемещении).
        if (!constRef && opState.isConst()) {
            // Неконстантную ссылку на иммутабельное значение получить нельзя: цель read-only.
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(RefOpDiagnostic::kBindMutableRefToConst), node->range());
            return;
        }
        const QualType pointee = treg.read().store().getPointeeType(opState);
        const QualType borrowBase = (pointee.isValid() && rt.has_value() && isViewRefKind(*rt)) ? pointee.withoutInferred() : opState.withoutInferred();
        QualType dep = treg.interner().applyRefType(borrowBase, RefType::kRef);
        if (constRef) {
            dep = dep.withConst();
        }
        ref.m_resultType = dep; // для кодогенерации (локальные символы недоступны)
        ref.m_lowering = RefMakeExpr::MakeLowering::kReference;
        m_actx.facts().setExprState(node, dep);
        return;
    }
    if (node->is<RefTakeExpr>()) {
        // `*ref` / `*^ref` (take): разыменование ссылочного операнда - прямой доступ к данным
        // (семантика std::reference_wrapper). Результат - тип pointee. Вид ссылки операнда
        // сохраняется в RefTakeExpr::m_opRefKind для кодогенерации (транспилятору локальные
        // символы недоступны): shared/weak → *(trust::lock(ref)), unique/ptr → *ref.
        // Операнд - единственный ребёнок RefTakeExpr (m_body[0]).
        RefTakeExpr& ref = *node->as<RefTakeExpr>();
        if (ref.m_body.empty()) {
            return;
        }
        const AstNodeBase* operand = ref.m_body[0].get();
        TypeSystem& treg = m_actx.registry();
        const QualType opState = m_actx.facts().exprState(*operand);
        const TypeId opType = opState.getTypeId();
        if (opType == INVALID_TYPE_ID) {
            return;
        }
        const std::optional<RefType> rt = typeRefOf(opType);
        // `*opt` — проверенное снятие значения из встроенного `Optional<T>` (значение ИЛИ `_`):
        // результат — payload `T` (read-only `*^opt` → `const T&`). Пустой optional — fail-closed
        // исключение (не UB), семантика зеркалит `.value()`. Единственный путь извлечения без
        // sentinel/дефолта (TL-003): `Optional` не разыменовывается как ссылка.
        if (isOptionalTypeId(treg.read(), opType)) {
            const TypeId payload = optionalInnerTypeOf(treg.read(), opType);
            if (payload != INVALID_TYPE_ID) {
                const bool constRef = ref.has_attr(m_actx.ctx().attrs(), attr::Const);
                ref.m_lowering = RefTakeExpr::TakeLowering::OptionalUnwrap;
                QualType result = QualType::fromTypeId(payload).withoutInferred();
                if (constRef) {
                    result = result.withConst();
                }
                m_actx.facts().setExprState(node, result);
            }
            return;
        }
        const RefOperationRule derefRule = refOperationRule(rt, RefOperation::kDeref);
        // `ref<shared<T>>`/`ref<weak<T>>`/`ref<unique<T>>`/`ref<ptr<T>>` (цепочка ref-видов):
        // `*` снимает ОДИН уровень — разыменовывает ВНУТРЕННИЙ ссылочный вид (shared → lock,
        // weak → upgrade, unique/ptr → checked_deref). Нативная `ref<T>` сама адресует объект
        // (доступ напрямую), поэтому `*` запрещён только когда pointee — НЕ ссылочный вид.
        RefOperationRule effectiveRule = derefRule;
        std::optional<RefType> effectiveKind = rt;
        QualType derefSource = opState;
        TypeId policySourceType = opType;
        if (!derefRule.allowed && rt.has_value() && *rt == RefType::kRef) {
            const QualType inner = treg.read().store().getPointeeType(opState);
            const std::optional<RefType> innerKind = inner.isValid() ? typeRefOf(inner.getTypeId()) : std::nullopt;
            const bool peelable = innerKind.has_value() && (*innerKind == RefType::kShared || *innerKind == RefType::kWeak || *innerKind == RefType::kUnique ||
                                                            *innerKind == RefType::kPtr);
            if (peelable) {
                const RefOperationRule innerRule = refOperationRule(*innerKind, RefOperation::kDeref);
                if (innerRule.allowed) {
                    effectiveRule = innerRule;
                    effectiveKind = innerKind;
                    derefSource = inner;
                    policySourceType = inner.getTypeId();
                }
            }
        }
        // Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`): разыменование НЕ нужно и НЕ допускается —
        // ссылка уже адресует объект, доступ к данным идёт напрямую (`r`, `r.field`). Fail-closed: явная
        // ошибка вместо бессмысленного no-op `*` (ячейка таблицы `kDeref × kRef`).
        if (!effectiveRule.allowed && effectiveRule.diagnostic == RefOpDiagnostic::kNativeRefDeref) {
            const QualType pointee = treg.read().store().getPointeeType(opState);
            const bool nested_ref_kind = pointee.isValid() && typeRefOf(pointee.getTypeId()).has_value();
            auto* entry = m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(effectiveRule.diagnostic), node->range());
            // Fix-it «убрать *» валиден только для `ref<T>`, где доступ идёт напрямую; для
            // `ref<shared<T>>`/`ref<ptr<T>>` удаление `*` не даёт доступа к pointee — не предлагаем.
            if (!nested_ref_kind && entry != nullptr && operand != nullptr && !node->range().isInvalid() && !operand->range().isInvalid()) {
                m_actx.ctx().diag().fixit(entry, MapperRange{node->range().begin, operand->range().begin}, "");
            }
            // Ошибка уже диагностирована: НЕ публикуем pointee-тип (иначе зависимый member access
            // выдаёт вторую противоречивую диагностику). Результат остаётся невалидным.
            m_actx.facts().setExprState(node, QualType{});
            return;
        }
        if (effectiveRule.allowed) {
            // Разименование ССЫЛКИ — встроенный deref (приоритетнее пользовательского `*`):
            // `isUserOperatorType` разворачивает `shared<Class>` к целевому классу, и без этого
            // приоритета `*ref` на shared-ссылке на класс ошибочно искал бы оператор класса.
            ref.m_opRefKind = effectiveKind; // для прочих потребителей (dependent-checker)
            // Lowering доступа решает АНАЛИЗАТОР по таблице (кодоген — буквальный перевод по m_lowering).
            switch (effectiveRule.lowering) {
            case RefOpLowering::kUniqueDirect: {
                ref.m_lowering = RefTakeExpr::TakeLowering::UniqueDirect;
                break;
            }
            case RefOpLowering::kSharedLocked:
                ref.m_lowering = RefTakeExpr::TakeLowering::SharedLocked;
                break;
            case RefOpLowering::kWeakUpgrade:
                // `*w` — UPGRADE слабой ссылки во владеющую `shared` (снять один уровень ссылки):
                // результат — shared<PoT> на тот же объект (идентичность сохранена). `**w` далее —
                // разыменование полученного shared.
                ref.m_lowering = RefTakeExpr::TakeLowering::WeakUpgrade;
                break;
            case RefOpLowering::kDirect:
                // `ptr`: `trust::checked_deref(op)` → pointee. Для вложенного `ptr<ptr<T>>` pointee
                // узла — уже `ptr<T>`: второй уровень снимается тем же `kDirect`.
                ref.m_lowering = RefTakeExpr::TakeLowering::Direct;
                break;
            default:
                FAULT("table deref lowering {} is not a deref form for RefType {}", static_cast<int>(effectiveRule.lowering),
                      effectiveKind.has_value() ? refTypeName(*effectiveKind) : std::string_view("value"));
            }
            const QualType pointee = treg.read().store().getPointeeType(derefSource);
            if (pointee.isValid()) {
                QualType result = pointee.withoutInferred();
                if (effectiveRule.lowering == RefOpLowering::kWeakUpgrade) {
                    // `*w` → владеющая shared-ссылка (upgrade). Политика доступа наследуется от weak:
                    // синхронизированная weak даёт `AccessShared<T,P>` (тот же control block).
                    const TypeId wPolicy = refAccessPolicyOf(treg.read().store(), policySourceType);
                    const TypeId wImpl = refImplOf(treg.read().store(), policySourceType);
                    result = treg.interner().applyRefType(pointee.withoutInferred(), RefType::kShared, INVALID_TYPE_ID, wPolicy, wImpl);
                }
                if (const auto* attrNode = node->as_attr(); attrNode != nullptr && attrNode->has_attr(m_actx.ctx().attrs(), attr::Const)) {
                    result = result.withConst();
                }
                m_actx.facts().setExprState(node, result);
            }
        } else if (semantic::isUserOperatorType(treg, opType)) {
            // Пользовательский operator* на VALUE-классе (record/native/native-template): `*it`
            // -> C++ `(*it)`. Для ссылки `*` — встроенный deref (ветка выше).
            if (const auto* attrNode = node->as_attr(); attrNode != nullptr && attrNode->has_attr(m_actx.ctx().attrs(), attr::Const)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRead, node->range());
                return;
            }
            const std::array<CallArgSite, 1> sites{CallArgSite{opType, ref.m_body.empty() ? nullptr : ref.m_body.front().get(), INVALID_TYPE_ID}};
            const auto resolved =
                semantic::resolveUserOperator(m_actx, "*", op::Arity::kUnary, sites, /*declaredRaw=*/nullptr, /*postfix=*/false, node->range());
            if (!resolved.has_value()) {
                return;
            }
            ref.m_lowering = RefTakeExpr::TakeLowering::UserOperator;
            const FinalizedCall finalized = semantic::finishUserOperator(
                m_actx, ref, *resolved, [this](DictLiteralNode& lit, TypeId target) { m_core.typer().coerceArrayInitToTarget(lit, target); });
            if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                m_actx.facts().setExprState(node, QualType{});
                return;
            }
            m_actx.facts().setExprState(node, QualType::fromTypeId(finalized.returnType).withoutInferred());
            return;
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(derefRule.diagnostic), node->range(), treg.read().printer().typeNameOf(opType));
        }
        // -Wnative-ref: разименование нативной (сырой) ссылки/указателя (`*` - общий оператор
        // для всех видов, но для нативных выводится диагностика о его использовании).
        if (rt == RefType::kPtr) {
            m_actx.ctx().report(node->range(), semantic::DiagId::NativeRef, "native (raw) C++ dereference operator is used");
        }
        return;
    }
}

} // namespace trust
