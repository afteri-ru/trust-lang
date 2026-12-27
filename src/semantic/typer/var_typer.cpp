// Типизация объявлений переменных и лямбд (фасад - `ExprTyper`).
#include "semantic/core/type_materialization.hpp"
#include "types/type_read.hpp"
#include "types/type_subtype.hpp"
#include "semantic/typer/var_typer.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/type_predicates.hpp"
#include "semantic/decl/type_completeness.hpp"
#include "symbols/symbol_table.hpp"
#include "symbols/decl_binders.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/type_inference.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "semantic/ref/ref_kind.hpp"
#include "ast/token.hpp"
#include "ast/binary_op.hpp"
#include "diag/diag.hpp"
#include "diag/options.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "utils/strings.hpp"
#include <format>
#include <string>

namespace trust {

namespace {

/// Сводка value-возвратов лямбды для вывода типа возврата (L1). Обход идёт по телу лямбды,
/// но НЕ спускается во вложенный FuncDecl: его `return` принадлежит другой (вложенной) лямбде.
struct LambdaReturnScan {
    TypeId type{INVALID_TYPE_ID}; ///< первый value-возврат (identity как у выражения)
    bool sawValue{false};
    bool sawVoid{false};
    bool unknown{false};  ///< тип значения не выведен (INVALID)
    bool conflict{false}; ///< value-возвраты разных типов
    bool trusted{false};  ///< тип несёт trust-условия (авто-вывод запрещён)
};

void scanLambdaReturns(const AstNodeBase& node, AnalysisContext& actx, LambdaReturnScan& scan) {
    // Вложенная лямбда/объявление функции — отдельная область возврата.
    if (node.is<FuncDecl>()) {
        return;
    }
    if (node.kind() == ParserToken::Kind::ReturnStmt) {
        const auto& jump = static_cast<const JumpStmt&>(node);
        if (!jump.m_value) {
            scan.sawVoid = true; // `return;` — void-возврат
            return;
        }
        if (isNoneMarker(jump.m_value.get())) {
            scan.sawVoid = true; // `return _;` / пустой возврат — void-форма
            return;
        }
        const TypeId raw = actx.facts().exprType(*jump.m_value);
        if (raw == INVALID_TYPE_ID) {
            scan.unknown = true;
            return;
        }
        if (isTrustedType(raw)) {
            scan.trusted = true;
        }
        const TypeId canonical = actx.ctx().readTypes().store().desugaredTypeId(raw);
        if (!scan.sawValue) {
            scan.type = raw;
            scan.sawValue = true;
            return;
        }
        if (actx.ctx().readTypes().store().desugaredTypeId(scan.type) != canonical) {
            scan.conflict = true;
        }
        return;
    }
    for (const auto& child : node.children()) {
        if (child) {
            scanLambdaReturns(*child, actx, scan);
        }
    }
}

} // namespace

void VarTyper::typeLambdaNode(FuncDecl& f) {
    if (!f.isLambda()) {
        return;
    }
    // L1: тип возврата выводится из значений `return`, если аннотация не задана. Явная
    // аннотация — единственный источник; вывод материализуется в тот же `m_type` ([fact.owner]) с
    // inferred-битом, поэтому `buildFuncType` и кодоген не вычисляют его повторно.
    if (!f.m_type && f.body() != nullptr) {
        LambdaReturnScan scan;
        for (const auto& stmt : *f.body()) {
            if (stmt) {
                scanLambdaReturns(*stmt, m_actx, scan);
            }
        }
        if (scan.unknown) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheLambdaReturnTypeThe, f.range());
        } else if (scan.trusted) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheLambdaReturnType, f.range());
        } else if (scan.sawValue && scan.sawVoid) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheLambdaReturn, f.range());
        } else if (scan.conflict) {
            const TypeReadModel& reg = m_actx.ctx().readTypes();
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheLambda, f.range(), reg.printer().typeNameOf(scan.type));
        } else if (scan.sawValue) {
            const TypeReadModel& reg = m_actx.ctx().readTypes();
            auto annotation = std::make_shared<IdentType>(reg.printer().typeNameOf(scan.type));
            materializeResolvedTypeId(*annotation, scan.type);
            annotation->resolvedState = QualType::fromTypeId(scan.type).withInferred();
            f.m_type = std::move(annotation);
        }
    }
    TypeId functionType = m_actx.types().buildLambdaValueType(f);
    // [call.single-entity-and-axes]: лямбда — вызываемая сущность (FuncDecl) с записью `Callable` в едином реестре;
    // идентичность — `DeclId` лямбды (как `FunctionDecl` в Clang). Запись даёт верный инвариант
    // верификатора «выбранный калле-`DeclId` зарегистрирован».
    if (functionType != INVALID_TYPE_ID && f.declId().isValid() && !m_actx.registry().callables().contains(f.declId())) {
        const TypeId lambdaSig = m_actx.ctx().readTypes().store().closureSignatureOf(functionType);
        const TypeId recordSig = lambdaSig != INVALID_TYPE_ID ? lambdaSig : functionType;
        m_actx.registry().callables().add(callableOverloadOfDecl(&f, recordSig, callableParamInfo(f)));
    }
    const TypeId signatureType = m_actx.ctx().readTypes().store().closureSignatureOf(functionType);
    // Generic-лямбда: C++ выводит типовые параметры ТОЛЬКО из параметров closure-типа; параметр,
    // не встречающийся в параметрах (в т.ч. только в возврате), невыводим — явная ошибка,
    // иначе сгенерированный C++ не собрался бы молча.
    if (f.m_templateParams.has_value()) {
        // Closure-тип — именованный класс: поля захватов и default-аргументы operator() не поддержаны.
        if (f.m_captures && !f.m_captures->empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticGeneric, f.range());
        }
        if (f.m_params) {
            for (const auto& p : *f.m_params) {
                if (p && p->is<Parameter>() && p->as<Parameter>()->m_value != nullptr) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDefaultArgumentsAre, p->range());
                }
            }
        }
        const auto* signature = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(signatureType);
        std::vector<TypeId> deducible;
        if (signature != nullptr) {
            for (const TypeId paramType : signature->paramTypes) {
                collectTemplateParams(m_actx.ctx().readTypes(), paramType, deducible);
            }
        }
        for (const auto& node : *f.m_templateParams) {
            if (!node || !node->is<TemplateParam>()) {
                continue;
            }
            const std::string_view binderName = requiredText(*node);
            bool found = false;
            for (const TypeId param : deducible) {
                if (m_actx.ctx().readTypes().store().templateParamName(param) == binderName) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateParameterOf, node->range(), binderName);
            }
        }
    }
    // Полнота возвращаемого типа лямбды — тот же контракт, что у определения функции:
    // значение возвращается по значению, forward-тип из другого файла невалиден.
    if (const auto* signature = m_actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(signatureType); signature != nullptr && f.hasBody()) {
        semantic::requireCompleteValueType(m_actx, f.m_type.get(), QualType::fromTypeId(signature->returnType), f.range(), "return type of lambda");
    }
    m_actx.facts().setExprType(&f, functionType);
    f.inferredValueType = QualType::fromTypeId(functionType);
}

// Типизация объявлений переменных по трём формам: inferred / explicit / forward.
void VarTyper::typeVarDeclNode(VarDecl& v) {
    if (v.m_initializer) {
        if (rejectStatementInValuePosition(v.m_initializer.get())) {
            return;
        }
        if (v.m_type == nullptr) {
            typeInferredVarDecl(v);
        } else {
            typeExplicitVarDecl(v);
        }
    } else if (v.m_type == nullptr) {
        typeForwardVarDecl(v);
    }
    checkWithBindingCapture(v);
}

// Нетипизированная переменная (inferred): тип из типа инициализатора/последующих записей.
void VarTyper::requireInferredCompleteType(const VarDecl& v, QualType state) const {
    if (v.m_initializer == nullptr || !v.m_initializer->is<CallExpr>()) {
        return; // вывод не из вызова: объявления callee нет
    }
    const auto& call = static_cast<const CallExpr&>(*v.m_initializer);
    const AstNodeBase* calleeNode = call.m_callee.get();
    // `as<T>()` — FAULT на несовпадении kind, поэтому kind проверяется явно (callee бывает
    // строковым литералом интринсика).
    const auto* callee = (calleeNode != nullptr && calleeNode->kind() == ParserToken::Kind::Ident) ? calleeNode->as<IdentName>() : nullptr;
    const AstNodeBase* calleeDecl = (callee != nullptr) ? callee->resolvedDecl : nullptr;
    if (calleeDecl == nullptr || !calleeDecl->is<FuncDecl>()) {
        return; // метод/непрямой вызов: семантика не связывает объявление с callee
    }
    const FuncDecl& calleeFunc = *calleeDecl->as<FuncDecl>();
    if (!calleeFunc.m_type) {
        return; // тип результата без узла-аннотации проверять нечем
    }
    std::string name(v.text());
    if (!name.empty() && name.front() == '$') {
        name.erase(0, 1); // локальные имена нормализованы в '$name'; в диагностике — bare-имя
    }
    semantic::requireCompleteValueType(m_actx, calleeFunc.m_type.get(), state, v.range(), "variable '" + name + "'");
}

void VarTyper::typeInferredVarDecl(VarDecl& v) {
    QualType tstate = m_actx.facts().exprState(*v.m_initializer);
    TypeId t = tstate.getTypeId();
    if (t != INVALID_TYPE_ID) {
        // Ссылочная переменная без явного типа (`&& x := 5` / `&* u := 10` / `&? w := & x`):
        // вид ссылки - из reftype-атрибута (префиксный сигл перед именем), pointee выводится
        // из инициализатора. Если тип инициализатора УЖЕ ссылочный - он должен совпадать
        // с видом переменной (иначе - ошибка); если value - оборачиваем в вид переменной.
        const AttrPool& attrs = m_actx.ctx().attrs();
        if (const auto rid = attrs.lookup(attr::Reftype); rid.has_value() && v.has_attr(*rid)) {
            if (const auto* rargs = v.attr_args(*rid); rargs && !rargs->empty()) {
                if (const auto rk = refKindFromAttrArgs(rargs)) {
                    // Единая точка применения/проверки вида (semantic/ref/ref_kind.hpp):
                    // value -> оборачиваем; иначе - mismatch-error (текст как был).
                    // Политика синхронизации (2-й аргумент) - РЕАЛЬНЫЙ тип реестра,
                    // входит в тип (backend shared/weak). 3-й аргумент - реализация.
                    const TypeId accessPolicy = resolveAccessPolicy(m_actx.ctx(), rargs, *rk, v.range());
                    const TypeId impl = resolveImpl(m_actx.ctx(), rargs, *rk, accessPolicy, v.range());
                    const std::optional<RefType> initRefKind = typeRefOf(tstate.getTypeId());
                    if (refOwnershipOf(*rk) == RefOwnership::kWeak && initRefKind.has_value() && refOwnershipOf(*initRefKind) == RefOwnership::kShared) {
                        // Неявное понижение shared → weak в маркерном объявлении (`&? w := n`):
                        // та же диагностика и fix-it `&?n`, что в присваивании/возврате (единый владелец).
                        reportWeakFromShared(v.m_initializer.get(), m_actx.registry().printer().typeNameOf(tstate.getTypeId()));
                    } else {
                        tstate = applyDeclaredRefKind(m_actx.registry(), m_actx.ctx(), tstate, *rk, v.range(), v.text(), "deduced type", RefNameStyle::Full,
                                                      accessPolicy, impl);
                        t = tstate.getTypeId();
                    }
                }
            }
        }
        // Тип с trust-условиями (пред/пост/утверждения) НЕ может быть выведен
        // автоматически - только явная аннотация типа (`x :MyInt := ...`). Признак -
        // бит trust в TypeId (isTrustedType). См. types/MEMORY.md.
        if (isTrustedType(t)) {
            const TypeReadModel& treg = m_actx.registry();
            const std::string tn = treg.printer().typeNameOf(t);
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeCarries, v.range(), tn, v.text(), tn);
            return;
        }
        // Копирование эксклюзивного владения (unique) запрещено: владелец единственный,
        // std::unique_ptr - move-only. Создание владельца ИЗ ЗНАЧЕНИЯ (`&* u := 10`) валидно
        // (обёртка, обработано выше); перенос между существующими владельцами - только
        // swap `a :=: b` / discard `a :=: _`.
        const bool moveDiscard = v.m_initializer && v.m_initializer->is<Binary>() && isSwapOp(v.m_initializer->as<Binary>()->m_op) &&
                                 v.m_initializer->as<Binary>()->m_right && v.m_initializer->as<Binary>()->m_right->kind() == ParserToken::Kind::Ident &&
                                 requiredText(*v.m_initializer->as<Binary>()->m_right) == "_";
        if (refAxisOf(t) == RefAxis::Unique && !moveDiscard) {
            const TypeId initType = m_actx.facts().exprType(*v.m_initializer);
            if (initType != INVALID_TYPE_ID && refAxisOf(initType) == RefAxis::Unique) {
                std::string varName(v.text());
                if (!varName.empty() && varName.front() == '$') {
                    varName.erase(0, 1);
                }
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInitializeAn, v.range(), varName);
                return;
            }
        }
        // Транспилятору нужен структурный тип (кодогенерация не различает inferred).
        // Optional-маркер без явного типа: внутренний тип выводится из инициализатора,
        // итоговый тип — Optional<inner>. Инициализатор, уже являющийся Optional, даёт
        // неоднозначность (Optional<U> или Optional<Optional<U>>) — явная диагностика.
        if (v.has_attr(m_actx.ctx().attrs(), attr::Optional)) {
            if (isOptionalTypeId(m_actx.registry().read(), t)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheInnerType, v.m_initializer->range(), v.text(), v.text(),
                                                v.text());
                v.inferredType = QualType{};
                if (Symbol* s = m_actx.symbols().resolveMutable(v.text())) {
                    s->type = QualType::fromTypeId(INVALID_TYPE_ID).withInferred();
                }
                return;
            }
            const TypeId optionalId = makeOptionalType(m_actx.registry(), t);
            if (optionalId == INVALID_TYPE_ID) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMaterialize, v.range(), v.text());
                return;
            }
            t = optionalId;
            tstate = QualType::fromTypeId(optionalId);
        }
        v.inferredType = tstate.withoutInferred();
        requireInferredCompleteType(v, tstate);
        if (Symbol* s = m_actx.symbols().resolveMutable(v.text())) {
            s->type = tstate.withoutInferred();
            if (tstate.isInferred()) {
                s->type = s->type.withInferred();
            }
            if (v.has_attr(m_actx.ctx().attrs(), attr::Const)) {
                s->type = s->type.withConst();
            }
        }
    } else if (v.m_initializer->kind() != ParserToken::Kind::TypeName) {
        // Нетипизированная `x := _;` («объявить без значения», маркер `_`) - НЕ std::any
        // по умолчанию: тип выводится МОНОТОННО по последующим записям (первая запись
        // задаёт категорию; несовместимая последующая категория - Error, см. widenInferredTarget).
        // Чтение до записи проверяет CFG/dataflow-проход definite_assignment; VarDecl::inferredType заполняет
        // widenInferredTarget на первой записи (конкретный C++-тип, не std::any).
        if (isNoneMarker(v.m_initializer.get())) {
            if (Symbol* s = m_actx.symbols().resolveMutable(v.text()); s && s->storage != Storage::Local) {
                // Глобальная/модульная/статическая нетипизированная `:= _` (вне потока
                // функции): тип неоткуда вывести (нет единого «потока записей» скоупа
                // функции) - требуется явная аннотация. Ошибка блокирует конвейер до
                // кодогена; отдельного «cannot infer» не выдаём (см. finishUntypedUnderscoreDecls,
                // работающий только для Storage::Local).
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNon, v.range(), v.text(), v.text());
            } else {
                // Локальная `x := _;`: отложенный вывод. НЕ ставим Any. Символ несёт
                // Inferred на INVALID-структуре (тип заполнит первая запись); чтение до записи
                // проверяет отдельный CFG/dataflow-проход (semantic/definite_assignment).
                if (s) {
                    s->type = QualType::fromTypeId(INVALID_TYPE_ID);
                    if (v.has_attr(m_actx.ctx().attrs(), attr::Const)) {
                        s->type = s->type.withConst();
                    }
                    s->type = s->type.withInferred();
                }
                // v.inferredType остаётся INVALID; заполнит widenInferredTarget на первой
                // записи (транспилятор читает VarDecl::inferredType).
            }
        } else if (auto aid = m_actx.ctx().readTypes().findType(type_generic::Any)) {
            // Инициализатор без выводимого типа (C++-вставка `{% %}`, вызов с
            // неизвестным результатом, отрицательный литерал) - переменная по природе
            // std::any. Маркируем тип ЯВНО (Any), чтобы транспилятор НЕ угадывал тихим
            // fallback на std::any (AGENTS rule 5): INVALID у переменной с инициализатором
            // в кодогенерации - ошибка вывода. Голый `:T` сюда не попадает - это
            // невалидная запись `x := :Int32` (диагностируется в analyzeVarDecl).
            v.inferredType = QualType::fromTypeId(*aid);
            if (Symbol* s = m_actx.symbols().resolveMutable(v.text())) {
                s->type = QualType::fromTypeId(*aid);
                if (v.has_attr(m_actx.ctx().attrs(), attr::Const)) {
                    s->type = s->type.withConst();
                }
            }
        }
    }
}

// Полиморфность типа — единый предикат `typeHasVirtualMethodOf` (semantic/core/type_predicates.hpp).

// Явно-типизированная переменная: проверка сужения инициализатора в целевой тип.
void VarTyper::typeExplicitVarDecl(VarDecl& v) {
    // Явно-типизированная: проверить сужение инициализатора в целевой тип.
    auto targetOpt = m_actx.types().resolveTypeRef(*v.m_type);
    if (targetOpt.has_value()) {
        // Абстрактная контейнерная аннотация (`:Tuple`/`:Range`/`:Array` без const/ref) не имеет
        // единого C++-имени: конкретный структурный тип выводится из инициализатора (как dtype
        // тензора ниже). Фиксируем его в inferredType - кодоген эмитит конкретное имя, а не `auto`.
        if (v.m_initializer && !typeRefOf(m_actx.ctx().readTypes().store().desugaredTypeId(*targetOpt)).has_value()) {
            TypeSystem& treg = m_actx.registry();
            const TypeId targetCanon = treg.read().store().desugaredTypeId(*targetOpt);
            const TypeId initType = m_actx.facts().exprType(*v.m_initializer);
            const bool concreteMatch =
                (targetCanon == treg.read().getType(type_category::Tuple) && initType != INVALID_TYPE_ID &&
                 treg.read().store().isTypeDataKind(initType, TypeDataKind::kTuple)) ||
                (targetCanon == treg.read().getType(type_category::Range) && initType != INVALID_TYPE_ID && treg.read().store().isRangeType(initType)) ||
                (targetCanon == treg.read().getType(type::Array) && initType != INVALID_TYPE_ID && treg.read().store().isArrayType(initType)) ||
                (targetCanon == treg.read().getType(type::Vector) && initType != INVALID_TYPE_ID && treg.read().store().isVectorType(initType));
            if (concreteMatch) {
                v.inferredType = QualType::fromTypeId(initType).withoutInferred();
            }
        }
        // Литерал массива `[1,2,3,]` в типизированную Array-цель (`vector<Int32>`):
        // коэрция элемента к типу элемента цели (`std::vector<int32_t>{1,2,3}`), иначе
        // узкая разрядность литерала (int8) не сконвертируется в целевую.
        if (v.m_initializer && v.m_initializer->kind() == ParserToken::Kind::ArrayInit) {
            auto& init = static_cast<DictLiteralNode&>(*v.m_initializer);
            m_container.coerceArrayInitToTarget(init, *targetOpt);
            // `:Tensor[dims]` без dtype: конкретный тип выведен из литерала - фиксируем его в
            // символе, иначе объявление осталось бы Tensor<Any> (кодоген не может его эмитить).
            if (init.tensorType.getTypeId() != INVALID_TYPE_ID) {
                v.inferredType = init.tensorType;
                if (Symbol* ts = m_actx.symbols().resolveMutable(v.text())) {
                    ts->type = init.tensorType;
                }
            }
        }
        // `:Tensor[dims]` без dtype и инициализатор-НЕ-литерал (`:= existingTensor`): dtype
        // выводится из типа выражения; форма (если известна в обоих) обязана совпадать.
        {
            TypeSystem& reg = m_actx.registry();
            const TypeId target = *targetOpt;
            const bool targetNeedsDtype =
                reg.read().store().isTensorType(target) && reg.read().store().tensorElementType(target) == reg.read().getType(type_generic::Auto);
            if (targetNeedsDtype && v.m_initializer && v.m_initializer->kind() != ParserToken::Kind::ArrayInit) {
                const TypeId initType = m_actx.facts().exprType(*v.m_initializer);
                if (!reg.read().store().isTensorType(initType)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheTensor, v.m_initializer->range(), v.text());
                } else {
                    const auto& targetDims = reg.read().store().tensorDimensions(target);
                    const auto& initDims = reg.read().store().tensorDimensions(initType);
                    if (!targetDims.empty() && !initDims.empty() && targetDims != initDims) {
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorInitializerShape, v.m_initializer->range());
                    } else {
                        v.inferredType = QualType::fromTypeId(initType);
                        if (Symbol* ts = m_actx.symbols().resolveMutable(v.text())) {
                            ts->type = QualType::fromTypeId(initType);
                        }
                    }
                }
            }
        }
        // Полный целевой тип С УЧЁТОМ reftype: resolveTypeRef материализует квалификаторы аннотации
        // в IdentType::resolvedState, а analyzeVarDecl применяет квалификаторы узла к Symbol::type.
        // Для контракта value-vs-reference важен полный тип (Symbol::type) - иначе цель-слабая
        // ссылка выглядела бы value-типом и копирование ссылки ошибочно запрещалось.
        TypeId targetFull = *targetOpt;
        if (Symbol* ts = m_actx.symbols().resolveMutable(v.text())) {
            if (ts->type.getTypeId() != INVALID_TYPE_ID) {
                targetFull = ts->type.getTypeId();
            }
        }
        // Владеющий ресурс с deleter (@[deleter(D)@]): инициализатор - СЫРОЙ handle
        // (нативный указатель), захватываемый через adopt, а не значение/ссылка
        // совместимого вида. Смешение нативный×умный здесь законно (НЕ копирование
        // ссылки): семантика уже провалидировала вид/D в applyRefAttrs (см. REFType.md §9.2).
        // Атрибут может стоять и на переменной, и на аннотации типа.
        const AttrPool& dattrs = m_actx.ctx().attrs();
        const AstNodeAttr* typeAttr = v.m_type ? v.m_type->as_attr() : nullptr;
        const bool adopt_handle = v.has_attr(dattrs, attr::Deleter) || (typeAttr != nullptr && typeAttr->has_attr(dattrs, attr::Deleter));
        if (!adopt_handle) {
            checkAssignmentNarrowing(v.m_initializer.get(), m_actx.facts().exprType(*v.m_initializer), targetFull, v.text());
            // Константную цель нельзя присвоить неконстантной ссылке (`r : &Int32 := &^ v`).
            QualType targetState = QualType::fromTypeId(targetFull);
            if (Symbol* ts = m_actx.symbols().resolveMutable(v.text()); ts != nullptr && ts->type.isValid()) {
                targetState = ts->type;
            }
            checkConstViewAssignment(v.m_initializer.get(), m_actx.facts().exprState(*v.m_initializer), targetState, v.text());
            // Срезающая копия — значение производного ПОЛИМОРФНОГО типа копируется by-value
            // в базу: динамический тип теряется (вызываются copy/dtor базового). Диагностика `-Wslicing`;
            // безопасная замена — ссылка/указатель либо точный каст `~~>`.
            if (v.m_initializer) {
                const TypeReadModel& read = m_actx.ctx().readTypes();
                const TypeId initType = m_actx.facts().exprType(*v.m_initializer);
                const TypeId initD = (initType == INVALID_TYPE_ID) ? INVALID_TYPE_ID : read.store().desugaredTypeId(initType);
                const TypeId targetD = read.store().desugaredTypeId(targetFull);
                const bool strictSub = initD != INVALID_TYPE_ID && initD != targetD && isSubtypeOf(read, initD, targetD);
                if (strictSub && read.store().isRecordType(targetD) && !typeRefOf(initD).has_value() && !typeRefOf(targetD).has_value() &&
                    typeHasVirtualMethodOf(read, initD)) {
                    const Severity sev = m_actx.ctx().opts().get(semantic::DiagId::Slicing);
                    if (sev != Severity::Ignore) {
                        m_actx.ctx().diag().report(
                            sev, v.range(), semantic::DiagId::Slicing,
                            "copying a polymorphic value of '{}' into a by-value '{}' slices the dynamic type (the copy becomes a '{}'); "
                            "use a reference/pointer or the exact dynamic cast '~~>'",
                            m_actx.registry().printer().typeNameOf(initD), m_actx.registry().printer().typeNameOf(targetD),
                            m_actx.registry().printer().typeNameOf(targetD));
                    }
                }
            }
        }
    }
}

// Нетипизированное forward-объявление (`x := ...;`): по природе std::any.
void VarTyper::typeForwardVarDecl(VarDecl& v) {
    // Нетипизированное forward-объявление (`x := ...;`): и инициализатора, и типа нет -
    // по природе std::any. Маркируем тип ЯВНО (Any), как и для тип-less инициализаторов,
    // чтобы транспилятор единообразно эмитил `emitTypeName(inferred)` без ветки угадывания.
    if (auto aid = m_actx.ctx().readTypes().findType(type_generic::Any)) {
        v.inferredType = QualType::fromTypeId(*aid);
        if (Symbol* s = m_actx.symbols().resolveMutable(v.text())) {
            s->type = QualType::fromTypeId(*aid);
            if (v.has_attr(m_actx.ctx().attrs(), attr::Const)) {
                s->type = s->type.withConst();
            }
        }
    }
}

// Биндинг оператора `with`: ССЫЛОЧНЫЙ вид без захвата `*`/`*^` — копия ссылки без захвата →
// предупреждение. Относится к любому ссылочному виду (ref/ptr/shared/weak/unique);
// не к значению (вида ссылки нет).
void VarTyper::checkWithBindingCapture(const VarDecl& v) {
    if (!v.m_inWith || !v.m_initializer || v.m_initializer->kind() == ParserToken::Kind::RefTakeExpr) {
        return;
    }
    const TypeId it = m_actx.facts().exprType(*v.m_initializer);
    if (it == INVALID_TYPE_ID) {
        return;
    }
    const std::optional<RefType> rt = typeRefOf(it);
    if (!rt.has_value()) {
        return; // значение (не «копия ссылки»)
    }
    // -Wwith-without-capture (default: warning; управляется -W/-Wno).
    const Severity sev = m_actx.ctx().opts().get(semantic::DiagId::WithWithoutCapture);
    if (sev == Severity::Ignore) {
        return;
    }
    auto* entry = m_actx.ctx().diag().report(sev, v.range(), semantic::DiagId::WithWithoutCapture,
                                             "with binding '{}' copies a reference without capture; reference capture is not performed", v.text());
    // Fix-it `*name` — только там, где `*` применим. Для нативного `ref` `*` запрещён (см. `*`-правило):
    // `with` для него не нужен — ссылка используется напрямую.
    if (entry != nullptr && !isLvalueNativeRefKind(*rt)) {
        if (const std::optional<std::string> text = fixitTextOf(v.m_initializer.get()); text.has_value()) {
            m_actx.ctx().diag().fixit(entry, v.m_initializer->range(), "*" + *text);
        }
    }
}

} // namespace trust
