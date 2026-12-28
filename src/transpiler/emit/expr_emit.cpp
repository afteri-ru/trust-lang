// ExprEmitter: Базовые бинарные операции: диспетчеризация, приведение операндов, переполняемая
// арифметика верхнего уровня, type-check-операторы.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "analysis/runtime_checks.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ast/value_slots.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/group.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/type/ref_operation.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"

#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {
/// Внутренний ссылочный тип optional-цели (`Optional<std::shared_ptr<T>>` и т.п.); INVALID — нет.
TypeId optionalInnerRefOf(const TypeReadModel& types, TypeId id) {
    if (id == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const auto* opt = types.store().getTypeDataAs<NativeTemplateTypeData>(types.store().desugaredTypeId(id));
    const TypeId base = types.findType(type::Optional).value_or(INVALID_TYPE_ID);
    if (opt == nullptr || opt->templateOf == INVALID_TYPE_ID || base == INVALID_TYPE_ID || opt->args.size() != 1 ||
        types.store().desugaredTypeId(opt->templateOf) != types.store().desugaredTypeId(base)) {
        return INVALID_TYPE_ID;
    }
    return !typeRefOf(types.store().desugaredTypeId(opt->args[0])).has_value() ? INVALID_TYPE_ID : opt->args[0];
}
} // namespace

void ExprEmitter::emitCheckedDiv(const Binary& binary_node, bool compoundAssign) {
    // Целочисленное деление/остаток: нулевой делитель -> std::domain_error, `INT_MIN / -1` (UB) -> std::overflow_error.
    // Проверка безусловна (не зависит от -foverflow-check): деление на ноль не «wrap-арифметика».
    const bool remainder = binary_node.m_op == BinaryOp::Mod || binary_node.m_op == BinaryOp::ModAssign;
    const std::string langOp(binaryOpSpelling(binary_node.m_op));
    m_driver.m_includes.recordRequiredInclude("#include <stdexcept>");
    m_driver.m_includes.recordRequiredInclude("@trust/assert.hpp");
    if (compoundAssign) {
        m_driver.emitExpr(binary_node.m_left.get());
        m_ectx.append(" = ([&]{ int64_t __l = static_cast<int64_t>(");
    } else {
        m_ectx.append("([&]{ int64_t __l = static_cast<int64_t>(");
    }
    m_driver.emitExpr(binary_node.m_left.get());
    m_ectx.append("); int64_t __r = static_cast<int64_t>(");
    m_driver.emitExpr(binary_node.m_right.get());
    const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), binary_node.range());
    const std::string msgPrefix = (loc.line > 0 && !loc.file.empty())
                                      ? "trust::formatMessage(\"" + utils::escapeCppString(loc.file) + "\", " + std::to_string(loc.line) + ", "
                                      : std::string("std::string(");
    const std::string zeroMsg = msgPrefix + (remainder ? "\"integer remainder by zero\")" : "\"integer division by zero\")");
    const std::string ovMsg = msgPrefix + "\"integer overflow in '" + langOp + "'\")";
    m_ectx.append("); if (__r == 0) throw std::domain_error(" + zeroMsg +
                  "); "
                  "if (__r == -1) { int64_t __q = 0; if (" +
                  std::string(TargetContract::cppOverflowBuiltin(ArithOverflowOp::kSub)) +
                  "(static_cast<int64_t>(0), __l, &__q)) throw "
                  "std::overflow_error(" +
                  ovMsg + "); return " + (remainder ? std::string("static_cast<int64_t>(0)") : std::string("__q")) + "; } return __l " +
                  (remainder ? "%" : "/") + " __r; }())");
}

void ExprEmitter::emitBinaryOpRaw(const Binary& binary_node) {
    // Запись по подписке `lhs[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_` (insert-on-write):
    // семантика выбрала оператор — эмитим member-вызов по привязке ([target.facts-owner]), как `[]` → `_getitem_`.
    if (binary_node.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(binary_node.m_op) && isOperatorCall(ast::callSiteOf(binary_node).axes()) &&
        binary_node.m_left && binary_node.m_right && binary_node.m_left->kind() == ParserToken::Kind::ArrayAccess) {
        emitDeclaredSetItem(binary_node);
        return;
    }
    // Инкремент/декремент (`++`/`--`): собственная эмиссия (в т.ч. пользовательский operator++/--).
    if (isIncDecOp(binary_node.m_op)) {
        emitIncDec(binary_node);
        return;
    }
    // Объявленный пользовательский оператор (member/free): семантика выбрала форму — эмитим
    // explicit member/free вызов с приведением операндов (C++ не выбирает; свободный — в trust-namespace).
    if (isOperatorCall(ast::callSiteOf(binary_node).axes())) {
        emitOperatorDispatch(binary_node);
        return;
    }
    // Логическое отрицание `!x`: форма приведения операнда решена СЕМАНТИКОЙ (`m_logicalConversion`);
    // кодоген только читает её. `!x` = инверсия логического значения; `!!x` = само значение (`Bool`).
    if (binary_node.m_op == BinaryOp::LogicalNot && !binary_node.m_left && binary_node.m_right) {
        const AstNodeBase* operand = binary_node.m_right.get();
        const bool needParens = operand->is<Binary>();
        switch (binary_node.m_logicalConversion) {
        case LogicalConversion::Identity:
        case LogicalConversion::NotZero: {
            // C++ built-in: Bool — значение, число/символ — «не ноль».
            m_ectx.append(needParens ? "!(" : "!");
            emitBinaryOperand(operand, binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
            if (needParens) {
                m_ectx.append(")");
            }
            return;
        }
        case LogicalConversion::NonEmpty: {
            // Логическое значение = «непусто»; `!x` = `x.empty()`.
            // Строковый ЛИТЕРАЛ эмитится как C-строка (`""`), у которой нет `.empty()` — материализуем
            // его в C++-тип строки семейства (значение-переменная уже является объектом строки).
            if (operand->is<Literal>()) {
                const std::optional<std::string> cppType = m_driver.m_names.emitTypeName(binary_node.rhsType.getTypeId());
                if (!cppType) {
                    FAULT("unable to generate C++ type for a string operand of '!'");
                    return;
                }
                m_ectx.append("static_cast<" + *cppType + ">(");
                m_driver.emitExpr(operand);
                m_ectx.append(").empty()");
                return;
            }
            if (needParens) {
                m_ectx.append("(");
            }
            m_driver.emitExpr(operand);
            if (needParens) {
                m_ectx.append(")");
            }
            m_ectx.append(".empty()");
            return;
        }
        case LogicalConversion::HasValue: {
            // Логическое значение = «есть значение»; `!x` = `!x.has_value()`.
            m_ectx.append("!(");
            if (needParens) {
                m_ectx.append("(");
            }
            m_driver.emitExpr(operand);
            if (needParens) {
                m_ectx.append(")");
            }
            m_ectx.append(".has_value())");
            return;
        }
        case LogicalConversion::RuntimeAny: {
            m_driver.m_includes.recordRuntimeSymbolHeaders(RuntimeSymbolId::kAnyToBool);
            m_ectx.append("!(" + std::string(runtimeSymbolName(RuntimeSymbolId::kAnyToBool)) + "(");
            m_driver.emitExpr(operand);
            m_ectx.append("))");
            return;
        }
        case LogicalConversion::UserConversion: {
            // Нативный класс/шаблон: логическая конверсия — реальный C++ `operator bool` (в т.ч.
            // `explicit`), поэтому эмитим contextual-конверсию `static_cast<bool>`, а НЕ member-имя
            // `Bool` (у C++-класса его нет).
            const TypeId convType = binary_node.rhsType.getTypeId();
            const TypeReadModel& convReg = m_ectx.m_services.readTypes();
            const TypeId convCanon = convType != INVALID_TYPE_ID ? convReg.store().desugaredTypeId(convType) : INVALID_TYPE_ID;
            if (convCanon != INVALID_TYPE_ID && (convReg.store().isNativeClassType(convCanon) || convReg.store().isNativeTemplateType(convCanon))) {
                m_ectx.append("!static_cast<bool>(");
                m_driver.emitExpr(operand);
                m_ectx.append(")");
                return;
            }
            // [call.single-entity-and-axes]: объявленная конверсия `Bool()` — вызов члена по `DeclId` (`selection`), имя — проекция.
            EXPECT(isMemberConversionCall(ast::callSiteOf(binary_node).axes()) && ast::callSiteOf(binary_node).callee().isValid() &&
                   "logical conversion: declared Bool() conversion is not selected ([call.single-entity-and-axes])");
            const MethodTargetProjection target =
                projectMethodTarget(convCanon, ast::callSiteOf(binary_node).callee(), ast::callSiteOf(binary_node).methodOwner());
            EXPECT(!target.freeForm && !target.callee.empty() && "logical conversion: member name is not projected");
            if (target.freeForm || target.callee.empty()) {
                return;
            }
            m_ectx.append("!((");
            m_driver.emitExpr(operand);
            m_ectx.append(")." + target.callee + "())");
            return;
        }
        case LogicalConversion::None:
            FAULT("logical '!': conversion form was not classified by semantic");
        }
    }
    // Поразрядное отрицание `.~.x` — унарный префикс (операнд в m_right): C++ `~` (встроенный).
    if (binary_node.m_op == BinaryOp::BitNot && !binary_node.m_left && binary_node.m_right) {
        const bool needParens = binary_node.m_right->is<Binary>();
        m_ectx.append(needParens ? "~(" : "~");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        if (needParens) {
            m_ectx.append(")");
        }
        return;
    }
    // Унарный плюс `+x` — унарный префикс (операнд в m_right): C++ `+` (встроенный, промоушен).
    // Пользовательский `_pos_` уже обработан выше (isOperatorCall -> explicit dispatch).
    if (binary_node.m_op == BinaryOp::Add && !binary_node.m_left && binary_node.m_right) {
        m_ectx.append("(+");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        m_ectx.append(")");
        return;
    }
    // Сдвиг `.>.` — ВСЕГДА логический (независимо от знака типа): приводим LHS к беззнаковому
    // типу той же ширины, тогда C++ `>>` даёт логический сдвиг. Отдельная ветка, т.к. зависит от
    // типа операнда, а не только от opcode.
    if (binary_node.m_op == BinaryOp::ShrAlt && binary_node.m_left && binary_node.m_right) {
        const auto uns = m_driver.m_names.emitTypeName(binary_node.lhsType.getTypeId());
        if (!uns) {
            FAULT("unable to generate C++ type for logical right shift operand");
            return;
        }
        m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
        m_ectx.append("static_cast<std::make_unsigned_t<" + *uns + ">>(");
        emitBinaryOperand(binary_node.m_left.get(), binary_node.lhsType.getTypeId(), binary_node.commonType.getTypeId());
        m_ectx.append(") >> ");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        return;
    }
    // Coalescing `a ?? b` (`Optional<T>`): значение левого либо правый операнд.
    if (binary_node.m_op == BinaryOp::Coalesce) {
        emitCoalesce(binary_node);
        return;
    }
    // Присваивание в Optional<std::shared_ptr<T>>/Optional<std::unique_ptr<T>>: C++ optional присваивает
    // только готовый внутренний тип; значение оборачивается явно.
    if (binary_node.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(binary_node.m_op) && binary_node.m_left && binary_node.m_right) {
        const TypeId inner = optionalInnerRefOf(m_ectx.m_services.readTypes(), binary_node.lhsType.getTypeId());
        if (inner != INVALID_TYPE_ID) {
            m_driver.emitExpr(binary_node.m_left.get());
            m_ectx.append(" = ");
            if (binary_node.m_right->kind() == ParserToken::Kind::RefMakeExpr) {
                m_driver.emitExpr(binary_node.m_right.get());
            } else {
                const auto innerCpp = m_driver.m_names.emitTypeName(inner);
                if (!innerCpp) {
                    FAULT("unable to generate C++ type for optional reference assignment");
                    return;
                }
                if (m_driver.needsRefValueWrap(inner, binary_node.rhsType.getTypeId())) {
                    // Значение → владеющая ссылка `shared`: эмиссию named-фабрики `..::from_value(..)`
                    // владеет ЕДИНЫЙ `CppTranspiler::emitValueForTarget` (A2/[fact.owner]).
                    m_driver.emitValueForTarget(binary_node.m_right.get(), inner);
                } else {
                    m_ectx.append(*innerCpp + "(");
                    m_driver.emitExpr(binary_node.m_right.get());
                    m_ectx.append(")");
                }
            }
            return;
        }
    }
    // Присваивание в набор-значение (variant): членское значение кладётся через
    // `x.emplace<Альтернатива>(rhs)` — однозначно выбирает альтернативу (без неоднозначности
    // `operator=` у std::variant). Присваивание самого variant (rhs тоже набор) — обычное копирование.
    if (binary_node.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(binary_node.m_op) && binary_node.m_left && binary_node.m_right &&
        isTypeSetType(binary_node.lhsType.getTypeId(), m_ectx.m_services.readTypes()) &&
        !isTypeSetType(binary_node.rhsType.getTypeId(), m_ectx.m_services.readTypes())) {
        const auto altCpp = m_driver.m_names.emitTypeName(binary_node.rhsType.getTypeId());
        if (!altCpp) {
            FAULT("unable to generate C++ type for a variant alternative assignment");
            return;
        }
        m_driver.emitExpr(binary_node.m_left.get());
        m_ectx.append(".emplace<");
        m_ectx.append(*altCpp);
        m_ectx.append(">(");
        m_driver.emitExpr(binary_node.m_right.get());
        m_ectx.append(")");
        return;
    }
    // Оператор сравнения типов (`<~`/`~~`/`~~~`): статически свёрнут семантикой в константу.
    if (isTypeCheckOp(binary_node.m_op)) {
        emitTypeCheckOp(binary_node);
        return;
    }
    // Динамический номинальный каст `~>`: static-элизия или runtime `:Any`-каст (провал → std::bad_cast).
    if (isCastOp(binary_node.m_op)) {
        emitCastOp(binary_node);
        return;
    }
    // Swap `x :=: y` / `var :=: _`: интринсик обмена/перемещения.
    //   `a :=: b` → std::swap(c_a, c_b) (совместимые типы, не обязательно ссылки);
    //   `var :=: _` → std::move(c_var) (перемещение значения в discard).
    if (isSwapOp(binary_node.m_op)) {
        const bool moveDiscard = binary_node.m_right && binary_node.m_right->kind() == ParserToken::Kind::Ident && requiredText(*binary_node.m_right) == "_";
        if (moveDiscard) {
            if (m_ectx.m_mode.exprDepth > 0) {
                // Позиция выражения (аргумент/инициализатор): перемещение БЕЗ материализации —
                // параметр/объект сам вызывает move-ctor на rvalue `std::move(x)`. Это вход в
                // move-только значения (Task/unique) через `(x :=: _)`/`@move(x)`.
                m_ectx.append("std::move(");
                m_driver.emitExpr(binary_node.m_left.get());
                m_ectx.append(")");
            } else {
                // `x :=: _` - перемещение значения в discard. МАТЕРИАЛИЗУЕМ временное: move-ctor
                // вызывается РЕАЛЬНО, временное разрушается в конце блока. Для владеющих ссылок
                // (Unique/Shared) это освобождает ресурс, x остаётся moved-from; для тривиальных
                // типов результат по значению не меняется. Блок - немедленное разрушение (не конец
                // функции); имя уникально (trust_discard_N). Форма `std::move(x);` без
                // материализации - no-op (отбрасываемый xvalue не вызывает move).
                const std::string tmp = "trust_discard_" + std::to_string(m_discardCounter++);
                m_ectx.append("{ auto " + tmp + " = std::move(");
                m_driver.emitExpr(binary_node.m_left.get());
                m_ectx.append("); (void)" + tmp + "; }");
            }
        } else {
            m_ectx.append("std::swap(");
            m_driver.emitExpr(binary_node.m_left.get());
            m_ectx.append(", ");
            m_driver.emitExpr(binary_node.m_right.get());
            m_ectx.append(")");
        }
        return;
    }
    // Детекция целочисленного переполнения (опция -foverflow-check, default on): признак
    // контролируемой арифметики решён семантикой (Binary::m_overflowCheck). На переполнение -
    // runtime std::overflow_error (ловится try/{|...|}).
    if (overflowCheckArith(binary_node)) {
        emitCheckedArith(binary_node);
        return;
    }
    // Встроенные строковые операторы: `+` (конкатенация) и `*`/`*=` (повторение через
    // trust::str_repeat). Семантику (типы/диагностика) владеет `BinaryTyper::typeStringBinary`.
    // `+=` идёт общей инфиксной веткой (C++ operator+= строки принимает литерал по конверсии).
    if ((binary_node.m_op == BinaryOp::Add || binary_node.m_op == BinaryOp::Mul || binary_node.m_op == BinaryOp::MulAssign)) {
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        if (reg.groupOf(binary_node.lhsType.getTypeId()) == Group::kStrings || reg.groupOf(binary_node.rhsType.getTypeId()) == Group::kStrings) {
            emitStringBinary(binary_node);
            return;
        }
    }
    // Целочисленное деление/остаток — проверка нулевого делителя (единый классификатор).
    // `//=`/`%=` — только statement (присваивание); как вложенное выражение не используется.
    if (runtimeCheckOf(binary_node) == RuntimeCheckKind::kDivZero && (!isCompoundAssignOp(binary_node.m_op) || m_ectx.m_mode.exprDepth == 0)) {
        emitCheckedDiv(binary_node, /*compoundAssign=*/isCompoundAssignOp(binary_node.m_op));
    } else {
        // LHS: для простого присвоения "=" - это адрес хранения (any_cast неприменим);
        // иначе (арифметика/составные) - значение, может требовать извлечения значения из носителя.
        // C++-глиф — целевой кодек ([target.facts-owner]/[fact.owner]): единственный владелец trust-глиф → C++-глиф.
        const std::string_view op = m_ectx.operatorCppGlyph(binaryOpSpelling(binary_node.m_op));
        EXPECT(!op.empty() && "binary emission: operator has no C++ infix glyph (semantic must dispatch explicitly)");
        const bool plainAssign = isPlainAssignOp(binary_node.m_op);
        if (binary_node.m_left) {
            if (plainAssign) {
                m_driver.emitExpr(binary_node.m_left.get());
            } else {
                emitBinaryOperand(binary_node.m_left.get(), binary_node.lhsType.getTypeId(), binary_node.commonType.getTypeId());
            }
        }
        m_ectx.append(" " + std::string(op) + " ");
        if (binary_node.m_right) {
            if (plainAssign) {
                // Присваивание в `:Any` (цель — тип LHS): значение конструируется носителем с
                // ТОЧНЫМ trust-тегом значения; для конкретной цели — обычная эмиссия.
                m_driver.emitValueForTarget(binary_node.m_right.get(), binary_node.lhsType.getTypeId());
            } else {
                emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
            }
        }
    }
}

void ExprEmitter::emitBinaryOperand(const AstNodeBase* operand, TypeId operandType, TypeId castType) {
    // Any-операнд: привести к конкретному типу (commonType). Элемент словаря возвращает
    // trust::Any → типизированный доступ .getAs<Cpp>() (быстрая ветка носителя); переменная
    // типа Any → универсальный runtime-конвертер (anyToInt64).
    if (operand && operandType != INVALID_TYPE_ID && castType != INVALID_TYPE_ID) {
        if (isAnyType(operandType, m_ectx.m_services.readTypes())) {
            auto cpp = m_driver.m_names.emitTypeName(castType);
            if (cpp) {
                const bool dictElement = operand->kind() == ParserToken::Kind::MemberAccess || operand->kind() == ParserToken::Kind::ArrayAccess;
                if (dictElement) {
                    m_ectx.append("(");
                    m_driver.emitExpr(operand);
                    m_ectx.append(").getAs<" + *cpp + ">()");
                } else {
                    // Any-операнд → универсальный runtime-конвертер anyToInt64. Точное
                    // извлечение по C++-типу ломалось на гетерогенных значениях словаря (bool, int8,
                    // int64...), а конвертер принимает любую числовую/bool-категорию (any.hpp).
                    // Конвертер принимает носитель по типу операнда.
                    m_driver.m_includes.recordUsedType(operandType);
                    m_ectx.append("trust::detail::anyToInt64(");
                    m_driver.emitExpr(operand);
                    m_ectx.append(")");
                }
                return;
            }
        }
    }
    m_driver.emitExpr(operand);
}

void ExprEmitter::emitCastOperand(const AstNodeBase* operand, TypeId paramType) {
    EXPECT(operand != nullptr && "operator dispatch: missing operand");
    // Пустое значение `_` в позиции optional-цели — `std::nullopt` (а не C++-идентификатор `_`).
    if (isNoneMarker(operand) && isOptionalCppTarget(m_ectx.m_services.readTypes(), paramType)) {
        m_ectx.append(optionalNulloptCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()));
        return;
    }
    auto cpp = m_driver.m_names.emitTypeName(paramType);
    EXPECT(cpp && !cpp->empty() && "operator dispatch: cannot emit the declared parameter type");
    m_ectx.append("static_cast<" + *cpp + ">(");
    m_driver.emitExpr(operand);
    m_ectx.append(")");
}

std::string_view ExprEmitter::operatorNamespacePath(const CallSelection& selection) const {
    EXPECT(selection.callee().isValid() && "operatorNamespacePath: operator selection has no DeclId ([call.single-entity-and-axes])");
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    EXPECT(reg.callables().contains(selection.callee()) && "operatorNamespacePath: chosen operator is not registered");
    return reg.callables().contains(selection.callee()) ? reg.callables().get(selection.callee()).namespacePath : std::string_view{};
}

bool ExprEmitter::operatorIsNativeImport(const CallSelection& selection) const {
    if (!selection.callee().isValid()) {
        return false;
    }
    const AstNodeBase* decl = m_ectx.m_services.declNodes().find(selection.callee());
    return decl != nullptr && decl->is<FuncDecl>() && decl->as<FuncDecl>()->isNativeImport();
}

void ExprEmitter::emitUserOperatorCall(std::string_view symbol, const CallSelection& selection, std::span<const OperatorCallOperand> args) {
    EXPECT(!args.empty() && args[0].node != nullptr && "emitUserOperatorCall: at least one operand is required");
    EXPECT(selection.callee().isValid() && "emitUserOperatorCall: operator selection has no DeclId ([call.single-entity-and-axes])");
    EXPECT(isOperatorCall(selection.axes()) && "emitUserOperatorCall: selection is not an operator form");
    const auto emitArg = [&](const OperatorCallOperand& arg) {
        if (arg.castTarget != INVALID_TYPE_ID) {
            emitCastOperand(arg.node, arg.castTarget);
        } else {
            m_driver.emitExpr(arg.node);
        }
    };
    if (isMemberOperatorCall(selection)) {
        // Форма member: получатель — args[0] (неявный *this, приведение к получателю не применяется),
        // остальные — аргументы вызова `operator…`.
        const std::string cppOp = m_ectx.operatorCppName(symbol, std::string_view{});
        EXPECT(!cppOp.empty() && "emitUserOperatorCall: unknown operator symbol");
        m_ectx.append("((");
        m_driver.emitExpr(args[0].node);
        m_ectx.append(")." + cppOp + "(");
        for (std::size_t i = 1; i < args.size(); ++i) {
            if (i > 1) {
                m_ectx.append(", ");
            }
            emitArg(args[i]);
        }
        m_ectx.append("))");
        return;
    }
    // Форма free: квалифицированный вызов. Для операторов с C++-аналогом — делегатор
    // `operator…` в namespace модуля объявления (namespacePath по `DeclId`). Для операторов БЕЗ
    // C++-формы (`//`,`//=`,`===`,`!==`,`.>.`) единственная реализация живёт в `namespace trust` (dunder).
    std::string cppOp;
    if (m_ectx.m_services.target().cppOperatorHasCppForm(symbol)) {
        cppOp = m_ectx.operatorCppName(symbol, operatorNamespacePath(selection));
    } else {
        cppOp = "trust::" + std::string(m_ectx.operatorCppName(symbol, std::string_view{}));
    }
    EXPECT(!cppOp.empty() && "emitUserOperatorCall: unknown operator symbol");
    m_ectx.append("(" + cppOp + "(");
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) {
            m_ectx.append(", ");
        }
        emitArg(args[i]);
    }
    m_ectx.append("))");
}

void ExprEmitter::emitOperatorDispatch(const Binary& binary_node) {
    const std::string_view symbol = binaryOpSpelling(binary_node.m_op);
    EXPECT(isOperatorCall(ast::callSiteOf(binary_node).axes()) && "emitOperatorDispatch: operator selection is missing ([call.single-entity-and-axes])");
    EXPECT(ast::callSiteOf(binary_node).callee().isValid() && "emitOperatorDispatch: operator selection has no DeclId ([call.single-entity-and-axes])");
    const std::span<const TypeId> casts = ast::callSiteOf(binary_node).argumentCasts();
    // НАТИВНЫЙ получатель (класс/шаблон): C++-оператор типа может быть СВОБОДНЫМ (обычно для std),
    // поэтому member-форма `(a).operator<sym>(b)` невыразима. Инфиксная форма корректна И для
    // member-, И для free-оператора C++ — единый путь с нативными свободными операторами ([target.facts-owner]).
    const TypeReadModel& opReg = m_ectx.m_services.readTypes();
    const auto isNativeOperand = [&](TypeId t) {
        const TypeId c = (t != INVALID_TYPE_ID) ? opReg.store().desugaredTypeId(t) : INVALID_TYPE_ID;
        return c != INVALID_TYPE_ID && (opReg.store().isNativeClassType(c) || opReg.store().isNativeTemplateType(c));
    };
    const bool nativeOperand = isNativeOperand(binary_node.lhsType.getTypeId()) || isNativeOperand(binary_node.rhsType.getTypeId());
    // НАТИВНЫЙ свободный оператор (C++-символ — сам оператор C++): эмитится ИНФИКСОМ. Явный вызов
    // `operator…(…)` невыразим для операторов, переписываемых C++20 (`!=`/`<`/… из `==`/`<=>`), и
    // лишён ADL-контекста. Приведение операндов — то же, что у free-формы.
    if ((isFreeOperatorCall(ast::callSiteOf(binary_node).selection()) && operatorIsNativeImport(ast::callSiteOf(binary_node).selection())) || nativeOperand) {
        const std::string_view glyph = m_ectx.operatorCppGlyph(symbol);
        if (glyph.empty()) {
            // Нативный оператор без C++-формы (`//`, `===`,…): реализация не выразима инфиксом —
            // требуется привязка к свободной функции (`:= %fn`); молчаливый member-вызов запрещён.
            FAULT("native operator '{}' has no C++ infix form; bind the member to a free function with ':= %fn'", symbol);
            return;
        }
        const auto emitOperand = [&](const AstNodeBase* node, TypeId cast) {
            if (cast != INVALID_TYPE_ID) {
                emitCastOperand(node, cast);
            } else {
                m_driver.emitExpr(node);
            }
        };
        if (binary_node.m_left == nullptr && binary_node.m_right != nullptr) {
            m_ectx.append("(" + std::string(glyph) + " ");
            emitOperand(binary_node.m_right.get(), casts.empty() ? INVALID_TYPE_ID : casts[0]);
            m_ectx.append(")");
            return;
        }
        EXPECT(binary_node.m_left != nullptr && binary_node.m_right != nullptr && "native operator: expected binary operands");
        const bool twoCasts = casts.size() == 2;
        m_ectx.append("(");
        emitOperand(binary_node.m_left.get(), twoCasts ? casts[0] : INVALID_TYPE_ID);
        m_ectx.append(" " + std::string(glyph) + " ");
        emitOperand(binary_node.m_right.get(), twoCasts ? casts[1] : INVALID_TYPE_ID);
        m_ectx.append(")");
        return;
    }
    // Унарная форма (`-x`/`.~.x`): операнд в m_right, m_left пуст.
    if (binary_node.m_left == nullptr && binary_node.m_right != nullptr) {
        const TypeId cast = (casts.size() == 1) ? casts[0] : INVALID_TYPE_ID;
        const OperatorCallOperand args[] = {{binary_node.m_right.get(), cast}};
        emitUserOperatorCall(symbol, ast::callSiteOf(binary_node).selection(), args);
        return;
    }
    // Бинарная форма. member — получатель m_left (без приведения), аргумент m_right с приведением
    // (семантика материализовала ровно одну цель); free — оба операнда с приведением, если
    // материализованы (единственный кандидат без кастов — приведения не требует).
    if (isMemberOperatorCall(ast::callSiteOf(binary_node).selection())) {
        EXPECT(casts.size() == 1 && "member operator dispatch: expected one materialized operand cast");
        const OperatorCallOperand args[] = {{binary_node.m_left.get(), INVALID_TYPE_ID}, {binary_node.m_right.get(), casts[0]}};
        emitUserOperatorCall(symbol, ast::callSiteOf(binary_node).selection(), args);
        return;
    }
    const bool twoCasts = casts.size() == 2;
    EXPECT((twoCasts || casts.empty()) && "free operator dispatch: expected 0 or 2 materialized operand casts");
    const OperatorCallOperand args[] = {{binary_node.m_left.get(), twoCasts ? casts[0] : INVALID_TYPE_ID},
                                        {binary_node.m_right.get(), twoCasts ? casts[1] : INVALID_TYPE_ID}};
    emitUserOperatorCall(symbol, ast::callSiteOf(binary_node).selection(), args);
}

void ExprEmitter::emitBinaryStmtOrExpr(const Binary& binary_node) {
    // statement-root (m_ectx.m_mode.exprDepth==0, как ребёнок SemicolonStmt): текст без внешних скобок;
    // маппинг и ';' добавляет SemicolonStmt. Вложенное выражение (m_ectx.m_mode.exprDepth>0): '(lhs op rhs)'.
    const bool stmt = (m_ectx.m_mode.exprDepth == 0) || (m_ectx.m_mode.exprDepth == 1 && m_ectx.m_mode.rootBinaryUnparenthesized);
    if (stmt) {
        emitBinaryOpRaw(binary_node);
    } else {
        m_ectx.append("(");
        emitBinaryOpRaw(binary_node);
        m_ectx.append(")");
    }
}

// Оператор сравнения типов (`~`/`~~`/`~~~`/`<~`/`<~~`): статически свёрнут семантикой
// (kFolded) или требует рантайм-проверки `~` (kRuntimeNominal → trust::typeMatches<T>).
// При ошибке статической проверки семантика заменила узел на ErrorExpr (analyzeNodeTail) —
// сюда он не доходит; ничего не эмитим (диагностика НЕ дублируется).
void ExprEmitter::emitTypeCheckOp(const Binary& n) {
    m_driver.emitTypeCheckPlan(
        n.range(), n.m_typeCheck, [&](std::string_view text) { m_ectx.append(text); }, [&] { m_driver.emitExpr(n.m_left.get()); },
        [&] { m_driver.emitExpr(n.m_right.get()); });
}

// ЕДИНАЯ форма однократного вычисления операнда: `([&]{ [->RET] { auto&& TMP = (LEFT); MIDDLE }())`.
void ExprEmitter::emitSingleEval(const AstNodeBase* left, std::string_view tmp, std::string_view retType, const std::function<void()>& middle) {
    m_ectx.append("([&]");
    if (!retType.empty()) {
        m_ectx.append("() -> ");
        m_ectx.append(retType);
    }
    m_ectx.append("{ auto&& ");
    m_ectx.append(tmp);
    m_ectx.append(" = (");
    m_driver.emitExpr(left);
    m_ectx.append("); ");
    middle();
    m_ectx.append("}())");
}

// Динамический номинальный каст `~>` (см. semantic typeCastBinaryResult): статический подтип — элизия
// в `static_cast<T>`; `:Any` — runtime-проверка подтипа + getAs, провал → std::bad_cast.
void ExprEmitter::emitCastOp(const Binary& n) {
    const std::optional<std::string> cpp = m_driver.m_names.emitTypeNameForNode(n.m_right.get());
    if (!cpp.has_value()) {
        FAULT("unable to generate C++ type for a dynamic cast target");
        return;
    }
    const bool safe = (n.m_op == BinaryOp::CastSafe || n.m_op == BinaryOp::CastExactSafe);
    const bool exact = (n.m_op == BinaryOp::CastExact || n.m_op == BinaryOp::CastExactSafe);
    // Вид ссылки РЕЗУЛЬТАТА решён семантикой (`resultType`; для `?`-форм — `Optional<outcome>`):
    // кодоген следует за ним, а не пересчитывает сохранение вида по источнику.
    const TypeReadModel& castTypes = m_ectx.m_services.readTypes();
    TypeId castOutcomeId = n.resultType.getTypeId();
    if (safe) {
        const TypeId inner = optionalInnerRefOf(castTypes, castOutcomeId);
        if (inner != INVALID_TYPE_ID) {
            castOutcomeId = inner;
        }
    }
    const std::optional<RefType> castOutcomeRef = typeRefOf(castTypes.store().desugaredTypeId(castOutcomeId));
    const TypeId castLhsCanon = n.lhsType.getTypeId() != INVALID_TYPE_ID ? castTypes.store().desugaredTypeId(n.lhsType.getTypeId()) : INVALID_TYPE_ID;
    const bool srcPointeeConst = castLhsCanon != INVALID_TYPE_ID && typeRefOf(castLhsCanon).has_value() && hasPointeeConstFlag(getTypeKind(castLhsCanon));
    const std::string castTargetCpp = srcPointeeConst ? "const " + *cpp : *cpp;
    const RefOpLowering castLowering = refOperationRule(castOutcomeRef, RefOperation::kDowncast).lowering;
    // C++-имя владельца результата — из целевых фактов через единый рендер (не строкой кодогена).
    const auto castOutcomeOwnerCpp = [&]() -> std::string {
        const std::optional<std::string> owner = m_driver.m_names.emitTypeName(castOutcomeId);
        if (!owner.has_value()) {
            FAULT("unable to generate C++ owner type for a dynamic cast result");
        }
        return *owner;
    };
    if (n.m_castDowncast && castLowering == RefOpLowering::kDowncastShared) {
        // `shared<Base> ~>`/`~>?` :Der` -> `shared<Der>`: downcast сохраняет control
        // block (без среза); `~~>` — точное совпадение динамического типа (typeid).
        const std::string sh = castOutcomeOwnerCpp();
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
        if (exact) {
            m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
        }
        if (safe) {
            m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
            const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), sh);
            emitSingleEval(n.m_left.get(), "__cv", opt, [&] {
                if (exact) {
                    m_ectx.append("if (!(typeid(*__cv) == typeid(" + *cpp + "))) return " + opt + "(); return " + opt + "(trust::shared_upcast<" +
                                  castTargetCpp + ">(__cv));");
                } else {
                    m_ectx.append("auto __r = trust::shared_downcast<" + castTargetCpp + ">(__cv); if (!__r) return " + opt + "(); return " + opt +
                                  "(std::move(__r));");
                }
            });
            return;
        }
        emitSingleEval(n.m_left.get(), "__cv", sh, [&] {
            if (exact) {
                m_ectx.append("if (!(typeid(*__cv) == typeid(" + *cpp + "))) throw std::bad_cast(); return trust::shared_upcast<" + castTargetCpp + ">(__cv);");
            } else {
                m_ectx.append("auto __r = trust::shared_downcast<" + castTargetCpp + ">(__cv); if (!__r) throw std::bad_cast(); return __r;");
            }
        });
        return;
    }
    if (n.m_castDowncast && castLowering == RefOpLowering::kDowncastWeak) {
        // `weak<Base> ~>`/`~>?` :Der` -> `weak<Der>`: upgrade (`lock()`) + downcast
        // (control block сохраняется), затем обратно в наблюдатель того же вида.
        const std::string wk = castOutcomeOwnerCpp();
        m_driver.m_includes.recordRequiredInclude("@stdlib/trusted-cpp.hpp");
        m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
        if (exact) {
            m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
        }
        if (safe) {
            m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
            const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), wk);
            emitSingleEval(n.m_left.get(), "__cv", opt, [&] {
                if (exact) {
                    m_ectx.append("auto __s = (__cv).lock(); if (!__s || !(typeid(*__s) == typeid(" + *cpp + "))) return " + opt + "(); return " + opt + "(" +
                                  wk + "(trust::shared_upcast<" + castTargetCpp + ">(__s)));");
                } else {
                    m_ectx.append("auto __r = trust::weak_downcast<" + castTargetCpp + ">(__cv); if (!__r) return " + opt + "(); return " + opt + "(" + wk +
                                  "(std::move(__r)));");
                }
            });
            return;
        }
        emitSingleEval(n.m_left.get(), "__cv", wk, [&] {
            if (exact) {
                m_ectx.append("auto __s = (__cv).lock(); if (!__s || !(typeid(*__s) == typeid(" + *cpp + "))) throw std::bad_cast(); return " + wk +
                              "(trust::shared_upcast<" + castTargetCpp + ">(__s));");
            } else {
                m_ectx.append("auto __r = trust::weak_downcast<" + castTargetCpp + ">(__cv); if (!__r) throw std::bad_cast(); return " + wk + "(__r);");
            }
        });
        return;
    }
    if (n.m_castDowncast) {
        if (exact) {
            // Точный каст: runtime равенство динамического типа цели (`typeid`-identity), НЕ подтип.
            // `~>` использует `dynamic_cast` (подтип); здесь нужна точная проверка. Для `ptr`-источника
            // — `T*` (`typeid(*p) == typeid(T)`); для ref-источника — ЗНАЧЕНИЕ `T` (копия).
            m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
            if (castLowering == RefOpLowering::kDowncastPtr) {
                const std::string ptr = castTargetCpp + "*";
                if (safe) {
                    m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
                    const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), ptr);
                    emitSingleEval(n.m_left.get(), "__cv", opt, [&] {
                        m_ectx.append("if (!(typeid(*__cv) == typeid(" + *cpp + "))) return " + opt + "(); return " + opt + "(static_cast<" + ptr +
                                      ">(__cv));");
                    });
                    return;
                }
                emitSingleEval(n.m_left.get(), "__cv", ptr, [&] {
                    m_ectx.append("if (!(typeid(*__cv) == typeid(" + *cpp + "))) throw std::bad_cast(); return static_cast<" + ptr + ">(__cv);");
                });
                return;
            }
            if (safe) {
                m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
                const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), *cpp);
                emitSingleEval(n.m_left.get(), "__cv", opt, [&] {
                    m_ectx.append("if (!(typeid(__cv) == typeid(" + *cpp + "))) return " + opt + "(); return " + opt + "(" + *cpp + "(__cv));");
                });
                return;
            }
            emitSingleEval(n.m_left.get(), "__cv", *cpp,
                           [&] { m_ectx.append("if (!(typeid(__cv) == typeid(" + *cpp + "))) throw std::bad_cast(); return " + *cpp + "(__cv);"); });
            return;
        }
        // Downcast. Для `ptr`-источника результат — `T*` (`dynamic_cast<T*>`); для ссылочного/
        // значение-источника — ЗНАЧЕНИЕ `T` (`dynamic_cast<T&>`; провал → std::bad_cast).
        if (castLowering == RefOpLowering::kDowncastPtr) {
            m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
            const std::string ptr = castTargetCpp + "*";
            if (safe) {
                m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
                const std::string optT = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), ptr);
                emitSingleEval(n.m_left.get(), "__cv", optT, [&] { m_ectx.append("return " + optT + "(dynamic_cast<" + ptr + ">(__cv));"); });
                return;
            }
            emitSingleEval(n.m_left.get(), "__cv", ptr,
                           [&] { m_ectx.append("auto* __r = dynamic_cast<" + ptr + ">(__cv); if (__r == nullptr) throw std::bad_cast(); return __r;"); });
            return;
        }
        m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
        // `dynamic_cast` на ссылке сохраняет константность источника (`const Base&` → `const Derived&`),
        // иначе получится снятие const (ошибка компиляции C++). Результат — значение `T` (копия).
        const std::string ref = (isConstView(n.lhsType) || srcPointeeConst ? std::string("const ") : std::string()) + *cpp + "&";
        if (safe) {
            m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
            const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), *cpp);
            emitSingleEval(n.m_left.get(), "__cv", opt,
                           [&] { m_ectx.append("try { return " + opt + "(dynamic_cast<" + ref + ">(__cv)); } catch (...) { return " + opt + "(); }"); });
            return;
        }
        emitSingleEval(n.m_left.get(), "__cv", *cpp,
                       [&] { m_ectx.append("try { return " + *cpp + "(dynamic_cast<" + ref + ">(__cv)); } catch (...) { throw std::bad_cast(); }"); });
        return;
    }
    if (n.m_castStatic) {
        // Статически доказанный каст: результат — `T*` для `ptr`-источника, `shared<T>`/`weak<T>` для
        // одноимённых ссылок (ковариантный ctor сохраняет control block), иначе ЗНАЧЕНИЕ `T`.
        // `~>?` оборачивает результат в `std::optional<T>`.
        std::string cppTarget;
        if (castOutcomeRef.has_value()) {
            cppTarget = castOutcomeOwnerCpp();
        } else {
            cppTarget = *cpp;
        }
        if (safe) {
            m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
            const std::string optT = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), cppTarget);
            m_ectx.append(optT + "(static_cast<" + cppTarget + ">(");
            m_driver.emitExpr(n.m_left.get());
            m_ectx.append("))");
        } else {
            m_ectx.append("static_cast<" + cppTarget + ">(");
            m_driver.emitExpr(n.m_left.get());
            m_ectx.append(")");
        }
        return;
    }
    // Источник — `:Any`: проверка подтипа по trust-тегу + типизированное извлечение (однократное
    // вычисление источника во временной `__cv`).
    const TypeId runtimeTarget = m_driver.m_names.toRuntimeType(QualType::fromTypeId(n.m_castTarget)).getTypeId();
    // Для `~~>` — точное совпадение trust-тега (identity), для `~>` — подтип.
    const std::string match = exact ? ("trust::anyTypeMatchesExactly<" + *cpp + ">(__cv, " + runtimeTypeIdLiteral(runtimeTarget) + ")")
                                    : ("trust::anyTypeMatches<" + *cpp + ">(__cv, " + runtimeTypeIdLiteral(runtimeTarget) + ")");
    m_driver.m_includes.recordRequiredInclude("@trust/type_info.hpp");
    if (safe) {
        // `~>?`: значение или пусто — `std::optional<T>` (провал → `std::optional<T>()`).
        m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
        const std::string opt = optionalTypeCpp(castTypes, m_ectx.cppFactsView(), *cpp);
        emitSingleEval(n.m_left.get(), "__cv", opt,
                       [&] { m_ectx.append("if (!" + match + ") return " + opt + "(); return " + opt + "(__cv.getAs<" + *cpp + ">());"); });
        return;
    }
    m_driver.m_includes.recordRequiredInclude("#include <typeinfo>");
    emitSingleEval(n.m_left.get(), "__cv", *cpp, [&] { m_ectx.append("if (!" + match + ") throw std::bad_cast(); return __cv.getAs<" + *cpp + ">();"); });
}

// Coalescing `a ?? b` (`Optional<T>`): значение левого (если есть) либо правый операнд. Левый
// вычисляется РОВНО ОДИН раз (низкоуровневая лямбда с `auto&&`), результат — значение `T`.
void ExprEmitter::emitCoalesce(const Binary& n) {
    EXPECT(n.m_left && n.m_right && "coalesce operator ?? requires two operands");
    m_driver.m_includes.recordUsedType(optionalBuiltinType(m_ectx.m_services.readTypes()));
    emitSingleEval(n.m_left.get(), "__co", {}, [&] {
        m_ectx.append("return __co.has_value() ? *__co : (");
        m_driver.emitExpr(n.m_right.get());
        m_ectx.append(");");
    });
}

void ExprEmitter::visit_CoalesceOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

// Динамический номинальный каст `~>`/`~>?` (Kind CastOp): диспетчер опкода выбирает static-элизию
// или runtime `:Any`-каст внутри emitBinaryOpRaw (`isCastOp`).
void ExprEmitter::visit_CastOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

// AwaitExpr - корутинное ожидание как ВЫРАЖЕНИЕ: `co_await <operand>`.
// Операнд frame-типа потребляется (`std::move`): правило материализовано семантикой в
// `m_moveOperand` (frame-тип awaitable только как rvalue), кодоген метки типов не перечитывает.
void ExprEmitter::visit_AwaitExpr(const AwaitExpr& n) {
    if (!n.m_value) {
        FAULT("coroutine await has no operand");
        return;
    }
    // `co_await` — корутины, C++20; гейт целевого стандарта (fail-closed).
    m_ectx.append("co_await ");
    if (n.m_moveOperand) {
        m_driver.m_includes.recordRequiredInclude("#include <utility>");
        m_ectx.append("std::move(");
        m_driver.emitExpr(n.m_value.get());
        m_ectx.append(")");
    } else {
        m_driver.emitExpr(n.m_value.get());
    }
}

void ExprEmitter::visit_Attr(const Sequence& node) {
    // Атрибут привязан к узлу-владельцу и эмитится его хелперами; автономного вывода нет.
    skipNode(node);
}

void ExprEmitter::visit_Parameter(const Parameter& node) {
    skipNode(node);
}

void ExprEmitter::visit_TemplateParam(const TemplateParam& node) {
    skipNode(node);
}

void ExprEmitter::visit_Capture(const Capture& node) {
    skipNode(node);
}

void ExprEmitter::visit_PositionalArgument(const CallArgument& node) {
    skipNode(node);
}

void ExprEmitter::visit_NamedArgument(const CallArgument& node) {
    skipNode(node);
}

void ExprEmitter::visit_DictElement(const ElementMember& node) {
    skipNode(node);
}

void ExprEmitter::visit_VariantMember(const ElementMember& node) {
    skipNode(node);
}

void ExprEmitter::visit_EnumMember(const ElementMember& node) {
    skipNode(node);
}

void ExprEmitter::visit_EnumMemberList(const Sequence& node) {
    skipNode(node);
}

void ExprEmitter::visit_TypeSetMember(const TypeSetMember& node) {
    faultUnexpectedKind("CppTranspiler", node);
}

void ExprEmitter::visit_LastResultRef(const SystemRefExpr& node) {
    FAULT("LastResultRef ('$^') must be rewritten by semantic analysis before code generation");
}

void ExprEmitter::visit_ParentRef(const SystemRefExpr& node) {
    faultUnexpectedKind("CppTranspiler", node);
}

void ExprEmitter::visit_ArgsDictRef(const SystemRefExpr& node) {
    faultUnexpectedKind("CppTranspiler", node);
}

void ExprEmitter::visit_ArgRefExpr(const ArgRefExpr& node) {
    (void)node;
    FAULT("ArgRefExpr must be resolved by semantic analysis before code generation");
}

void ExprEmitter::visit_SelfExpr(const SelfExpr& node) {
    // Текущий объект `$0` в теле метода: эмитит выражение приёмника (C++ `(*this)`).
    // Вне метода selfExpr пуст - `$0` недопустим.
    EXPECT(!m_ectx.m_output.selfExpr.empty() && "`$0` (current object) is only valid inside a method");
    m_driver.emitExprText(m_ectx.m_output.selfExpr);
    (void)node;
}

void ExprEmitter::visit_ContextTypeValue(const ContextTypeValue& node) {
    // `:$0` — значение рантайм-дескриптора текущего объекта (полиморфно: `typeid(*this)`).
    // Приёмник доступен только в теле метода-члена (как `$0` без ведущего `:`).
    EXPECT(!m_ectx.m_output.selfExpr.empty() && "`:$0` (runtime type of the current object) is only valid inside a method");
    m_driver.m_includes.recordRequiredInclude("@trust/type_info.hpp");
    m_driver.emitExprText("trust::runtimeTypeInfoOf(typeid(" + m_ectx.m_output.selfExpr + "))");
}

void ExprEmitter::visit_TypeInfoRef(const TypeInfoExpr& node) {
    // Значение `:MetaInfo` отражаемого типа: identity и каноническое имя известны на компиляции —
    // рантайм-дескриптор не нужен (имя — строковый литерал узла).
    EXPECT(node.referentTypeId != INVALID_TYPE_ID && "TypeInfoRef: reflected type identity must be resolved");
    m_driver.m_includes.recordRequiredInclude("@trust/meta_info.hpp");
    const std::string name = utils::escapeCppString(std::string(node.text()));
    m_driver.emitExprText("trust::MetaInfo{trust::TypeId::fromRaw(" + std::to_string(node.referentTypeId.raw()) + "ULL), \"" + name + "\"}");
}

} // namespace trust
