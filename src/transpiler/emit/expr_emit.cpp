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
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/group.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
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
/// Внутренний ссылочный тип optional-цели (`Optional<Shared<T>>` и т.п.); INVALID — нет.
TypeId optionalInnerRefOf(const TypeReadModel& types, TypeId id) {
    if (id == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const auto* opt = types.store().getTypeDataAs<NativeTemplateTypeData>(types.store().desugaredTypeId(id));
    const TypeId base = types.findType(type_category::Optional).value_or(INVALID_TYPE_ID);
    if (opt == nullptr || opt->templateOf == INVALID_TYPE_ID || base == INVALID_TYPE_ID || opt->args.size() != 1 ||
        types.store().desugaredTypeId(opt->templateOf) != types.store().desugaredTypeId(base)) {
        return INVALID_TYPE_ID;
    }
    return typeRefOf(types.store().desugaredTypeId(opt->args[0])) == RefType::kValue ? INVALID_TYPE_ID : opt->args[0];
}

/// C++-оператор для trust-операции: совпадает с trust-глифом ВЕЗДЕ, кроме битовых/сдвиговых
/// (`.&.`/`.|.`/`.^.`/`.<.`/`.>>.`) - их trust-глифы C++-операторами не являются. Сдвиг `.>.`
/// (всегда логический) требует приведения к беззнаковому типу и обрабатывается отдельно в
/// `emitBinaryOpRaw` (зависит от типа операнда, а не только от opcode).
std::string_view cppBinaryOperator(BinaryOp op) noexcept {
    switch (op) {
    case BinaryOp::BitAnd:
        return "&";
    case BinaryOp::BitOr:
        return "|";
    case BinaryOp::BitXor:
        return "^";
    case BinaryOp::Shl:
        return "<<";
    case BinaryOp::Shr:
        return ">>";
    default:
        return binaryOpSpelling(op);
    }
}
} // namespace

void ExprEmitter::emitCheckedDiv(const Binary& binary_node, bool compoundAssign) {
    // Целочисленное деление/остаток: проверка нулевого делителя и `INT_MIN / -1` (UB) -> OutcomeMinus.
    // Проверка безусловна (не зависит от -foverflow-check): деление на ноль не «wrap-арифметика».
    const bool remainder = binary_node.m_op == BinaryOp::Mod || binary_node.m_op == BinaryOp::ModAssign;
    const std::string langOp = remainder ? (compoundAssign ? "%=" : "%") : (compoundAssign ? "//=" : "//");
    m_driver.m_type.recordRequiredInclude("@stdlib/outcomes.hpp");
    m_driver.m_type.recordRequiredInclude("@trust/assert.hpp");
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
    m_ectx.append("); if (__r == 0) throw trust::OutcomeMinus(" + zeroMsg + "); "
                  "if (__r == -1) { int64_t __q = 0; if (__builtin_sub_overflow(static_cast<int64_t>(0), __l, &__q)) throw "
                  "trust::OutcomeMinus(" + ovMsg + "); return " +
                  (remainder ? std::string("static_cast<int64_t>(0)") : std::string("__q")) + "; } return __l " + (remainder ? "%" : "/") + " __r; }())");
}

void ExprEmitter::emitBinaryOpRaw(const Binary& binary_node) {
    // Логическое отрицание `!x` — унарный оператор: без бинарных пробелов.
    if (binary_node.m_op == BinaryOp::LogicalNot && !binary_node.m_left && binary_node.m_right) {
        const bool needParens = binary_node.m_right->is<Binary>();
        m_ectx.append(needParens ? "!(" : "!");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        if (needParens) {
            m_ectx.append(")");
        }
        return;
    }
    // Поразрядное отрицание `.~.x` — унарный префикс (операнд в m_right): C++ `~`.
    if (binary_node.m_op == BinaryOp::BitNot && !binary_node.m_left && binary_node.m_right) {
        const bool needParens = binary_node.m_right->is<Binary>();
        m_ectx.append(needParens ? "~(" : "~");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        if (needParens) {
            m_ectx.append(")");
        }
        return;
    }
    // Сдвиг `.>.` — ВСЕГДА логический (независимо от знака типа): приводим LHS к беззнаковому
    // типу той же ширины, тогда C++ `>>` даёт логический сдвиг. Отдельная ветка, т.к. зависит от
    // типа операнда, а не только от opcode.
    if (binary_node.m_op == BinaryOp::ShrAlt && binary_node.m_left && binary_node.m_right) {
        const auto uns = m_driver.m_type.emitTypeName(binary_node.lhsType.getTypeId());
        if (!uns) {
            m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen,
                                     "unable to generate C++ type for logical right shift operand");
            return;
        }
        m_driver.m_type.recordRequiredInclude("#include <type_traits>");
        m_ectx.append("static_cast<std::make_unsigned_t<" + *uns + ">>(");
        emitBinaryOperand(binary_node.m_left.get(), binary_node.lhsType.getTypeId(), binary_node.commonType.getTypeId());
        m_ectx.append(") >> ");
        emitBinaryOperand(binary_node.m_right.get(), binary_node.rhsType.getTypeId(), binary_node.commonType.getTypeId());
        return;
    }
    // Логический XOR в C++ отсутствует как отдельный оператор: для Bool используйте `a != b`.
    const auto op = cppBinaryOperator(binary_node.m_op);
    // Присваивание в Optional<Shared<T>>/Optional<Unique<T>>: C++ optional присваивает
    // только готовый внутренний тип; значение оборачивается явно.
    if (binary_node.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(binary_node.m_op) && binary_node.m_left && binary_node.m_right) {
        const TypeId inner = optionalInnerRefOf(m_ectx.m_services.readTypes(), binary_node.lhsType.getTypeId());
        if (inner != INVALID_TYPE_ID) {
            m_driver.emitExpr(binary_node.m_left.get());
            m_ectx.append(" = ");
            if (binary_node.m_right->kind() == ParserToken::Kind::RefMakeExpr) {
                m_driver.emitExpr(binary_node.m_right.get());
            } else {
                const auto innerCpp = m_driver.m_type.emitTypeName(inner);
                if (!innerCpp) {
                    m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen,
                                             "unable to generate C++ type for optional reference assignment");
                    return;
                }
                m_ectx.append(*innerCpp + "(");
                m_driver.emitExpr(binary_node.m_right.get());
                m_ectx.append(")");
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
        const auto altCpp = m_driver.m_type.emitTypeName(binary_node.rhsType.getTypeId());
        if (!altCpp) {
            m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for a variant alternative assignment");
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
    // Инкремент/декремент (`++`/`--`) - унарная мутация-выражение: своя эмиссия.
    if (isIncDecOp(binary_node.m_op)) {
        emitIncDec(binary_node);
        return;
    }
    // Оператор сравнения типов (`<~`/`~~`/`~~~`): статически свёрнут семантикой в константу.
    if (isTypeCheckOp(binary_node.m_op)) {
        emitTypeCheckOp(binary_node);
        return;
    }
    // Перегруженный пользовательский оператор либо СВОБОДНЫЙ оператор модуля: семантика выбрала
    // конкретную сигнатуру/объявление - эмитим explicit member/free вызов с приведением операндов
    // (C++ не должен выбирать; свободный оператор к тому же живёт в trust-namespace).
    // Свободный оператор объявлен в trust-namespace (модуль в имя не входит): семантика выбрала
    // конкретную сигнатуру/объявление - эмитим explicit free-вызов с приведением операндов.
    const bool isolatedOperator = binary_node.resolvedOperatorIsFree;
    if (binary_node.resolvedOperatorSignature != INVALID_TYPE_ID || isolatedOperator) {
        emitOperatorDispatch(binary_node);
        return;
    }
    // Swap `x :=: y` / `var :=: _`: интринсик обмена/перемещения.
    //   `a :=: b` → std::swap(c_a, c_b) (совместимые типы, не обязательно ссылки);
    //   `var :=: _` → std::move(c_var) (перемещение значения в discard).
    if (isSwapOp(binary_node.m_op)) {
        const bool moveDiscard = binary_node.m_right && binary_node.m_right->kind() == ParserToken::Kind::Ident && requiredText(*binary_node.m_right) == "_";
        if (moveDiscard) {
            // `x :=: _` - перемещение значения в discard. МАТЕРИАЛИЗУЕМ временное: move-ctor
            // вызывается РЕАЛЬНО, временное разрушается в конце блока. Для владеющих ссылок
            // (Unique/Shared) это освобождает ресурс, x остаётся moved-from; для тривиальных
            // типов результат по значению не меняется. Блок - немедленное разрушение (не конец
            // функции); имя уникально (__trust_discard_N). Форма `std::move(x);` без
            // материализации - no-op (отбрасываемый xvalue не вызывает move).
            const std::string tmp = "__trust_discard_" + std::to_string(m_discardCounter++);
            m_ectx.append("{ auto " + tmp + " = std::move(");
            m_driver.emitExpr(binary_node.m_left.get());
            m_ectx.append("); (void)" + tmp + "; }");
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
    // runtime trust::OutcomeMinus (ловится try/{-...-}).
    if (overflowCheckArith(binary_node)) {
        emitCheckedArith(binary_node);
        return;
    }
    // Целочисленное деление/остаток — проверка нулевого делителя (единый классификатор).
    // `//=`/`%=` — только statement (присваивание); как вложенное выражение не используется.
    if (runtimeCheckOf(binary_node) == RuntimeCheckKind::kDivZero && (!isCompoundAssignOp(binary_node.m_op) || m_ectx.m_mode.exprDepth == 0)) {
        emitCheckedDiv(binary_node, /*compoundAssign=*/isCompoundAssignOp(binary_node.m_op));
    } else {
        // LHS: для простого присвоения "=" - это адрес хранения (any_cast неприменим);
        // иначе (арифметика/составные) - значение, может требовать извлечения значения из носителя.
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
            auto cpp = m_driver.m_type.emitTypeName(castType);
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
                    m_driver.m_type.recordUsedType(operandType);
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
    auto cpp = m_driver.m_type.emitTypeName(paramType);
    EXPECT(cpp && !cpp->empty() && "operator dispatch: cannot emit the declared parameter type");
    m_ectx.append("static_cast<" + *cpp + ">(");
    m_driver.emitExpr(operand);
    m_ectx.append(")");
}

void ExprEmitter::emitOperatorDispatch(const Binary& binary_node) {
    const std::string_view symbol = binaryOpSpelling(binary_node.m_op);
    // Цели приведений материализованы СЕМАНТИКОЙ (argCasts): форма member - 1 (правый
    // операнд), free - 2 (левый, правый). Неперегруженный свободный оператор кастов не несёт:
    // в его namespace ровно один кандидат, приведение не требуется.
    if (binary_node.resolvedOperatorIsMember) {
        const std::string cppOp = m_ectx.operatorCppName(symbol, std::string_view{});
        EXPECT(!cppOp.empty() && "operator dispatch: unknown operator symbol");
        EXPECT(binary_node.argCasts.size() == 1 && "member operator dispatch: expected one materialized operand cast");
        m_ectx.append("((");
        m_driver.emitExpr(binary_node.m_left.get());
        m_ectx.append(")." + cppOp + "(");
        emitCastOperand(binary_node.m_right.get(), binary_node.argCasts[0]);
        m_ectx.append("))");
        return;
    }
    const std::string cppOp = m_ectx.operatorCppName(symbol, binary_node.resolvedOperatorNamespace);
    EXPECT(!cppOp.empty() && "operator dispatch: unknown operator symbol");
    m_ectx.append("(" + cppOp + "(");
    if (binary_node.argCasts.size() == 2) {
        emitCastOperand(binary_node.m_left.get(), binary_node.argCasts[0]);
        m_ectx.append(", ");
        emitCastOperand(binary_node.m_right.get(), binary_node.argCasts[1]);
    } else {
        EXPECT(binary_node.argCasts.empty() && "free operator dispatch: expected 0 or 2 materialized operand casts");
        m_driver.emitExpr(binary_node.m_left.get());
        m_ectx.append(", ");
        m_driver.emitExpr(binary_node.m_right.get());
    }
    m_ectx.append("))");
}

void ExprEmitter::emitBinaryStmtOrExpr(const Binary& binary_node) {
    // statement-root (m_ectx.m_mode.exprDepth==0, как ребёнок SemicolonStmt): текст без внешних скобок;
    // маппинг и ';' добавляет SemicolonStmt. Вложенное выражение (m_ectx.m_mode.exprDepth>0): '(lhs op rhs)'.
    const bool stmt = (m_ectx.m_mode.exprDepth == 0);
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
        n.range(), n.m_typeCheck, [&](std::string_view text) { m_ectx.append(text); },
        [&] { m_driver.emitExpr(n.m_left.get()); }, [&] { m_driver.emitExpr(n.m_right.get()); });
}

// AwaitExpr - корутинное ожидание как ВЫРАЖЕНИЕ: `co_await <operand>`.
// Операнд frame-типа потребляется (`std::move`): правило материализовано семантикой в
// `m_moveOperand` (frame-тип awaitable только как rvalue), кодоген метки типов не перечитывает.
void ExprEmitter::visit_AwaitExpr(const AwaitExpr& n) {
    if (!n.m_value) {
        m_ectx.m_services.report(n.range(), trust::transpiler::DiagId::Codegen, "coroutine await has no operand");
        return;
    }
    m_ectx.append("co_await ");
    if (n.m_moveOperand) {
        m_driver.m_type.recordRequiredInclude("#include <utility>");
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

void ExprEmitter::visit_ArgNode(const ArgNode& node) {
    // Системное имя текущего объекта `$0` (лексер: токен ARGUMENT) в теле метода: эмитит
    // выражение приёмника (C++ `(*this)`). Вне метода selfExpr пуст - `$0` недопустим.
    if (std::string_view(requiredText(node)) == "$0") {
        EXPECT(!m_ectx.m_output.selfExpr.empty() && "`$0` (current object) is only valid inside a method");
        m_driver.emitExprText(m_ectx.m_output.selfExpr);
        return;
    }
    // Значения аргументов эмитит emitCallArgValues; автономный ArgNode не выводится.
    skipNode(node);
}

} // namespace trust
