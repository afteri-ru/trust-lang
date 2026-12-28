// ExprEmitter: Арифметика с контролем переполнения (+,-,*,+=,-=,*=), ++/--, append и
// visitors арифметических/битовых/сравнения/логических операторов.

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
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "target/target.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "utils/error.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {

// Целевой примитив ПРОВЕРЯЕМОЙ операции по opcode (value/assign формы `+ - *`, унарный `-`).
// Написание builtin — единый владелец `TargetContract::cppOverflowBuiltin` ([target.facts-owner]).
std::string_view overflowBuiltinOf(BinaryOp op) {
    switch (op) {
    case BinaryOp::Add:
    case BinaryOp::AddAssign:
        return TargetContract::cppOverflowBuiltin(ArithOverflowOp::kAdd);
    case BinaryOp::Sub:
    case BinaryOp::SubAssign:
        return TargetContract::cppOverflowBuiltin(ArithOverflowOp::kSub);
    case BinaryOp::Mul:
    case BinaryOp::MulAssign:
        return TargetContract::cppOverflowBuiltin(ArithOverflowOp::kMul);
    default:
        break;
    }
    FAULT("overflowBuiltinOf: node is not a checked-arithmetic opcode");
}

// Строковые ЛИТЕРАЛЫ: в позиции аргумента шаблонного примитива/оператора вывод типа не проходит
// (`str_repeat("-", n)` вывел бы `char[N]`; `"-" + "-"` — арифметика указателей). Такие операнды
// оборачиваются в свой C++-тип кодогеном строковых операторов.
bool isStringLiteralNode(const AstNodeBase* n) {
    return n != nullptr && is_string_literal_kind(n->kind());
}

} // namespace

// Классификацию «контролируемая знаковая машинная арифметика» (+,-,* и +=,-=,*=) владеет
// СЕМАНТИКА и кладёт готовый признак в Binary::m_overflowCheck; ФОРМУ защиты (+ политику
// `-foverflow-check`) — единый `arithmeticGuardFormOf` (analysis/runtime_checks.hpp). Диапазон
// проверки - тип ПРИЁМНИКА: для value-позиции это commonType, для составного присваивания - тип
// ячейки (``&lhs``), поэтому узкие Int8/Int16 и inferred-цели проверяются единообразно. На
// переполнение - runtime std::overflow_error (ловится try/{|...|}). Реализация проверяемой формы —
// целевой примитив `TargetContract::cppOverflowBuiltin` (GCC/Clang builtin), не хардкод кодогена.

bool ExprEmitter::overflowCheckArith(const Binary& b) {
    // ЕДИНЫЙ владелец «нужна ли защита» — `arithmeticGuardFormOf` (классификация + политика).
    if (m_ectx.m_mode.inDefaultArg) {
        return false; // default-аргумент: только обычное C++-выражение, без лямбд/throw
    }
    return arithmeticGuardFormOf(b, m_ectx.m_behavioral.overflowCheck) == ArithmeticGuardForm::kOverflow;
}

void ExprEmitter::emitCheckedArith(const Binary& b) {
    // Переполнение знаковой машинной арифметики -> std::overflow_error (<stdexcept>).
    m_driver.m_includes.recordRequiredInclude("#include <stdexcept>");
    m_driver.m_includes.recordRequiredInclude("@trust/assert.hpp");
    const std::string op = std::string(binaryOpSpelling(b.m_op));
    const std::string builtin(overflowBuiltinOf(b.m_op));
    const std::optional<std::string> cppT = m_driver.m_names.emitTypeName(b.commonType.getTypeId());
    // Инвариант: знаковое машинное целое всегда имеет C++-имя. Нарушение — ICE: проверка
    // переполнения не подменяется арифметикой без неё (иначе safety-проверка молча исчезает).
    if (!cppT) {
        FAULT_ID("transpiler.overflow.type_unavailable", "overflow-check: cannot resolve C++ type of integer arithmetic");
    }
    const std::string T = std::move(*cppT);

    // Унарный минус: 0 - x в типе T; на переполнении (-INT_MIN) - std::overflow_error.
    if (!b.m_left && b.m_right) {
        m_ectx.append("([&]{ " + T + " __a = ");
        emitBinaryOperand(b.m_right.get(), b.rhsType.getTypeId(), b.commonType.getTypeId());
        const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), b.range());
        const std::string msgPrefix = (loc.line > 0 && !loc.file.empty())
                                          ? "trust::formatMessage(\"" + utils::escapeCppString(loc.file) + "\", " + std::to_string(loc.line) + ", "
                                          : std::string("std::string(");
        const std::string unaryMsg = msgPrefix + "\"integer overflow in unary '-'\")";
        m_ectx.append("; " + T + " __r; if (" + builtin + "(static_cast<" + T + ">(0), __a, &__r)) throw std::overflow_error(" + unaryMsg +
                      "); return __r; }())");
        return;
    }

    if (!isCompoundAssignOp(b.m_op)) {
        // Value-позиция: нет lvalue-приёмника, поэтому лямбда-IIFE вводит локальные __a/__b/__r
        // (сугубо кодген-локальные для &out детектора; не семантические временные - те создаёт
        // только lowering). Операнды кастуются в commonType как в обычной арифметике.
        m_ectx.append("([&]{ " + T + " __a = ");
        emitBinaryOperand(b.m_left.get(), b.lhsType.getTypeId(), b.commonType.getTypeId());
        m_ectx.append("; " + T + " __b = ");
        if (b.m_right) {
            emitBinaryOperand(b.m_right.get(), b.rhsType.getTypeId(), b.commonType.getTypeId());
        }
        const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), b.range());
        const std::string msgPrefix = (loc.line > 0 && !loc.file.empty())
                                          ? "trust::formatMessage(\"" + utils::escapeCppString(loc.file) + "\", " + std::to_string(loc.line) + ", "
                                          : std::string("std::string(");
        const std::string valueMsg = msgPrefix + "\"integer overflow in '" + op + "'\")";
        m_ectx.append("; " + T + " __r; if (" + builtin + "(__a, __b, &__r)) throw std::overflow_error(" + valueMsg + "); return __r; }())");
        return;
    }

    // Составное присваивание (+=,-=,*=): приёмник-адрес = lhs, БЕЗ лямбды и временных.
    // Проверяемый диапазон берётся из ТИПА ЯЧЕЙКИ (*res = &lhs): для Int8/Int16 это диапазон
    // цели, для inferred-цели - расширенный тип хранения. lhs эмитится несколько раз - как
    // и в существующей ветке //= (принятое ограничение для простых lvalue-целей).
    m_ectx.append("(" + builtin + "(");
    m_driver.emitExpr(b.m_left.get());
    m_ectx.append(", ");
    if (b.m_right) {
        emitBinaryOperand(b.m_right.get(), b.rhsType.getTypeId(), b.commonType.getTypeId());
    }
    m_ectx.append(", &");
    m_driver.emitExpr(b.m_left.get());
    const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), b.range());
    const std::string msgPrefix = (loc.line > 0 && !loc.file.empty())
                                      ? "trust::formatMessage(\"" + utils::escapeCppString(loc.file) + "\", " + std::to_string(loc.line) + ", "
                                      : std::string("std::string(");
    const std::string compoundMsg = msgPrefix + "\"integer overflow in '" + op + "'\")";
    m_ectx.append(") ? throw std::overflow_error(" + compoundMsg + ") : ");
    m_driver.emitExpr(b.m_left.get());
    m_ectx.append(")");
}

// Инкремент/декремент `++`/`--`. Префикс (`++x`/`--x`) возвращает НОВОЕ значение (эквивалент
// `x += 1`/`x -= 1`); постфикс (`x++`/`x--`) - СТАРОЕ, которое материализует низкоуровневая
// C++-лямбда (как интринсик `x :=: _`; это НЕ языковая временная - семантических временных
// транспилятор не создаёт). Цель - lvalue: постфикс хранит её в m_left, префикс - в m_right.
// Контроль переполнения (знаковая машинная арифметика, Binary::m_overflowCheck ±1) - как у
// `+=`/`-=`: __builtin_*_overflow, на переполнении throw std::overflow_error.
void ExprEmitter::emitIncDec(const Binary& b) {
    const AstNodeBase* target = b.m_left ? b.m_left.get() : b.m_right.get();
    const bool postfix = isPostfixIncDecOp(b.m_op);
    const bool inc = isIncrementOp(b.m_op);
    const std::string builtin(overflowBuiltinOf(inc ? BinaryOp::Add : BinaryOp::Sub));
    const std::string asg = inc ? " += 1" : " -= 1";
    // Пользовательский operator++/operator--: факт «объявленный оператор» решён СЕМАНТИКОЙ
    // (`selection` на узле); кодоген его ТОЛЬКО читает и эмитит EXPLICIT-вызов выбранной
    // перегрузки (member/free) — C++ не переразрешает оператор повторно ([fact.owner]/[fact.single-derivation]/[backend.no-reanalysis]).
    if (isOperatorCall(ast::callSiteOf(b).axes())) {
        EXPECT(ast::callSiteOf(b).callee().isValid() && "user ++/-- emission: operator selection has no DeclId ([call.single-entity-and-axes])");
        EXPECT(target != nullptr && "user ++/-- emission: operand is missing");
        const std::string_view sym = binaryOpSpelling(b.m_op); // "++" | "--"
        // Нативный получатель (класс/шаблон): C++ `++`/`--` корректен и для member-, и для
        // free-оператора; явный `(x).operator++()` невыразим для free-формы (std-типы).
        const TypeReadModel& incReg = m_ectx.m_services.readTypes();
        const auto incNative = [&](TypeId t) {
            const TypeId c = (t != INVALID_TYPE_ID) ? incReg.store().desugaredTypeId(t) : INVALID_TYPE_ID;
            return c != INVALID_TYPE_ID && (incReg.store().isNativeClassType(c) || incReg.store().isNativeTemplateType(c));
        };
        if (incNative(b.lhsType.getTypeId()) || incNative(b.rhsType.getTypeId())) {
            const char* op = inc ? "++" : "--";
            if (postfix) {
                m_ectx.append("((");
                m_driver.emitExpr(target);
                m_ectx.append(std::string(")") + op + ")");
            } else {
                m_ectx.append(std::string("(") + op + "(");
                m_driver.emitExpr(target);
                m_ectx.append("))");
            }
            return;
        }
        const std::string_view ns =
            isFreeOperatorCall(ast::callSiteOf(b).selection()) ? operatorNamespacePath(ast::callSiteOf(b).selection()) : std::string_view{};
        const std::string cppOp = m_ectx.operatorCppName(sym, ns);
        EXPECT(!cppOp.empty() && "user ++/-- emission: unknown operator symbol");
        if (isMemberOperatorCall(ast::callSiteOf(b).selection())) {
            // member-форма: получатель — сам операнд; postfix несёт dummy `int` (0).
            m_ectx.append("((");
            m_driver.emitExpr(target);
            m_ectx.append(")." + cppOp + "(");
            if (postfix) {
                m_ectx.append("0");
            }
            m_ectx.append("))");
        } else {
            // free-форма: квалифицированный вызов в namespace модуля объявления; postfix — dummy 0.
            m_ectx.append("(" + cppOp + "(");
            m_driver.emitExpr(target);
            if (postfix) {
                m_ectx.append(", 0");
            }
            m_ectx.append("))");
        }
        return;
    }
    // Признак контролируемой арифметики владеет СЕМАНТИКА (typeBinaryResult -> m_overflowCheck);
    // ФОРМУ защиты — единый `arithmeticGuardFormOf` (классификация + политика).
    EXPECT(b.m_overflowCheck.has_value() && "overflow-check flag must be resolved by semantic");
    const bool checked = !m_ectx.m_mode.inDefaultArg && arithmeticGuardFormOf(b, m_ectx.m_behavioral.overflowCheck) == ArithmeticGuardForm::kOverflow;

    if (!checked) {
        if (!postfix) {
            m_ectx.append("(");
            m_driver.emitExpr(target);
            m_ectx.append(asg + ")");
        } else {
            m_ectx.append("([&]{ auto __t = ");
            m_driver.emitExpr(target);
            m_ectx.append("; ");
            m_driver.emitExpr(target);
            m_ectx.append(asg + "; return __t; }())");
        }
        return;
    }

    m_driver.m_includes.recordRequiredInclude("#include <stdexcept>");
    m_driver.m_includes.recordRequiredInclude("@trust/assert.hpp");
    const SourceLocation loc = sourceLocation(m_ectx.m_services.source(), b.range());
    const std::string msgPrefix = (loc.line > 0 && !loc.file.empty())
                                      ? "trust::formatMessage(\"" + utils::escapeCppString(loc.file) + "\", " + std::to_string(loc.line) + ", "
                                      : std::string("std::string(");
    const std::string msg = msgPrefix + "\"integer overflow in '" + std::string(binaryOpSpelling(b.m_op)) + "'\")";
    if (!postfix) {
        m_ectx.append("(" + builtin + "(");
        m_driver.emitExpr(target);
        m_ectx.append(", 1, &");
        m_driver.emitExpr(target);
        m_ectx.append(") ? throw std::overflow_error(" + msg + ") : ");
        m_driver.emitExpr(target);
        m_ectx.append(")");
    } else {
        m_ectx.append("([&]{ auto __t = ");
        m_driver.emitExpr(target);
        m_ectx.append("; if (" + builtin + "(");
        m_driver.emitExpr(target);
        m_ectx.append(", 1, &");
        m_driver.emitExpr(target);
        m_ectx.append(")) throw std::overflow_error(" + msg + "); return __t; }())");
    }
}

void ExprEmitter::emitStringBinary(const Binary& b) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const bool lhsStr = reg.groupOf(b.lhsType.getTypeId()) == Group::kStrings;
    m_driver.m_includes.recordRequiredInclude("@trust/string_support.hpp");
    // Строковый операнд: литерал — в свой C++-тип (иначе вывод `char[N]`/арифметика указателей);
    // иначе — как есть (переменная уже нужного типа).
    const auto emitStr = [&](const AstNodeBase* node, TypeId t) {
        if (auto cpp = m_driver.m_names.emitTypeName(t); isStringLiteralNode(node) && cpp) {
            m_ectx.append(*cpp + "(");
            m_driver.emitExpr(node);
            m_ectx.append(")");
            return;
        }
        m_driver.emitExpr(node);
    };
    if (b.m_op == BinaryOp::Add) {
        // `a + b` — конкатенация (C++ operator+ строки).
        m_ectx.append("(");
        emitStr(b.m_left.get(), b.lhsType.getTypeId());
        m_ectx.append(" + ");
        emitStr(b.m_right.get(), b.rhsType.getTypeId());
        m_ectx.append(")");
        return;
    }
    if (b.m_op == BinaryOp::MulAssign) {
        // `s *= n` → `(s = trust::str_repeat(s, n))` (получатель — простой lvalue).
        m_ectx.append("(");
        m_driver.emitExpr(b.m_left.get());
        m_ectx.append(" = trust::str_repeat(");
        m_driver.emitExpr(b.m_left.get());
        m_ectx.append(", ");
        m_driver.emitExpr(b.m_right.get());
        m_ectx.append("))");
        return;
    }
    // `s * n` / `n * s` — строку и счётчик передаём в примитив в правильном порядке.
    const AstNodeBase* strOperand = lhsStr ? b.m_left.get() : b.m_right.get();
    const TypeId strType = lhsStr ? b.lhsType.getTypeId() : b.rhsType.getTypeId();
    const AstNodeBase* countOperand = lhsStr ? b.m_right.get() : b.m_left.get();
    m_ectx.append("trust::str_repeat(");
    emitStr(strOperand, strType);
    m_ectx.append(", ");
    m_driver.emitExpr(countOperand);
    m_ectx.append(")");
}

void ExprEmitter::visit_AssignOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

// AppendStmt (`X []= v`) - append к контейнеру: `X.push_back(v)`. X - простой контейнер
// (Ident; вложенный LHS отклонён семантикой как «не реализовано»). Ветка кодогенерации
// выбирается по каноническому TypeId контейнера (не по C++-имени): алиасы резолвятся явно
// (std::string, Dictionary → Dict). trust::Dict → push_back(Any), строка →
// push_back/append. Значение RHS - точно таким типом, как хранит контейнер.
void ExprEmitter::visit_AppendStmt(const Binary& n) {
    if (!n.m_left || !n.m_right) {
        m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
        return;
    }
    // emitTypeName резолвит C++-имя и записывает инклуды контейнера (сайд-эффект); сам
    // результат не нужен - ветка кодогенерации выбирается по каноническому TypeId ниже.
    if (!m_driver.m_names.emitTypeName(n.lhsType.getTypeId())) {
        FAULT("unable to resolve container type for append '[]='");
        return;
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId cid = reg.store().desugaredTypeId(n.lhsType.getTypeId());
    const TypeId dictId = reg.getType(type::Dict);

    // Dict — названное исключение: позиционный append упаковывает значение как `Any` с ПУСТЫМ
    // именем (не плоский member-вызов), а spread-форма `d []= ... d2` — отдельная операция `extend`
    // (не `_appenditem_`). Поэтому Dict обслуживается здесь, а не объявленным оператором.
    if (cid == dictId) {
        m_driver.emitExpr(n.m_left.get());
        if (n.m_right && n.m_right->kind() == ParserToken::Kind::Ellipsis) {
            // Spread-merge `X []= ... dict` → `X.extend(dict)`: добор ВСЕХ элементов словаря-
            // операнда (аналог extend/update). Операнд - m_body[0] узла Ellipsis (литерал
            // → trust::Dict{...}, переменная → c_d2, выражение → его значение).
            m_ectx.append(".extend(");
            const auto& ell = static_cast<const Sequence&>(*n.m_right);
            if (!ell.m_body.empty() && ell.m_body[0]) {
                m_driver.emitExpr(ell.m_body[0].get());
            } else {
                m_ectx.append("{}");
            }
            m_ectx.append(")");
            return;
        }
        // Dict: только push_back(name, value); безымянный append - пустое имя (позиционный элемент).
        m_ectx.append(".push_back(\"\", ");
        emitTypedDictValue(n.m_right.get(), n.resultType);
        m_ectx.append(")");
        return;
    }
    // Прочие контейнеры (Vector/строка/…): объявленный оператор наращивания `_appenditem_` (`[]=`),
    // выбранный семантикой. Кодоген читает selection и эмитит member-вызов по привязке
    // объявления ([target.facts-owner]) — выбора «какой контейнер» по виду типа здесь НЕТ (единый владелец, [fact.owner]).
    if (isOperatorCall(ast::callSiteOf(n).axes())) {
        EXPECT(ast::callSiteOf(n).callee().isValid() && "append operator: operator selection has no DeclId ([call.single-entity-and-axes])");
        emitDeclaredAppend(n);
        return;
    }
    FAULT("append '[]=' is not supported for container type '{}'", reg.printer().typeNameOf(cid));
}

// `X []= v` с ОБЪЯВЛЕННЫМ оператором `_appenditem_`: целевая C++-форма берётся из привязки
// объявления ([target.facts-owner]), как `[]`→`_getitem_`. Делегат ищется на каноническом владельце типа, затем на
// абстрактном builtin-типе и на шаблоне-владельце нативного инстанса.
void ExprEmitter::emitDeclaredAppend(const Binary& n) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId canonical = reg.store().desugaredTypeId(n.lhsType.getTypeId());
    const MethodDelegates& delegates = m_ectx.m_services.target().methodDelegates();
    TypeId owner = canonical;
    const std::string* member = delegates.findByOwner(owner, op::appendFunctionName());
    if (member == nullptr) {
        const TypeId abstractId = reg.builtins().abstractBuiltinOf(canonical);
        if (abstractId != INVALID_TYPE_ID) {
            owner = abstractId;
            member = delegates.findByOwner(owner, op::appendFunctionName());
        }
    }
    if (member == nullptr && reg.store().isNativeTemplateType(canonical)) {
        const TypeId tmpl = reg.store().nativeTemplateOwner(canonical);
        if (tmpl != INVALID_TYPE_ID) {
            owner = tmpl;
            member = delegates.findByOwner(owner, op::appendFunctionName());
        }
    }
    EXPECT(member != nullptr && "append '[]=': declared operator '_appenditem_' must carry a C++ binding");
    m_ectx.append("(");
    m_driver.emitExpr(n.m_left.get());
    m_ectx.append(")." + *member + "(");
    m_driver.emitExpr(n.m_right.get());
    m_ectx.append(")");
}

void ExprEmitter::visit_MathOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

void ExprEmitter::visit_BitwiseOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

void ExprEmitter::visit_CompareOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

void ExprEmitter::visit_LogicalOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

void ExprEmitter::visit_IncDecOp(const Binary& n) {
    emitBinaryStmtOrExpr(n);
}

} // namespace trust
