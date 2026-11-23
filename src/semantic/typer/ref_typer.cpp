// Типизация ссылочных выражений (`ExprTyper` делегирует этот класс семейств).
#include "semantic/typer/ref_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/diag.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/token.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/names.hpp"
#include <array>

namespace trust {

void RefTyper::typeRefExpr(AstNodeBase* node) {
    if (node->is<RefMakeExpr>()) {
        // `& expr` — взятие ссылки/заимствование (address-of). `& shared` → `weak`-наблюдатель;
        // `& value`/`& dependent` → зависимый заём `dependent` (C++ `T&`); `& unique` → ошибка
        // (монопольное владение: только move/swap).
        RefMakeExpr& ref = *node->as<RefMakeExpr>();
        if (ref.m_body.empty()) {
            return;
        }
        const AstNodeBase* operand = ref.m_body[0].get();
        // `& f` — адрес ФУНКЦИИ: результат — указатель на функцию (kPtr поверх функционального
        // типа объявления). В отличие от `& shared_ref` (weak) type-state операнда не нужен.
        if (const auto* ident = (operand->kind() == ParserToken::Kind::Ident) ? operand->as<IdentName>() : nullptr;
            ident != nullptr && ident->resolvedDecl != nullptr && ident->resolvedDecl->is<FuncDecl>()) {
            const auto& fn = *ident->resolvedDecl->as<FuncDecl>();
            if (fn.m_templateParams.has_value()) {
                m_actx.ctx().diag().report(Severity::Error, node->range(),
                                           "cannot take the address of generic function '{}'; a template has no single signature", requiredText(*ident));
                return;
            }
            if (const Symbol* sym = m_actx.symbols().resolve(requiredText(*ident)); sym != nullptr && sym->overloads.size() > 1) {
                m_actx.ctx().diag().report(Severity::Error, node->range(),
                                           "cannot take the address of overloaded function '{}'; the target signature is ambiguous", requiredText(*ident));
                return;
            }
            const TypeId funcType = m_actx.types().buildFuncType(fn);
            if (funcType == INVALID_TYPE_ID) {
                return;
            }
            const QualType fnPtr = m_actx.registry().interner().applyRefType(QualType::fromTypeId(funcType), RefType::kPtr);
            ref.m_resultType = fnPtr;
            m_actx.facts().setExprState(node, fnPtr);
            return;
        }
        TypeSystem& treg = m_actx.registry();
        // `&^ expr` — константная ссылка/наблюдатель (read-only ЦЕЛЬ): `^` выражен атрибутом
        // ReadOnly (applyReadonlyFromCaret) либо m_sigilReadonly. Запись через неё запрещена.
        const bool readonlyRef = ref.m_sigilReadonly || (ref.has_attr(m_actx.ctx().attrs(), attr::ReadOnly));
        const QualType opState = m_actx.facts().exprState(*operand);
        const TypeId opType = opState.getTypeId();
        if (opType == INVALID_TYPE_ID) {
            return;
        }
        const RefType rt = typeRefOf(opType);
        if (rt == RefType::kShared) {
            const QualType pointee = treg.read().store().getPointeeType(opState);
            if (pointee.isValid()) {
                QualType weak = treg.interner().applyRefType(pointee.withoutInferred(), RefType::kWeak);
                if (readonlyRef) {
                    weak = weak.withConst();
                }
                ref.m_resultType = weak; // для кодогенерации (локальные символы недоступны)
                m_actx.facts().setExprState(node, weak);
            }
        } else if (rt == RefType::kUnique) {
            // Монопольное владение: вторую ссылку (alias) на то же значение получить нельзя -
            // допустимы только move/swap. `& u` запрещено.
            m_actx.ctx().diag().report(Severity::Error, node->range(),
                                       "cannot take a reference to a monopolistic 'unique' owner; use move/swap (':=:' / @move) instead");
        } else {
            // `& value` / `& dependent_var` -> ЗАВИСИМАЯ ссылка (borrow, C++ `T&`): r становится
            // представлением, зависимым от источника (инвалидация при мутации/перемещении).
            // Weak получается ТОЛЬКО из shared (ветка выше); weak из value - ошибка (ниже, в
            // проверке присваивания: dependent не приводится к weak).
            if (!readonlyRef && opState.isConst()) {
                // Неконстантную ссылку на иммутабельное значение получить нельзя: цель read-only.
                m_actx.ctx().diag().report(Severity::Error, node->range(),
                                           "cannot take a mutable reference to an immutable value; use the const-reference operator '&^'");
                return;
            }
            const QualType pointee = treg.read().store().getPointeeType(opState);
            const QualType borrowBase = (pointee.isValid() && isViewRefKind(rt)) ? pointee.withoutInferred() : opState.withoutInferred();
            QualType dep = treg.interner().applyRefType(borrowBase, RefType::kDependent);
            if (readonlyRef) {
                dep = dep.withConst();
            }
            ref.m_resultType = dep; // для кодогенерации (локальные символы недоступны)
            m_actx.facts().setExprState(node, dep);
        }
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
        // Пользовательский operator* (record/native/native-template): `*it` -> C++ `(*it)`.
        // Обрабатывается ДО ссылочной ветки: у класса `*` - обычный объявленный оператор.
        if (semantic::isUserOperatorType(treg, opType)) {
            if (const auto* attrNode = node->as_attr(); attrNode != nullptr && attrNode->has_attr(m_actx.ctx().attrs(), attr::ReadOnly)) {
                m_actx.ctx().diag().report(Severity::Error, node->range(),
                                           "read-only dereference '*^' is not supported for a user-defined operator '*'; use plain '*'");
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
        }
        const RefType rt = typeRefOf(opType);
        if (rt == RefType::kShared || rt == RefType::kWeak || rt == RefType::kUnique || rt == RefType::kPtr || rt == RefType::kPtrPtr ||
            rt == RefType::kDependent) {
            ref.m_opRefKind = rt; // для прочих потребителей (dependent-checker)
            // Lowering доступа решает АНАЛИЗАТОР (кодоген — буквальный перевод по m_lowering).
            if (rt == RefType::kUnique) {
                const auto* rd = treg.read().store().getTypeDataAs<RefTypeData>(opType);
                const bool hasDeleter = rd != nullptr && rd->deleterType != INVALID_TYPE_ID;
                ref.m_lowering = hasDeleter ? RefTakeExpr::TakeLowering::UniqueDirect : RefTakeExpr::TakeLowering::StaticUnique;
            } else if (rt == RefType::kShared || rt == RefType::kWeak) {
                ref.m_lowering = RefTakeExpr::TakeLowering::SharedLocked;
            } else if (rt == RefType::kDependent) {
                // Зависимая ссылка (`T&`): данные — сам операнд (C++-ссылка уже адресует объект).
                ref.m_lowering = RefTakeExpr::TakeLowering::ReferenceDirect;
            } else {
                // ptr/ptrptr: `trust::checked_deref(op)` (для `T**` — одноимённая перегрузка).
                ref.m_lowering = RefTakeExpr::TakeLowering::Direct;
            }
            const QualType pointee = treg.read().store().getPointeeType(opState);
            if (pointee.isValid()) {
                const QualType result =
                    (rt == RefType::kPtrPtr) ? treg.interner().applyRefType(pointee.withoutInferred(), RefType::kPtr) : pointee.withoutInferred();
                m_actx.facts().setExprState(node, result);
            }
        } else {
            m_actx.ctx().diag().report(Severity::Error, node->range(),
                                       "operator '*' (dereference) requires a reference (shared/weak/unique/ptr/ptrptr/dependent), got '{}'",
                                       treg.read().printer().typeNameOf(opType));
        }
        // -Wnative-ref: разименование нативной (сырой) ссылки/указателя (`*` - общий оператор
        // для всех видов, но для нативных выводится диагностика о его использовании).
        if (rt == RefType::kPtr || rt == RefType::kRef || rt == RefType::kPtrPtr || rt == RefType::kDependent) {
            m_actx.ctx().report(node->range(), semantic::DiagId::NativeRef, "native (raw) C++ dereference operator is used");
        }
        return;
    }
}

} // namespace trust
