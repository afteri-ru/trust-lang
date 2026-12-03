// Валидация объявления перегружаемого оператора (см. semantic/typer/operator_check.hpp).
// Идентичность оператора — системное dunder-имя (`_eq_`, ...); допустимый набор и правила
// member/free/арности — ЕДИНЫЙ источник types/operator_registry.hpp.
#include "types/type_read.hpp"
#include "semantic/typer/operator_check.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "ast/binary_op.hpp"
#include "ast/ref_syntax.hpp"
#include "diag/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "utils/error.hpp"
#include <optional>
#include <string>
#include <string_view>

namespace trust::semantic {

namespace {

// Получатель свободной МУТИРУЮЩЕЙ формы (первый параметр) - изменяемая нативная ссылка
// (`@[reftype("ref")@]`/маркер -> C++ `T&`). Иначе получатель копируется и мутация теряется.
bool isMutableRefReceiver(Context& ctx, const FuncDecl& f, size_t index) {
    if (!f.m_params || index >= f.m_params->size()) {
        return false;
    }
    const AstNodeBase* first = (*f.m_params)[index].get();
    const auto* arg = (first != nullptr && first->is<ArgNode>()) ? first->as<ArgNode>() : nullptr;
    if (arg == nullptr) {
        return false;
    }
    const std::optional<RefType> kind = refKindOfTypeSpec(arg->m_type.get(), ctx.attrs());
    return kind.has_value() && *kind == RefType::kRef;
}

// Postfix `++`/`--` в C++ имеет ровно один dummy-параметр типа int. В Trust он объявляется
// ровно как `Int32` (эмитится как C++ `int`): любой другой целый тип сделал бы два postfix-
// объявления неразличимыми в C++ (повторное определение `operator++(int)`).
bool isInt32DummyParam(Context& ctx, const FuncDecl& f, size_t index) {
    if (!f.m_params || index >= f.m_params->size()) {
        return false;
    }
    const AstNodePtr& p = (*f.m_params)[index];
    if (!p || p->kind() != ParserToken::Kind::ArgNode) {
        return false;
    }
    const auto& arg = static_cast<const ArgNode&>(*p);
    if (!arg.m_type) {
        return false;
    }
    // Маркер ссылки (RefMake/RefTake) не является именем типа Int32-заглушки.
    const HasText* typeText = arg.m_type->as_text();
    if (typeText == nullptr) {
        return false;
    }
    // Текстовый домен ДОПУСТИМ только для reserved builtin-имён: пользовательский тип не может
    // перекрыть встроенное имя (`reserveTypeName`), поэтому `findType(text)` здесь однозначен.
    const auto tid = ctx.readTypes().findType(typeText->text());
    if (!tid.has_value()) {
        return false;
    }
    const TypeId int32 = ctx.readTypes().store().desugaredTypeId(ctx.readTypes().getType(type::Int32));
    return ctx.readTypes().store().desugaredTypeId(*tid) == int32;
}

} // namespace

bool validateOperatorDecl(Context& ctx, const FuncDecl& f, bool isMember) {
    const std::string_view name = f.text();
    // Оператор-ШАБЛОН с собственными типовыми параметрами поддержан, но ТИПОВОЙ ПАК в объявлении
    // оператора невыразим: арности операторов фиксированы, а вывод/эмиссия пака для operator-форм
    // не реализованы. Явная ошибка (без молчаливого пропуска).
    if (f.m_templateParams.has_value()) {
        for (const auto& p : *f.m_templateParams) {
            if (p && p->is<ArgNode>() && p->as<ArgNode>()->isTypePack) {
                ctx.diag().report(Severity::Error, p->range(), "a type parameter pack is not supported in an operator declaration");
                return false;
            }
        }
    }
    if (f.m_params) {
        for (const auto& p : *f.m_params) {
            if (p && p->is<ArgNode>() && p->as<ArgNode>()->isTypePack) {
                ctx.diag().report(Severity::Error, p->range(), "a type parameter pack is not supported in an operator declaration");
                return false;
            }
        }
    }
    // Инвариант (R1): `m_isOperator` истинно ⟺ имя зарегистрировано как оператор; незарегистрированное
    // reserved-имя отсекает `validateReservedFuncName` до этого вызова, поэтому повторная проверка
    // «имя неизвестно» здесь недостижима.
    const op::OperatorInfo* info = op::findByFunctionName(name);
    EXPECT(info != nullptr && "validateOperatorDecl: operator name must be registered");
    const std::string_view sym = info->symbol;
    if (isMember && !info->allowMember) {
        ctx.diag().report(Severity::Error, f.range(), "operator '{}' cannot be declared as a class method", sym);
        return false;
    }
    if (!isMember && !info->allowFree) {
        ctx.diag().report(Severity::Error, f.range(), "operator '{}' must be declared as a class method", sym);
        return false;
    }
    if (!f.m_type) {
        ctx.diag().report(Severity::Error, f.range(), "operator '{}' must have an explicit return type", sym);
        return false;
    }
    const size_t params = (f.m_params ? f.m_params->size() : 0);
    if (info->arity == op::Arity::kIncDec) {
        // Prefix: 0 (member) / 1 (free). Postfix: 1 (member) / 2 (free), последний - dummy int.
        const size_t prefixParams = isMember ? 0u : 1u;
        const size_t postfixParams = isMember ? 1u : 2u;
        // Свободная форма мутирует получателя: первый параметр обязан быть изменяемой ссылкой
        // (C++ free `operator++(T&)`/`operator++(T&, int)`), иначе инкремент теряется (тихий no-op).
        if (!isMember && !isMutableRefReceiver(ctx, f, 0)) {
            ctx.diag().report(Severity::Error, f.range(),
                              "free increment/decrement operator '{}' requires its receiver (first parameter) to be a mutable reference "
                              "('@[reftype(\"ref\")@]')",
                              sym);
            return false;
        }
        if (params == postfixParams) {
            if (!isInt32DummyParam(ctx, f, params - 1)) {
                ctx.diag().report(Severity::Error, f.range(), "operator '{}' postfix form requires an 'Int32' dummy parameter (emitted as C++ int)", sym);
                return false;
            }
            return true;
        }
        if (params != prefixParams) {
            ctx.diag().report(Severity::Error, f.range(), "operator '{}' in this form expects {} (prefix) or {} (postfix) parameter(s), got {}", sym,
                              prefixParams, postfixParams, params);
            return false;
        }
        return true;
    }
    if (const std::optional<size_t> minParams = op::operatorMinParamCount(info->arity, isMember); minParams.has_value() && params < *minParams) {
        ctx.diag().report(Severity::Error, f.range(), "operator '{}' requires at least {} parameter(s), got {}", sym, *minParams, params);
        return false;
    }
    if (const std::optional<size_t> expected = op::operatorParamCount(info->arity, isMember); expected.has_value() && params != *expected) {
        ctx.diag().report(Severity::Error, f.range(), "operator '{}' in this form expects {} parameter(s), got {}", sym, *expected, params);
        return false;
    }
    // Свободный СОСТАВНОЙ оператор (`+= -= *= /= //= %=`): получатель — первый параметр — обязан
    // быть изменяемой нативной ссылкой (`@[reftype("ref")@]`/маркер -> C++ `T&`). Иначе получатель
    // копируется и мутация теряется (тихий no-op) — модель C++/Swift (free `operator+=` с `T&`/inout),
    // невалидный вход даёт явную ошибку, а не молчаливую потерю записи.
    if (!isMember && isCompoundAssignOp(parseBinaryOp(info->symbol)) && info->allowFree && f.m_params && !f.m_params->empty()) {
        if (!isMutableRefReceiver(ctx, f, 0)) {
            ctx.diag().report(Severity::Error, f.range(),
                              "free compound-assignment operator '{}' requires its receiver (first parameter) to be a mutable reference "
                              "('@[reftype(\"ref\")@]')",
                              sym);
            return false;
        }
    }
    return true;
}

bool operatorHasUserOperand(const TypeReadModel& reg, TypeId signature) {
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(signature));
    EXPECT(fd != nullptr && "operatorHasUserOperand: signature must be a function type");
    // Типовой параметр ранжируется ВИДОМ границы (как поиск членов в теле generic-функции):
    // `<T:Base> _eq_(a:T, b:T)` «принадлежит» типу Base; голый `<T>` пользовательского типа
    // не вводит (свободный оператор не к чему привязать модульно). Предикат — ЕДИНЫЙ
    // `isUserOperatorType` (R1): вторая реализация тройки record/native/native-template запрещена.
    for (const TypeId p : fd->paramTypes) {
        if (isUserOperatorType(reg, p)) {
            return true;
        }
    }
    return false;
}

} // namespace trust::semantic
