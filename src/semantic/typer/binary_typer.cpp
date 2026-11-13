// Типизация бинарных узлов, append-присваивания и trust-check выражений; фасад - `ExprTyper`.
#include "types/type_read.hpp"
#include "semantic/core/type_predicates.hpp"
#include "semantic/typer/binary_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/type_check_planner.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "semantic/diag.hpp"
#include "ast/binary_op.hpp"
#include "ast/token.hpp"
#include "symbols/symbol_table.hpp"
#include "diag/diag.hpp"
#include "types/group.hpp"
#include "types/call.hpp"
#include "semantic/typer/type_set.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

namespace {



/// Рекурсивно собирает bare-имена операндов захватов `*ref` (RefTakeExpr) в поддереве выражения.
void collectCaptureNames(const AstNodeBase* node, std::vector<std::string>& out) {
    if (node == nullptr) {
        return;
    }
    if (node->kind() == ParserToken::Kind::RefTakeExpr) {
        const auto& seq = static_cast<const Sequence&>(*node);
        if (!seq.m_body.empty() && seq.m_body[0] != nullptr && seq.m_body[0]->kind() == ParserToken::Kind::Ident) {
            std::string name(requiredText(*seq.m_body[0]));
            if (!name.empty() && name.front() == '$') {
                name.erase(0, 1);
            }
            out.push_back(std::move(name));
        }
    }
    for (const auto& child : node->children()) {
        collectCaptureNames(child.get(), out);
    }
}

/// Знаковое машинное целое по КАНОНИЧЕСКОМУ типу (Int8/16/32/64) - единственный класс, для которого
/// возможна детекция переполнения (-foverflow-check). Результат классификации семантика пишет в
/// `Binary::m_overflowCheck`; кодоген признак только читает.
bool isSignedMachineInt(const TypeReadModel& reg, TypeId t) {
    if (t == INVALID_TYPE_ID) {
        return false;
    }
    return reg.groupOf(t) == Group::kIntegers;
}

/// Операнд логического оператора обязан быть Bool (никакой truthiness-конверсии).
bool isBoolType(const TypeReadModel& reg, TypeId t) {
    if (t == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId canon = reg.store().desugaredTypeId(t);
    return canon == reg.store().desugaredTypeId(reg.getType(type::Bool));
}

/// Операнды ВСТРОЕННОГО сравнения совместимы (иначе конструкция невыразима в C++ и доходила до
/// компилятора C++): оба числовые/Bool (обычные преобразования) либо один и тот же тип. Судим
/// только скалярные операнды — иначе ложные ошибки на промежуточных состояниях типизации.
bool comparisonOperandsCompatible(const TypeReadModel& reg, TypeId lt, TypeId rt) {
    if (lt == INVALID_TYPE_ID || rt == INVALID_TYPE_ID) {
        return true; // операнд уже ошибочен - без каскада
    }
    if (isAnyType(lt, reg) || isAnyType(rt, reg)) {
        return true;
    }
    const TypeId lc = reg.store().desugaredTypeId(lt);
    const TypeId rc = reg.store().desugaredTypeId(rt);
    const Group lg = typeGroupOf(lc);
    const Group rg = typeGroupOf(rc);
    if (!isComparableScalarGroup(lg) || !isComparableScalarGroup(rg)) {
        return true; // не скалярная группа - не наш случай
    }
    if (isNumericGroup(lg) && isNumericGroup(rg)) {
        return true;
    }
    return lc == rc;
}

} // namespace

void BinaryTyper::checkDoubleCapture(const Binary& b) {
    // Один и тот же объект захвачен `*ref` несколько раз в ОДНОМ выражении. Для синхронизированных
    // ссылок повторный ЭКСКЛЮЗИВНЫЙ захват того же объекта - самоблокировка (shared_timed_mutex
    // не рекурсивен). Однократный захват на несколько действий - через `with`.
    std::vector<std::string> names;
    for (const auto& child : b.children()) {
        collectCaptureNames(child.get(), names);
    }
    for (size_t i = 0; i < names.size(); ++i) {
        for (size_t j = i + 1; j < names.size(); ++j) {
            if (names[i] == names[j]) {
                m_actx.ctx().report(b.range(), semantic::DiagId::DoubleCapture,
                                    "reference '{}' is captured ('*{}') more than once in one expression; for synchronized references this is a self-deadlock",
                                    names[i], names[i]);
                return;
            }
        }
    }
}

TypeId BinaryTyper::typeBinaryResult(Binary& b) {
    // Унарный минус (MathOp "-" без левого операнда): тип результата - продвинутый тип операнда
    // (знаковый Int -> Int32/Int64, unsigned -> UInt32/UInt64, float - как есть). Не-числовой
    // операнд - ошибка.
    if (!b.m_left && b.m_right && b.m_op == BinaryOp::Sub) {
        return typeUnaryMinus(b);
    }
    // Логическое отрицание `!x`: операнд в m_right, m_left пуст (как унарный минус).
    if (!b.m_left && b.m_right && b.m_op == BinaryOp::LogicalNot) {
        return typeLogicalNot(b);
    }
    // Поразрядное отрицание `.~.x` (унарный префикс): операнд в m_right, m_left пуст.
    if (!b.m_left && b.m_right && b.m_op == BinaryOp::BitNot) {
        return typeBitNot(b);
    }
    // Инкремент/декремент `++`/`--` (унарный): операнд в m_left (постфикс) ИЛИ m_right (префикс).
    // Результат - тип операнда (цель мутируется на ±1); контроль переполнения - как у `+=`/`-=`.
    if (isIncDecOp(b.m_op)) {
        return typeIncDec(b);
    }
    if (!b.m_left || !b.m_right) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // Чистая запись `x = <expr>` (AssignOp "=" с LHS-Ident): LHS - ЦЕЛЬ перезаписи, текущее
    // значение НЕ читается → тип цели берём из символа напрямую (НЕ через exprType, чтобы не
    // дать ложного «чтения неинициализированной»: `x := _; x = 5;` валидно - цель перезаписывается).
    // Составные `+=`/`op=` и остальные бинарные операции LHS читают (нужно текущее значение) →
    // exprType (если цель неинициализирована - это ошибка чтения до инициализации).
    TypeId lt = INVALID_TYPE_ID;
    const bool plainIdentAssign =
        (b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op) && b.m_left && b.m_left->kind() == ParserToken::Kind::Ident);
    if (plainIdentAssign) {
        if (const Symbol* s = m_actx.symbols().resolve(requiredText(*b.m_left))) {
            lt = s->type.getTypeId();
        }
    } else {
        lt = m_actx.facts().exprType(*b.m_left);
    }
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();

    // `&&`/`||`: оба операнда обязаны быть Bool (truthiness-конверсий нет).
    if (b.kind() == ParserToken::Kind::LogicalOp) {
        return typeLogicalBinary(b, lt, rt);
    }

    // Операторы сравнения типов (`<~`/`~~`/`~~~`) - отдельная зона: результат Bool,
    // статическая свёртка по реестру (наследование/поля), без арифметики/enum/ref-правил.
    if (isTypeCheckOp(b.m_op)) {
        return typeCheckBinaryResult(b, lt, rt);
    }

    // Swap `:=:` - интринсик обмена/перемещения. `a :=: b` → std::swap(a, b) и возвращает &a
    // (типы должны быть совместимы, не обязательно ссылки); `var :=: _` → std::move(var)
    // (перемещение значения в discard). Результат - тип левого операнда.
    if (isSwapOp(b.m_op)) {
        return typeSwap(b, lt, rt, reg);
    }

    // Операторы СРАВНЕНИЯ над пользовательскими типами (record/native class): требуется ОБЪЯВЛЕННЫЙ
    // оператор, тип результата = его возвращаемый тип. Без этой проверки `a == b` молча типизировалось
    // Bool и падало уже в C++ (нарушение «нет fallback для невалидных данных», AGENTS п.5).
    if (b.kind() == ParserToken::Kind::CompareOp && (semantic::isUserOperatorType(reg, lt) || semantic::isUserOperatorType(reg, rt))) {
        return typeUserComparison(b, lt, rt);
    }

    // Ссылочные типы НЕ участвуют в арифметике и сравнении (в языке отсутствует класс ссылочной
    // арифметики; сырые указатели - только для интеграции с C++). Использование незахваченной
    // ссылки в выражении как значения - нарушение контракта: ошибка + fixit `*<name>` (локер).
    if (b.kind() == ParserToken::Kind::MathOp || b.kind() == ParserToken::Kind::CompareOp) {
        checkDoubleCapture(b);
        const bool lRef = isRefTypeId(lt);
        const bool rRef = isRefTypeId(rt);
        if (lRef || rRef) {
            const AstNodeBase* bad = lRef ? b.m_left.get() : b.m_right.get();
            const char* opname = (b.kind() == ParserToken::Kind::MathOp) ? "arithmetic" : "comparison";
            auto* entry = m_actx.ctx().diag().report(
                Severity::Error, b.range(), "{} '{}' on a reference is not allowed (no pointer/reference arithmetic); use '*{}' (locker) to access the value",
                opname, binaryOpSpelling(b.m_op), bad ? requiredText(*bad) : "");
            if (entry != nullptr && bad && !bad->range().isInvalid()) {
                m_actx.ctx().diag().fixit(entry, bad->range(), "*" + std::string(requiredText(*bad)));
            }
            b.lhsType = QualType::fromTypeId(lt);
            b.rhsType = QualType::fromTypeId(rt);
            b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }

    // Типобезопасность enum: сравнение (<,>,<=,>=,==,!=) допустимо только между однотипными
    // enum; неявное приведение enum к его типу значений или иному типу запрещено (работа
    // с enum идёт ТОЛЬКО через имя типа - осознанное решение, см. MEMORY.md).
    if (b.kind() == ParserToken::Kind::CompareOp) {
        const bool lEnum = isEnumType(lt, reg);
        const bool rEnum = isEnumType(rt, reg);
        if (lEnum || rEnum) {
            const TypeId lc = (lt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(lt) : INVALID_TYPE_ID;
            const TypeId rc = (rt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(rt) : INVALID_TYPE_ID;
            if (!(lEnum && rEnum && lc == rc)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "type-safe enum comparison requires both operands to be the same enum type");
                b.resultType = b.commonType = QualType{};
                m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                return INVALID_TYPE_ID;
            }
        }
    }

    // Тензорная арифметика/присваивание - отдельный обработчик. Все виды операций с тензорным
    // операндом разрешаются здесь; общий путь для них недостижим.
    if (reg.store().isTensorType(lt) || reg.store().isTensorType(rt)) {
        return typeTensorBinary(b, lt, rt, reg);
    }

    // Bool в арифметике запрещён: продвижения/расширения Bool НЕТ. Bool возникает только из
    // явного `:Bool` (в т.ч. DSL `true`/`false` = `1:Bool`/`0:Bool`), поэтому `+ - *` и составные
    // `+= …`/`++`/`--` с Bool-операндом - ошибка компиляции (нельзя привести к числу). Буквальные
    // 0/1 - Int8 (не Bool). Compare/Logical и простое присваивание '=' не затрагиваются.
    const bool arithmetic = !(b.kind() == ParserToken::Kind::CompareOp || b.kind() == ParserToken::Kind::LogicalOp) &&
                            !(b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op));
    if (arithmetic) {
        const TypeId boolT = reg.store().desugaredTypeId(reg.getType(type::Bool));
        auto rejectBool = [&](const AstNodeBase* operand, TypeId t) {
            if (operand != nullptr && t != INVALID_TYPE_ID && reg.store().desugaredTypeId(t) == boolT) {
                m_actx.ctx().diag().report(Severity::Error, operand->range(),
                                           "cannot use Bool value in arithmetic '{}'; use an explicit integer type or a cast", binaryOpSpelling(b.m_op));
            }
        };
        rejectBool(b.m_left.get(), lt);
        rejectBool(b.m_right.get(), rt);
    }

    // BigInteger/Rational (kArbitraryPrecision): смешивание с float (Numbers) или
    // целочисленное деление `//` - ошибки (нужен явный каст / не поддерживается).
    if (arithmetic) {
        const TypeId lc = (lt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(lt) : INVALID_TYPE_ID;
        const TypeId rc = (rt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(rt) : INVALID_TYPE_ID;
        const Group lg = (lc != INVALID_TYPE_ID) ? typeGroupOf(lc) : Group::kAuto;
        const Group rg = (rc != INVALID_TYPE_ID) ? typeGroupOf(rc) : Group::kAuto;
        const bool lAP = lg == Group::kArbitraryPrecision;
        const bool rAP = rg == Group::kArbitraryPrecision;
        if (lAP || rAP) {
            if (isIntDivOp(b.m_op)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "integer division '{}' is not supported for BigInteger/Rational",
                                           binaryOpSpelling(b.m_op));
            } else if ((lAP && rg == Group::kNumbers) || (rAP && lg == Group::kNumbers)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot mix BigInteger/Rational with a floating-point number without an explicit cast");
            }
        }
    }

    // Простое присвоение "=" → тип RHS; составное/арифметика → тип результата (lhs op rhs).
    // Встроенное сравнение несовместимых операндов (напр. Int32 == StrChar) невыразимо в C++:
    // диагностируем здесь (единый источник; value-шаблоны match проверяются тем же путём).
    if (b.kind() == ParserToken::Kind::CompareOp && !comparisonOperandsCompatible(reg, lt, rt)) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "operator '{}' cannot compare '{}' and '{}'", binaryOpSpelling(b.m_op),
                                   reg.printer().typeNameOf(lt), reg.printer().typeNameOf(rt));
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId result = (b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op)) ? rt : resultTypeBinary(b.kind(), b.m_op, lt, rt, reg);
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = QualType::fromTypeId(result);
    b.commonType = QualType::fromTypeId(result);
    // Классификация контролируемой арифметики (+,-,* и +=,-=,*=): знаковые машинные операнды и
    // результат. Семантика здесь РЕШАЕТ, нужна ли детекция переполнения (-foverflow-check), и
    // кладёт готовый признак в Binary::m_overflowCheck; кодоген его только читает. unsigned (wrap),
    // BigInteger/Rational, не-целые → false; вне класса операций → nullopt.
    if (isOverflowCheckableOp(b.m_op)) {
        b.m_overflowCheck = isSignedMachineInt(reg, lt) && isSignedMachineInt(reg, rt) && isSignedMachineInt(reg, result);
    }
    // Присваивание в переменную доверенного типа: помечаем узел ссылкой на декларацию типа
    // (источник trust-условий для проверки после присваивания; переживает таблицу символов).
    if (b.kind() == ParserToken::Kind::AssignOp) {
        b.m_typeDecl = m_actx.types().trustTypeDeclOf(lt);
    }
    // Общий тип операндов для any_cast: арифметика → result; Compare/Logical (результат Bool)
    // → продвинутый конкретный операнд, если ровно один операнд std::any.
    if (b.kind() == ParserToken::Kind::CompareOp || b.kind() == ParserToken::Kind::LogicalOp) {
        if (isAnyType(lt, reg)) {
            b.commonType = QualType::fromTypeId(promoteSingleNumeric(reg, rt));
        } else if (isAnyType(rt, reg)) {
            b.commonType = QualType::fromTypeId(promoteSingleNumeric(reg, lt));
        } else {
            b.commonType = QualType{}; // оба конкретные - any_cast не нужен
        }
    }
    m_actx.facts().setExprType(&b, result);
    return result;
}

// Сравнение с объявленным operator==/... для record/native class. Guard (наличие
// пользовательского операнда) - в диспетчере; разрешение объявленного оператора и
// диагностика - в semantic::resolveUserOperator. Здесь только применение к узлу.
TypeId BinaryTyper::typeUserComparison(Binary& b, TypeId lt, TypeId rt) {
    const std::array<TypeId, 2> operands{lt, rt};
    const auto resolved = semantic::resolveUserOperator(m_actx, binaryOpSpelling(b.m_op), operands, /*postfix=*/false, b.range());
    if (!resolved.has_value()) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    if (resolved->overloaded) {
        b.resolvedOperatorSignature = resolved->signature;
        b.resolvedOperatorIsMember = resolved->member;
    }
    b.resolvedOperatorIsFree = resolved->module.isValid();
    b.resolvedOperatorNamespace = resolved->namespacePath;
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(resolved->returnType);
    m_actx.facts().setExprType(&b, resolved->returnType);
    return resolved->returnType;
}

// Тензорная арифметика/присваивание. Вызывается только при тензорном операнде.
// tensor ⊗ tensor (одинаковый dtype, broadcast-совместимая форма) и tensor ⊗ скаляр
// (числовой тип): результат - тип тензорного операнда, overflow-check не применяется
// (бэкенд считает сам). Сравнения тензоров не реализованы - явная диагностика.
TypeId BinaryTyper::typeTensorBinary(Binary& b, TypeId lt, TypeId rt, const TypeReadModel& reg) {
    const bool lTensor = reg.store().isTensorType(lt);
    const bool rTensor = reg.store().isTensorType(rt);
    EXPECT((lTensor || rTensor) && "typeTensorBinary requires a tensor operand");
    if (b.kind() == ParserToken::Kind::CompareOp || b.kind() == ParserToken::Kind::LogicalOp) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor comparison/logical operations are not implemented");
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId tensorType = lTensor ? lt : rt;
    if (b.kind() == ParserToken::Kind::MathOp || (b.kind() == ParserToken::Kind::AssignOp && !isPlainAssignOp(b.m_op))) {
        if (b.kind() == ParserToken::Kind::MathOp) {
            if (lTensor && rTensor) {
                const TypeId le = reg.store().tensorElementType(lt);
                const TypeId re = reg.store().tensorElementType(rt);
                if (reg.store().desugaredTypeId(le) != reg.store().desugaredTypeId(re)) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor operands must have the same element type");
                    b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
                    m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                    return INVALID_TYPE_ID;
                }
                const auto& ls = reg.store().tensorDimensions(lt);
                const auto& rs = reg.store().tensorDimensions(rt);
                if (!ls.empty() && !rs.empty() && ls != rs) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(),
                                               "tensor operands must have the same static shape (broadcasting with known shapes is not implemented)");
                    b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
                    m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                    return INVALID_TYPE_ID;
                }
            } else {
                const TypeId scalar = lTensor ? rt : lt;
                const Group sg = reg.groupOf(scalar);
                if (scalar == INVALID_TYPE_ID || !isArithmeticOrBigGroup(sg)) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor arithmetic requires a numeric scalar operand");
                    b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
                    m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                    return INVALID_TYPE_ID;
                }
            }
        }
        b.lhsType = QualType::fromTypeId(lt);
        b.rhsType = QualType::fromTypeId(rt);
        b.resultType = b.commonType = QualType::fromTypeId(tensorType);
        b.m_overflowCheck = false;
        m_actx.facts().setExprType(&b, tensorType);
        return tensorType;
    }
    // Простое присваивание `t = expr`: тип RHS (проверка совместимости - общая).
    if (b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op)) {
        b.lhsType = QualType::fromTypeId(lt);
        b.rhsType = QualType::fromTypeId(rt);
        b.resultType = b.commonType = QualType::fromTypeId(rt);
        b.m_overflowCheck = false;
        m_actx.facts().setExprType(&b, rt);
        return rt;
    }
    EXPECT(false && "unhandled binary operation with tensor operands");
    return INVALID_TYPE_ID;
}

// Требования к ПОЛЯМ типа вычисляет единый проектор types/call (`memberRequirementsOfPattern`):
// второе вычисление состава полей здесь запрещено (R1/R2).

TypeId BinaryTyper::typeCheckBinaryResult(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const TypeId boolT = reg.getType(type::Bool);
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = QualType::fromTypeId(boolT);
    b.commonType = QualType{};
    b.m_typeCheck = {};

    const AstNodeBase* rhs = b.m_right.get();
    // Тип ЛЕВОГО операнда: для типового операнда (`:T`) - обозначаемый тип, иначе - тип значения.
    TypeId lhsType = lt;
    if (b.m_left && b.m_left->kind() == ParserToken::Kind::TypeName) {
        if (auto r = m_actx.types().resolveTypeRef(*b.m_left)) {
            lhsType = *r;
        }
    }
    b.lhsType = QualType::fromTypeId(lhsType);
    const bool rhsTypeName = rhs != nullptr && rhs->kind() == ParserToken::Kind::TypeName;
    const bool rhsStringLit = rhs != nullptr && (rhs->kind() == ParserToken::Kind::StrWide || rhs->kind() == ParserToken::Kind::StrChar);
    const bool rhsPattern = rhs != nullptr && rhs->kind() == ParserToken::Kind::DictLiteral;
    const bool rhsIdent = rhs != nullptr && rhs->kind() == ParserToken::Kind::Ident;

    const TypeRelation relation = typeRelationOfGlyph(binaryOpSpelling(b.m_op));
    const std::string_view spelling = binaryOpSpelling(b.m_op);

    TypeId target = INVALID_TYPE_ID;
    if (rhsTypeName) {
        if (auto r = m_actx.types().resolveTypeRef(*rhs)) {
            target = *r;
        } else {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "unknown type name '{}' in type check", std::string(requiredText(*rhs)));
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
    } else if (rhsStringLit) {
        if (auto f = m_actx.types().lookupTypeName(requiredText(*rhs))) {
            target = *f;
        } else {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "unknown type name '{}' in type check", std::string(requiredText(*rhs)));
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
    } else if (rhsIdent) {
        const TypeId rhsCanonical = (rt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rt);
        const Group rhsGroup = rhsCanonical == INVALID_TYPE_ID ? Group::kAuto : typeGroupOf(rhsCanonical);
        if (rhsGroup != Group::kStrChar && rhsGroup != Group::kStrWide) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "type name from a runtime variable must be a string");
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
        const TypeCheckDecision decision =
            planTypeCheck(m_actx, TypeCheckRequest{b.range(), b.range(), relation, lhsType, INVALID_TYPE_ID, TypeCheckPatternForm::kRuntimeName, {}, spelling});
        if (!decision.error) {
            b.m_typeCheck = decision.plan;
        }
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    } else if (!rhsPattern) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "type-check operator '{}' requires a type name or a dict pattern on the right", spelling);
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    }

    if (target != INVALID_TYPE_ID) {
        const TypeCheckDecision decision =
            planTypeCheck(m_actx, TypeCheckRequest{b.range(), b.range(), relation, lhsType, target, TypeCheckPatternForm::kType, {}, spelling});
        if (!decision.error) {
            b.m_typeCheck = decision.plan;
        }
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    }

    if (rhsPattern) {
        const std::optional<std::vector<MemberRequirementTag>> members =
            semantic::requirementMembersOfPattern(m_actx.types(), &m_actx.ctx().diag(), static_cast<const DictLiteralNode&>(*rhs));
        if (!members.has_value()) {
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
        const TypeCheckDecision decision = planTypeCheck(
            m_actx, TypeCheckRequest{b.range(), b.range(), relation, lhsType, INVALID_TYPE_ID, TypeCheckPatternForm::kLiteralMembers, *members, spelling});
        if (!decision.error) {
            b.m_typeCheck = decision.plan;
        }
    }
    m_actx.facts().setExprType(&b, boolT);
    return boolT;
}

// AppendStmt (`X []= v`) - append к контейнеру, не обычное бинарное выражение: типы ложатся
// специально (lhsType=тип контейнера, rhsType/resultType=тип значения), сужение/расширение
// целевой переменной не применяются (append не меняет тип цели).
void BinaryTyper::typeAppendStmt(Binary& b) {
    const TypeId lt = b.m_left ? m_actx.facts().exprType(*b.m_left) : INVALID_TYPE_ID;
    const TypeId rt = b.m_right ? m_actx.facts().exprType(*b.m_right) : INVALID_TYPE_ID;
    // Spread-merge `X []= ... dict`: правая часть - маркер распаковки (Ellipsis),
    // единичным элементом НЕ является, тип результата не выводится (INVALID).
    const bool spread = b.m_right && b.m_right->kind() == ParserToken::Kind::Ellipsis;
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(spread ? INVALID_TYPE_ID : rt);
    b.resultType = QualType::fromTypeId(spread ? INVALID_TYPE_ID : rt);
    b.commonType = QualType::fromTypeId(spread ? INVALID_TYPE_ID : rt);
    // Строковые контейнеры: ширина RHS должна быть совместима с единичным элементом
    // контейнера (StrChar ↔ std::string, StrWide ↔ std::wstring). Потерянное сужение
    // (широкая строка в узкий контейнер) - ошибка; обратное (char→wide) кодогенерация
    // сама расширяет узкий литерал в wide.
    const TypeReadModel& reg = m_actx.registry();
    const TypeId strChar = reg.getType(type::StrChar);
    const TypeId strWide = reg.getType(type::StrWide);
    const TypeId ltC = (lt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(lt) : INVALID_TYPE_ID;
    const TypeId rtC = (rt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(rt) : INVALID_TYPE_ID;
    if (spread) {
        // Распаковка `[]= ...` допустима только для контейнера-словаря (merge/extend).
        if (ltC != INVALID_TYPE_ID && ltC != reg.getType(type::Dict)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "spread append '[]= ...' is only supported for a dictionary container");
        }
        // Вложенный LHS (`d['x'] []= ...`, `d[0] []= ...`, `d.field []= ...`) - отложено.
        if (b.m_left && (b.m_left->kind() == ParserToken::Kind::ArrayAccess || b.m_left->kind() == ParserToken::Kind::MemberAccess)) {
            m_actx.ctx().diag().report(Severity::Error, b.m_left->range(),
                                       "nested append '[]=' is not implemented yet: append is only allowed on a plain container");
        }
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return;
    }

    if (ltC == strChar && rtC == strWide) {
        m_actx.ctx().diag().report(
            Severity::Error, b.range(),
            "append '[]=': wide string cannot be appended to a narrow string container; use matching quotes (narrow '...' or wide \"...\")");
    }
    // Вложенный LHS (`d['x'] []= v`, `d[0] []= v`, `d.field []= v`) - отложено.
    if (b.m_left && (b.m_left->kind() == ParserToken::Kind::ArrayAccess || b.m_left->kind() == ParserToken::Kind::MemberAccess)) {
        m_actx.ctx().diag().report(Severity::Error, b.m_left->range(),
                                   "nested append '[]=' is not implemented yet: append is only allowed on a plain container");
    }
    m_actx.facts().setExprType(&b, rt);
    return;
}

// Типизация бинарных выражений (арифметика/сравнение/присваивание) без ветки AppendStmt.
void BinaryTyper::typeBinaryNode(Binary& b) {
    // AppendStmt (`X []= v`) - append к контейнеру, отдельная ветка.
    if (b.kind() == ParserToken::Kind::AppendStmt) {
        typeAppendStmt(b);
        return;
    }
    const TypeId result = typeBinaryResult(b);
    const bool isAssignOp = (b.kind() == ParserToken::Kind::AssignOp);
    // Составное присваивание ("+=", "//=" - диапазон AddAssign..ModAssign по BinaryOp);
    // простые операторы ("//", "+") не расширяют целевую переменную. Оператор - по m_op,
    // НЕ по text() (см. include/ast/MEMORY.md).
    const bool compound = isCompoundAssignOp(b.m_op);
    // Инкремент/декремент ("++"/"--") - тоже унарная ЗАПИСЬ в цель (±1): цель - единственный
    // операнд (постфикс `x++` → m_left, префикс `++x` → m_right). Общие правила записи ниже
    // (константность/инициализация/расширение выводимого типа) применяются к `target`.
    const bool incdec = isIncDecOp(b.m_op);
    const bool writes = isAssignOp || compound || incdec;
    AstNodeBase* target = incdec ? (b.m_left ? b.m_left.get() : b.m_right.get()) : b.m_left.get();
    // Сужение в ЯВНО-типизированную цель (inferred-цели расширяются ниже). У inc/dec нет
    // RHS-значения - сужать нечего.
    if (!incdec && b.m_left && b.m_left->kind() == ParserToken::Kind::Ident) {
        if (Symbol* s = m_actx.symbols().resolveMutable(requiredText(*b.m_left))) {
            // Конструктор record-шаблона в RHS присваивания (`b = Box()`): тип-цель = тип LHS.
            if (isPlainAssignOp(b.m_op)) {
                m_actx.types().coerceTemplateCtor(b.m_right.get(), s->type.getTypeId());
                // Сайт простого присваивания выводимой цели — для отложенной материализации (R47).
                if (s->type.isInferred()) {
                    recordInferredWriteSite(s->decl, &b);
                }
            }
            // Ссылочная ЦЕЛЬ проверяется ВСЕГДА (в т.ч. inferred): контракт value-vs-reference и
            // запрет копирования unique не зависят от «выведенности» типа. Числовые inferred-цели
            // расширяет widenInferredTarget. Swap `:=:` - НЕ присваивание
            // (обмен/перемещение владения), проверяется отдельно в ветке swap.
            const bool targetIsRef = s->type.getTypeId() != INVALID_TYPE_ID && refAxisOf(s->type.getTypeId()) != RefAxis::Value;
            if (!isSwapOp(b.m_op) && (!s->type.isInferred() || (isPlainAssignOp(b.m_op) && targetIsRef)) && (isAssignOp || compound)) {
                const TypeId assigned = isPlainAssignOp(b.m_op) ? b.rhsType.getTypeId() : result;
                checkAssignmentNarrowing(b.m_right.get(), assigned, s->type.getTypeId(), s->name);
            }
        }
    }
    // Константность (kConstFlag): запись в константную переменную - ошибка; LHS с `^`
    // (attr::ReadOnly на узле Ident) - финальная запись, делающая переменную константой
    // (became-const: `x := 42; x^ += 1;` → x неизменяема со значением 44).
    if (target != nullptr && target->kind() == ParserToken::Kind::Ident && writes) {
        if (Symbol* s = m_actx.symbols().resolveMutable(requiredText(*target))) {
            const bool makeConst = target->as_attr() && target->as_attr()->has_attr(m_actx.ctx().attrs(), attr::ReadOnly);
            if (s->type.isConst() && !makeConst) {
                // Статическая const-переменная (объявлена с '^'/readonly). Became-const
                // (`x^ = ...`) отслеживает CFG/dataflow-проход definite_assignment.
                m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot assign to constant variable '{}'", s->name);
            }
            // Definite-assignment и became-const — flow-факты CFG/dataflow-прохода,
            // в QualType не хранятся.
        }
    }
    // Запись в const-ПОЛЕ (`obj.field =/+=/++ ...`): квалификатор объявленного поля сохранён
    // в QualType поля, поэтому доступ типизируется как const. Ошибка на уровне Trust (а не
    // только в C++).
    if (target != nullptr && writes && target->kind() == ParserToken::Kind::MemberAccess && m_actx.facts().exprState(*target).isConst()) {
        const auto* ma = target->as<Binary>();
        const std::string field = (ma != nullptr && ma->m_right) ? std::string(requiredText(*ma->m_right)) : std::string{};
        m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot assign to constant field '{}'", field);
    }
    // Расширение выводимой цели по истории присвоений - для любых операций ЗАПИСИ
    // (AssignOp "=", составные "+=", а также "++"/"--"). Bool сюда не попадает: он в
    // числовой арифметике запрещён (см. binary_typer.cpp), поэтому `result` для него INVALID.
    if (writes) {
        widenInferredTarget(target, result);
    }
}

TypeId BinaryTyper::typeLogicalNot(Binary& b) {
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    const TypeId boolT = reg.getType(type::Bool);
    if (rt == INVALID_TYPE_ID) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    if (!isBoolType(reg, rt)) {
        m_actx.ctx().diag().report(Severity::Error, b.m_right->range(), "logical '!' requires a Bool operand, got '{}'",
                                   reg.printer().typeNameOf(reg.store().desugaredTypeId(rt)));
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.lhsType = QualType{};
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(boolT);
    b.commonType = QualType{};
    b.m_overflowCheck = std::nullopt;
    m_actx.facts().setExprType(&b, boolT);
    return boolT;
}

TypeId BinaryTyper::typeBitNot(Binary& b) {
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    const TypeId canon = (rt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rt);
    if (canon == INVALID_TYPE_ID || typeGroupOf(canon) != Group::kIntegers) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "bitwise '.~.' requires an integer operand");
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId promo = promoteSingleNumeric(reg, rt);
    b.lhsType = QualType::fromTypeId(rt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(promo);
    b.m_overflowCheck = std::nullopt;
    m_actx.facts().setExprType(&b, promo);
    return promo;
}

TypeId BinaryTyper::typeLogicalBinary(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const TypeId boolT = reg.getType(type::Bool);
    if (lt == INVALID_TYPE_ID || rt == INVALID_TYPE_ID) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    if (!isBoolType(reg, lt) || !isBoolType(reg, rt)) {
        const AstNodeBase* bad = !isBoolType(reg, lt) ? b.m_left.get() : b.m_right.get();
        const TypeId badType = !isBoolType(reg, lt) ? lt : rt;
        m_actx.ctx().diag().report(Severity::Error, bad ? bad->range() : b.range(), "logical operator '{}' requires Bool operands, got '{}'",
                                   binaryOpSpelling(b.m_op), reg.printer().typeNameOf(reg.store().desugaredTypeId(badType)));
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = QualType::fromTypeId(boolT);
    b.commonType = QualType{};
    b.m_overflowCheck = std::nullopt;
    m_actx.facts().setExprType(&b, boolT);
    return boolT;
}

TypeId BinaryTyper::typeUnaryMinus(Binary& b) {
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    const TypeId promo = (rt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : promoteSingleNumeric(reg, rt);
    if (promo == INVALID_TYPE_ID) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "unary '-' requires a numeric operand");
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.lhsType = QualType::fromTypeId(rt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(promo);
    // Унарный минус: детекция переполнения (-INT_MIN) возможна только для знакового машинного
    // результата. unsigned (wrap), BigInteger/Rational, float - не контролируются.
    b.m_overflowCheck = isSignedMachineInt(reg, promo);
    m_actx.facts().setExprType(&b, promo);
    return promo;
}

TypeId BinaryTyper::typeIncDec(Binary& b) {
    const AstNodeBase* opnd = b.m_left ? b.m_left.get() : b.m_right.get();
    const TypeReadModel& reg = m_actx.registry();
    const TypeId ot = m_actx.facts().exprType(*opnd);
    if (ot == INVALID_TYPE_ID) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // Пользовательский operator++/operator-- (record/native/native-template): результат -
    // возвращаемый тип объявленного оператора; numeric-проверки/overflow к нему не применяются.
    if (semantic::isUserOperatorType(reg, ot)) {
        const std::string_view sym = isIncrementOp(b.m_op) ? std::string_view("++") : std::string_view("--");
        const std::array<TypeId, 1> operands{ot};
        const auto resolved = semantic::resolveUserOperator(m_actx, sym, operands, isPostfixIncDecOp(b.m_op), b.range());
        if (!resolved.has_value()) {
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        b.lhsType = QualType::fromTypeId(ot);
        b.rhsType = QualType::fromTypeId(ot);
        b.resultType = b.commonType = QualType::fromTypeId(resolved->returnType);
        b.m_overflowCheck = false;
        if (resolved->overloaded) {
            b.resolvedOperatorSignature = resolved->signature;
            b.resolvedOperatorIsMember = resolved->member;
        }
        b.resolvedOperatorIsFree = resolved->module.isValid();
        b.resolvedOperatorNamespace = resolved->namespacePath;
        m_actx.facts().setExprType(&b, resolved->returnType);
        return resolved->returnType;
    }
    // Bool в арифметике запрещён (как и у `+=`/`-=`): `++`/`--` над Bool - ошибка компиляции.
    const bool isBool = (reg.store().desugaredTypeId(ot) == reg.store().desugaredTypeId(reg.getType(type::Bool)));
    const Group g = reg.groupOf(ot);
    const bool numeric = isArithmeticOrBigGroup(g);
    if (isBool || !numeric) {
        if (isBool) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot use Bool value in arithmetic '{}'", binaryOpSpelling(b.m_op));
        } else {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "operator '{}' requires a numeric operand", binaryOpSpelling(b.m_op));
        }
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId result = (g == Group::kArbitraryPrecision) ? ot : promoteSingleNumeric(reg, ot);
    b.lhsType = QualType::fromTypeId(ot);
    b.rhsType = QualType::fromTypeId(ot);
    b.resultType = b.commonType = QualType::fromTypeId(result);
    // Контролируемая знаковая машинная арифметика (±1) - как у `+=`/`-=`.
    b.m_overflowCheck = isSignedMachineInt(reg, ot);
    m_actx.facts().setExprType(&b, result);
    return result;
}

TypeId BinaryTyper::typeSwap(Binary& b, TypeId lt, TypeId rt, const TypeReadModel& reg) {
    // Swap/move пишет в оба операнда: const-поле целью быть не может.
    for (const AstNodeBase* op : {b.m_left.get(), b.m_right.get()}) {
        if (op != nullptr && op->kind() == ParserToken::Kind::MemberAccess && m_actx.facts().exprState(*op).isConst()) {
            const auto* ma = op->as<Binary>();
            const std::string field = (ma != nullptr && ma->m_right) ? std::string(requiredText(*ma->m_right)) : std::string{};
            m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot swap constant field '{}'", field);
        }
    }
    // Форма `var :=: _`: правая часть - идентификатор `_` (None) → std::move(var).
    const bool isMoveDiscard = b.m_right && b.m_right->kind() == ParserToken::Kind::Ident && requiredText(*b.m_right) == "_";
    if (!isMoveDiscard) {
        const TypeId lc = (lt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(lt) : INVALID_TYPE_ID;
        const TypeId rc = (rt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(rt) : INVALID_TYPE_ID;
        if (lc == INVALID_TYPE_ID || rc == INVALID_TYPE_ID || lc != rc) {
            // typeNameOf даёт имя С ВИДОМ ссылки (`unique<Int32>`, `shared<Int32>`) -
            // различает unique/shared/weak/value в диагностике (`a :=: b` для unique и shared).
            const auto typeDisplay = [&](TypeId tid) {
                if (tid == INVALID_TYPE_ID) {
                    return std::string("?");
                }
                return std::string(reg.printer().typeNameOf(tid));
            };
            m_actx.ctx().diag().report(Severity::Error, b.range(),
                                       "swap ':=:' requires operands of compatible types, got '{}' and '{}' (values can be swapped via '*lhs :=: *rhs')",
                                       typeDisplay(lt), typeDisplay(rt));
        }
    }
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(lt);
    m_actx.facts().setExprType(&b, lt);
    return lt;
}

} // namespace trust
