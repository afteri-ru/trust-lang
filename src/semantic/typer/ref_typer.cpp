// Типизация ссылочных выражений (`ExprTyper` делегирует этот класс семейств).
#include "semantic/typer/ref_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/typer/type_inference.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/type/ref_operation.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/names.hpp"
#include <array>

namespace trust {

void RefTyper::typeRefExpr(AstNodeBase* node) {
    if (node->is<RefMakeExpr>()) {
        // Маркер вида в выражении ЗАДАЁТ создаваемый вид: `&? expr` — weak из shared; `& expr` —
        // заём lvalue (`dependent`, C++ `T&`); `& unique` — ошибка (монопольное владение).
        // `&*`/`&!` — маркеры объявления, в выражении не являются операторами.
        RefMakeExpr& ref = *node->as<RefMakeExpr>();
        if (ref.m_body.empty()) {
            return;
        }
        const AstNodeBase* operand = ref.m_body[0].get();
        const RefType requested = ref.m_sigilKind;
        if (requested != RefType::kWeak && requested != RefType::kShared && requested != RefType::kUnique) {
            // `& f` — адрес ФУНКЦИИ: результат — указатель на функцию (kPtr поверх функционального
            // типа объявления). В отличие от `&? x` type-state операнда не нужен.
            if (const auto* ident = (operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
                ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>()) {
                const auto& fn = *ident->resolvedDecl->as<FuncDecl>();
                if (fn.m_templateParams.has_value()) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeThe, node->range(), requiredText(*ident));
                    return;
                }
                if (const Symbol* sym = m_actx.symbols().resolve(requiredText(*ident)); sym != nullptr && sym->overloads.size() > 1) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotTakeTheAddress, node->range(), requiredText(*ident));
                    return;
                }
                const TypeId funcType = m_actx.types().buildFuncType(fn);
                if (funcType == INVALID_TYPE_ID) {
                    return;
                }
                const QualType fnPtr = m_actx.registry().interner().applyRefType(QualType::fromTypeId(funcType), RefType::kPtr);
                ref.m_resultType = fnPtr;
                ref.m_lowering = RefMakeExpr::MakeLowering::kFunctionPointer;
                m_actx.facts().setExprState(node, fnPtr);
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
        const RefType rt = typeRefOf(opType);
        if (requested == RefType::kShared || requested == RefType::kUnique) {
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
            const auto* srd = treg.read().store().getTypeDataAs<RefTypeData>(opType);
            const TypeId wPolicy = srd != nullptr ? srd->accessPolicyType : INVALID_TYPE_ID;
            const TypeId wImpl = srd != nullptr ? srd->implType : INVALID_TYPE_ID;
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
        EXPECT(addrRule.lowering == RefOpLowering::kMakeDependent && "allowed address-of cell must prescribe a lowering");
        // `& value` / `& shared` / `& dependent` -> ЗАВИСИМАЯ ссылка (borrow, C++ `T&`): результат
        // становится представлением, зависимым от источника (инвалидация при мутации/перемещении).
        if (!constRef && opState.isConst()) {
            // Неконстантную ссылку на иммутабельное значение получить нельзя: цель read-only.
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(RefOpDiagnostic::kBindMutableRefToConst), node->range());
            return;
        }
        const QualType pointee = treg.read().store().getPointeeType(opState);
        const QualType borrowBase = (pointee.isValid() && isViewRefKind(rt)) ? pointee.withoutInferred() : opState.withoutInferred();
        QualType dep = treg.interner().applyRefType(borrowBase, RefType::kDependent);
        if (constRef) {
            dep = dep.withConst();
        }
        ref.m_resultType = dep; // для кодогенерации (локальные символы недоступны)
        ref.m_lowering = RefMakeExpr::MakeLowering::kDependent;
        m_actx.facts().setExprState(node, dep);
        return;
    }
    if (node->is<RefTakeExpr>()) {
        // `*ref` / `*^ref` (take): разыменование ссылочного операнда - прямой доступ к данным
        // (семантика std::reference_wrapper). Результат - тип pointee. Вид ссылки операнда
        // сохраняется в RefTakeExpr::m_opRefKind для кодогенерации (транспилятору локальные
        // символы недоступны): shared/weak → *(ref.lock()), unique/ptr → *ref.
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
        const RefType rt = typeRefOf(opType);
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
        // Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`): разыменование НЕ нужно и НЕ допускается —
        // ссылка уже адресует объект, доступ к данным идёт напрямую (`r`, `r.field`). Fail-closed: явная
        // ошибка вместо бессмысленного no-op `*` (ячейка таблицы `kDeref × kRef`).
        if (!derefRule.allowed && derefRule.diagnostic == RefOpDiagnostic::kNativeRefDeref) {
            auto* entry = m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(derefRule.diagnostic), node->range());
            if (entry != nullptr && operand != nullptr && !node->range().isInvalid() && !operand->range().isInvalid()) {
                m_actx.ctx().diag().fixit(entry, MapperRange{node->range().begin, operand->range().begin}, "");
            }
            const QualType pointee = treg.read().store().getPointeeType(opState);
            if (pointee.isValid()) {
                m_actx.facts().setExprState(node, pointee.withoutInferred());
            }
            return;
        }
        if (derefRule.allowed) {
            // Разименование ССЫЛКИ — встроенный deref (приоритетнее пользовательского `*`):
            // `isUserOperatorType` разворачивает `shared<Class>` к целевому классу, и без этого
            // приоритета `*ref` на shared-ссылке на класс ошибочно искал бы оператор класса.
            ref.m_opRefKind = rt; // для прочих потребителей (dependent-checker)
            // Lowering доступа решает АНАЛИЗАТОР по таблице (кодоген — буквальный перевод по m_lowering).
            switch (derefRule.lowering) {
            case RefOpLowering::kStaticUnique: {
                const auto* rd = treg.read().store().getTypeDataAs<RefTypeData>(opType);
                const bool hasDeleter = rd != nullptr && rd->deleterType != INVALID_TYPE_ID;
                ref.m_lowering = hasDeleter ? RefTakeExpr::TakeLowering::UniqueDirect : RefTakeExpr::TakeLowering::StaticUnique;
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
            case RefOpLowering::kReferenceDirect:
                // Зависимая ссылка (`T&`/`@[reftype(dependent)@]`): данные — сам операнд (C++-ссылка
                // уже адресует объект).
                ref.m_lowering = RefTakeExpr::TakeLowering::ReferenceDirect;
                break;
            case RefOpLowering::kDirect:
                // `ptr`: `trust::checked_deref(op)` → pointee.
                ref.m_lowering = RefTakeExpr::TakeLowering::Direct;
                break;
            case RefOpLowering::kPtrPtrDeref:
                // `ptrptr`: `trust::checked_deref(op)` (перегрузка) → `ptr` на pointee.
                ref.m_lowering = RefTakeExpr::TakeLowering::Direct;
                break;
            default:
                FAULT("table deref lowering {} is not a deref form for RefType {}", static_cast<int>(derefRule.lowering), refTypeName(rt));
            }
            const QualType pointee = treg.read().store().getPointeeType(opState);
            if (pointee.isValid()) {
                QualType result = pointee.withoutInferred();
                if (derefRule.lowering == RefOpLowering::kPtrPtrDeref) {
                    result = treg.interner().applyRefType(pointee.withoutInferred(), RefType::kPtr);
                } else if (derefRule.lowering == RefOpLowering::kWeakUpgrade) {
                    // `*w` → владеющая shared-ссылка (upgrade). Политика доступа наследуется от weak:
                    // синхронизированная weak даёт `AccessShared<T,P>` (тот же control block).
                    const auto* wrd = treg.read().store().getTypeDataAs<RefTypeData>(opType);
                    const TypeId wPolicy = wrd != nullptr ? wrd->accessPolicyType : INVALID_TYPE_ID;
                    const TypeId wImpl = wrd != nullptr ? wrd->implType : INVALID_TYPE_ID;
                    result = treg.interner().applyRefType(pointee.withoutInferred(), RefType::kShared, INVALID_TYPE_ID, wPolicy, wImpl);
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
            const std::array<TypeId, 1> operands{opType};
            const auto resolved = semantic::resolveUserOperator(m_actx, "*", op::Arity::kUnary, operands, /*postfix=*/false, node->range());
            if (!resolved.has_value()) {
                return;
            }
            ref.m_lowering = RefTakeExpr::TakeLowering::UserOperator;
            semantic::applyResolvedOperator(ref, *resolved);
            m_actx.facts().setExprState(node, QualType::fromTypeId(resolved->returnType).withoutInferred());
            return;
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(derefRule.diagnostic), node->range(), treg.read().printer().typeNameOf(opType));
        }
        // -Wnative-ref: разименование нативной (сырой) ссылки/указателя (`*` - общий оператор
        // для всех видов, но для нативных выводится диагностика о его использовании).
        if (rt == RefType::kPtr || rt == RefType::kPtrPtr || rt == RefType::kDependent) {
            m_actx.ctx().report(node->range(), semantic::DiagId::NativeRef, "native (raw) C++ dereference operator is used");
        }
        return;
    }
}

} // namespace trust
