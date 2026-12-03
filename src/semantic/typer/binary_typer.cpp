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
#include "types/tensor_broadcast.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/type_subtype.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "attrs/attr_builtin.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

namespace {

// @[pin]: адрес объекта — часть его идентичности; запись/перемещение/перепривязка запрещены
// (analysis-only контракт; см. REFType.md §14.1). Проверяется в точке ЗАПИСИ/swap.
bool isPinnedTarget(AnalysisContext& actx, const Symbol* s) {
    if (s == nullptr || s->decl == nullptr) {
        return false;
    }
    const AstNodeAttr* n = s->decl->as_attr();
    return n != nullptr && n->has_attr(actx.ctx().attrs(), attr::Pin);
}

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

/// Тип принадлежит строковой группе (`kStrings`) — предмет встроенных строковых операторов.
bool isStringType(const TypeReadModel& reg, TypeId t) {
    return t != INVALID_TYPE_ID && typeGroupOf(reg.store().desugaredTypeId(t)) == Group::kStrings;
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
    // Унарный плюс `+x` (MathOp "+" без левого операнда): промоушен/тождество либо `_pos_`.
    if (!b.m_left && b.m_right && b.m_op == BinaryOp::Add) {
        return typeUnaryPlus(b);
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

    // Coalescing `a ?? b` — отдельная семантика (не арифметика/сравнение): левый — Optional<T>,
    // результат — значение T, правый — значение-по-умолчанию.
    if (isCoalesceOp(b.m_op)) {
        return typeCoalesce(b, lt, rt);
    }

    // Присваивание — только СОВМЕСТИМЫЙ тип: closure-типы НОМИНАЛЬНЫ (как closure class в C++),
    // поэтому `f = g` для разных лямбд/closure↔функция — ошибка анализатора, а не C++.
    if (b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op) && lt != INVALID_TYPE_ID && rt != INVALID_TYPE_ID) {
        const bool lClosure = reg.store().isClosureType(lt);
        const bool rClosure = reg.store().isClosureType(rt);
        if ((lClosure || rClosure) && reg.store().desugaredTypeId(lt) != reg.store().desugaredTypeId(rt)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(),
                                       "cannot assign '{}' to '{}': closure types are nominal (different lambdas are different types)",
                                       reg.printer().typeNameOf(rt), reg.printer().typeNameOf(lt));
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }

    // `&&`/`||`: оба операнда обязаны быть Bool (truthiness-конверсий нет). Тензорные операнды
    // идут в тензорную зону (поэлементная логика над Bool-тензорами).
    if (b.kind() == ParserToken::Kind::LogicalOp) {
        if (reg.store().isTensorType(lt) || reg.store().isTensorType(rt)) {
            return typeTensorBinary(b, lt, rt, reg);
        }
        return typeLogicalBinary(b, lt, rt);
    }

    // Операторы сравнения типов (`<~`/`~~`/`~~~`) - отдельная зона: результат Bool,
    // статическая свёртка по реестру (наследование/поля), без арифметики/enum/ref-правил.
    if (isTypeCheckOp(b.m_op)) {
        return typeCheckBinaryResult(b, lt, rt);
    }

    // Динамический номинальный каст `~>`/`~>?` — своя семантика (результат тип-цель).
    if (isCastOp(b.m_op)) {
        return typeCastBinaryResult(b, lt, rt);
    }

    // Swap `:=:` - интринсик обмена/перемещения. `a :=: b` → std::swap(a, b) и возвращает &a
    // (типы должны быть совместимы, не обязательно ссылки); `var :=: _` → std::move(var)
    // (перемещение значения в discard). Результат - тип левого операнда.
    if (isSwapOp(b.m_op)) {
        return typeSwap(b, lt, rt, reg);
    }

    // Операторы над ПОЛЬЗОВАТЕЛЬСКИМИ типами (record/native class): требуется ОБЪЯВЛЕННЫЙ оператор.
    // Сравнение/арифметика/битовые/составное присваивание (`==`, `+`, `.&.`, `+=`, …); тип результата =
    // возврат оператора. Без этой проверки такие формы молча типизировались бы (Bool/numeric) и падали
    // в C++ (нарушение «нет fallback для невалидных данных», AGENTS п.5).
    const bool compoundAssign = (b.kind() == ParserToken::Kind::AssignOp && !isPlainAssignOp(b.m_op));
    if ((b.kind() == ParserToken::Kind::CompareOp || b.kind() == ParserToken::Kind::MathOp || b.kind() == ParserToken::Kind::BitwiseOp || compoundAssign) &&
        (semantic::isUserOperatorType(reg, lt) || semantic::isUserOperatorType(reg, rt))) {
        const std::array<TypeId, 2> operands{lt, rt};
        return typeUserOperator(b, operands, binaryOpSpelling(b.m_op));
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

    // Встроенные операторы строкового ТИПА: `+`/`+=` (конкатенация) и `*`/`*=` (повторение).
    // Строка — не арифметика, но эти операторы принадлежат встроенному строковому типу (как
    // `str.__add__`/`str.__mul__` в Python, `String#+`/`String#*` в Ruby): реализация — языковой
    // примитив. Прочие арифметические/битовые операторы над строками остаются ошибкой (ниже).
    if ((isStringType(reg, lt) || isStringType(reg, rt)) &&
        (b.m_op == BinaryOp::Add || b.m_op == BinaryOp::AddAssign || b.m_op == BinaryOp::Mul || b.m_op == BinaryOp::MulAssign)) {
        return typeStringBinary(b, lt, rt);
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
        // Символ — не число: арифметика над ним запрещена (число — явное `:Int32(ch)`). Строка —
        // не арифметика: допустимы только `+`/`*` (строковые операторы, обработаны выше); прочие
        // операторы (`-`, `/`, битовые, `//`) — ошибка. Иначе resultTypeBinary даёт INVALID, тип
        // молча становится `Any`, и выражение уходит в C++ как арифметика — тихий fallback
        // недопустим (AGENTS §5).
        const auto failArithmetic = [&]() -> TypeId {
            b.lhsType = QualType::fromTypeId(lt);
            b.rhsType = QualType::fromTypeId(rt);
            b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        };
        const auto offendingOperand = [&](Group forbidden) -> const AstNodeBase* {
            if (lt != INVALID_TYPE_ID && typeGroupOf(lt) == forbidden) {
                return b.m_left.get();
            }
            if (rt != INVALID_TYPE_ID && typeGroupOf(rt) == forbidden) {
                return b.m_right.get();
            }
            return nullptr;
        };
        if (const AstNodeBase* bad = offendingOperand(Group::kChars)) {
            m_actx.ctx().diag().report(Severity::Error, bad->range(),
                                       "character value cannot be used in arithmetic '{}'; use an explicit conversion (e.g. :Int32(ch))",
                                       binaryOpSpelling(b.m_op));
            return failArithmetic();
        }
        if (const AstNodeBase* bad = offendingOperand(Group::kStrings)) {
            m_actx.ctx().diag().report(Severity::Error, bad->range(),
                                       "string value cannot be used with arithmetic operator '{}'; use '+' to concatenate, '*' to repeat, "
                                       "append/'[]=' to grow, or a format string",
                                       binaryOpSpelling(b.m_op));
            return failArithmetic();
        }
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
    // Битовые операторы (`.&. .|. .^. .<. .>>. .>.`) и целочисленное деление `//`/`//=` — ТОЛЬКО
    // для целых операндов (kIntegers/kUnsigned). Если операнд — float-подобный (kNumbers/BFloat/Complex),
    // C++ получил бы `double & double` / `double // double` и падал бы уже в C++ (тихий fallback
    // запрещён, AGENTS §5). Bool/AP/символы/строки/`:Any`/тензор обрабатываются СВОИМИ ветками выше.
    if (lt != INVALID_TYPE_ID && rt != INVALID_TYPE_ID) {
        const auto floatish = [&](TypeId t) {
            const Group g = typeGroupOf(reg.store().desugaredTypeId(t));
            return g == Group::kNumbers || g == Group::kBFloat || g == Group::kComplex;
        };
        const bool needInt = (b.kind() == ParserToken::Kind::BitwiseOp) || isIntDivOp(b.m_op);
        if (needInt && (floatish(lt) || floatish(rt))) {
            const char* what = (b.kind() == ParserToken::Kind::BitwiseOp) ? "bitwise operator" : "integer division";
            m_actx.ctx().diag().report(Severity::Error, b.range(), "{} '{}' requires integer operands, got '{}' and '{}'", what, binaryOpSpelling(b.m_op),
                                       reg.printer().typeNameOf(lt), reg.printer().typeNameOf(rt));
            b.lhsType = QualType::fromTypeId(lt);
            b.rhsType = QualType::fromTypeId(rt);
            b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }

    // СТРОГОЕ равенство `===`/`!==` (встроенные скаляры, нет user-перегрузки): операнды обязаны иметь
    // ОДИН канонический тип — неявных числовых преобразований нет (в отличие от `==`).
    if ((b.m_op == BinaryOp::EqExact || b.m_op == BinaryOp::NeExact) && lt != INVALID_TYPE_ID && rt != INVALID_TYPE_ID) {
        const TypeId lc = reg.store().desugaredTypeId(lt);
        const TypeId rc = reg.store().desugaredTypeId(rt);
        if (lc != rc) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "operator '{}' requires operands of the same type, got '{}' and '{}'",
                                       binaryOpSpelling(b.m_op), reg.printer().typeNameOf(lc), reg.printer().typeNameOf(rc));
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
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

// Объявленный пользовательский оператор для record/native class. Guard (наличие пользовательского
// операнда) - в диспетчере; разрешение оператора и диагностика - в semantic::resolveUserOperator
// (арность по размеру `operands`). Здесь только применение факта к узлу.
TypeId BinaryTyper::typeUserOperator(Binary& b, std::span<const TypeId> operands, std::string_view symbol) {
    const op::Arity arity = operands.size() == 1 ? op::Arity::kUnary : op::Arity::kBinary;
    const auto resolved = semantic::resolveUserOperator(m_actx, symbol, arity, operands, /*postfix=*/false, b.range());
    if (!resolved.has_value()) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // ЕДИНЫЙ факт «семантика выбрала объявленный оператор» — на узел (R1/R2): кодоген НЕ
    // перепроверяет «пользовательский ли оператор» и НЕ даёт C++ выбирать заново; explicit-dispatch
    // эмитит выбранную перегрузку с приведениями. Ставится ВСЕГДА (в т.ч. для единственной
    // сигнатуры), иначе built-in путь (`//`/`%` → проверка делителя; C++-выбор `operator…`) был бы
    // ошибочно применён к пользовательскому оператору.
    semantic::applyResolvedOperator(b, *resolved);
    b.lhsType = QualType::fromTypeId(operands.front());
    b.rhsType = QualType::fromTypeId(operands.back());
    b.resultType = b.commonType = QualType::fromTypeId(resolved->returnType);
    // Пользовательская арифметика/составное присваивание: детекция переполнения не применяется
    // (MathOp/CompoundAssign классифицируются, чтобы узел не остался неразмеченным - требует verifier).
    if (b.kind() == ParserToken::Kind::MathOp || isCompoundAssignOp(b.m_op)) {
        b.m_overflowCheck = false;
    }
    m_actx.facts().setExprType(&b, resolved->returnType);
    return resolved->returnType;
}

// Тензорная арифметика/сравнение/логика/присваивание. Вызывается только при тензорном операнде.
// tensor ⊗ tensor и tensor ⊗ скаляр. Арифметика: результат — тип тензорного операнда, форма —
// broadcast статических форм; одинаковый dtype требуется. Сравнения (`== != < <= > >=`) и
// логические (`&& ||`) дают поэлементный `Tensor<Bool, broadcastShape>` (логика — только два
// Bool-тензора). Overflow-check не применяется (бэкенд считает сам).
TypeId BinaryTyper::typeTensorBinary(Binary& b, TypeId lt, TypeId rt, const TypeReadModel& reg) {
    const bool lTensor = reg.store().isTensorType(lt);
    const bool rTensor = reg.store().isTensorType(rt);
    EXPECT((lTensor || rTensor) && "typeTensorBinary requires a tensor operand");
    const auto fail = [&]() -> TypeId {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    };
    const TypeId tensorType = lTensor ? lt : rt;
    const bool sparse = reg.store().isSparseTensorType(tensorType);
    // Сравнения и логические операции: поэлементный результат Tensor<Bool, broadcastShape>.
    const bool isCompare = b.kind() == ParserToken::Kind::CompareOp &&
                           (b.m_op == BinaryOp::Eq || b.m_op == BinaryOp::Ne || b.m_op == BinaryOp::EqExact || b.m_op == BinaryOp::NeExact ||
                            b.m_op == BinaryOp::Lt || b.m_op == BinaryOp::Le || b.m_op == BinaryOp::Gt || b.m_op == BinaryOp::Ge);
    const bool isLogical = b.kind() == ParserToken::Kind::LogicalOp && (b.m_op == BinaryOp::LogicalAnd || b.m_op == BinaryOp::LogicalOr);
    if (isCompare || isLogical) {
        std::vector<uint64_t> resultShape = reg.store().tensorDimensions(tensorType);
        if (lTensor && rTensor) {
            const TypeId le = reg.store().tensorElementType(lt);
            const TypeId re = reg.store().tensorElementType(rt);
            const TypeId boolT = reg.getType(type::Bool);
            if (isLogical) {
                if (reg.store().desugaredTypeId(le) != reg.store().desugaredTypeId(boolT) ||
                    reg.store().desugaredTypeId(re) != reg.store().desugaredTypeId(boolT)) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor logical operator '{}' requires Bool tensor operands",
                                               binaryOpSpelling(b.m_op));
                    return fail();
                }
            } else if (reg.store().desugaredTypeId(le) != reg.store().desugaredTypeId(re)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor operands must have the same element type");
                return fail();
            }
            const TensorBroadcastShape bc = broadcastTensorShapes(reg.store().tensorDimensions(lt), reg.store().tensorDimensions(rt));
            if (!bc.compatible) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor operands have shapes that cannot be broadcast to a common shape");
                return fail();
            }
            resultShape = bc.shape;
        } else {
            // tensor ⊗ скаляр: скаляр приводится к элементу тензора (broadcast по всем осям).
            const TypeId scalar = lTensor ? rt : lt;
            if (isLogical) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor logical operator '{}' requires two Bool tensor operands",
                                           binaryOpSpelling(b.m_op));
                return fail();
            }
            const Group sg = (scalar == INVALID_TYPE_ID) ? Group::kAuto : reg.groupOf(scalar);
            if (scalar == INVALID_TYPE_ID || !isArithmeticOrBigGroup(sg)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor comparison requires a numeric scalar operand");
                return fail();
            }
        }
        const TypeId boolTensor = m_actx.registry().interner().getOrCreateTensorType(reg.getType(type::Bool), resultShape, sparse);
        b.lhsType = QualType::fromTypeId(lt);
        b.rhsType = QualType::fromTypeId(rt);
        b.resultType = b.commonType = QualType::fromTypeId(boolTensor);
        b.m_overflowCheck = false;
        m_actx.facts().setExprType(&b, boolTensor);
        return boolTensor;
    }
    if (b.kind() == ParserToken::Kind::MathOp || (b.kind() == ParserToken::Kind::AssignOp && !isPlainAssignOp(b.m_op))) {
        std::vector<uint64_t> resultShape = reg.store().tensorDimensions(tensorType);
        if (b.kind() == ParserToken::Kind::MathOp) {
            if (lTensor && rTensor) {
                const TypeId le = reg.store().tensorElementType(lt);
                const TypeId re = reg.store().tensorElementType(rt);
                if (reg.store().desugaredTypeId(le) != reg.store().desugaredTypeId(re)) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor operands must have the same element type");
                    return fail();
                }
                const TensorBroadcastShape bc = broadcastTensorShapes(reg.store().tensorDimensions(lt), reg.store().tensorDimensions(rt));
                if (!bc.compatible) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor operands have shapes that cannot be broadcast to a common shape");
                    return fail();
                }
                resultShape = bc.shape;
            } else {
                const TypeId scalar = lTensor ? rt : lt;
                const Group sg = (scalar == INVALID_TYPE_ID) ? Group::kAuto : reg.groupOf(scalar);
                if (scalar == INVALID_TYPE_ID || !isArithmeticOrBigGroup(sg)) {
                    m_actx.ctx().diag().report(Severity::Error, b.range(), "tensor arithmetic requires a numeric scalar operand");
                    return fail();
                }
            }
        }
        const TypeId resultTensor = m_actx.registry().interner().getOrCreateTensorType(reg.store().tensorElementType(tensorType), resultShape, sparse);
        b.lhsType = QualType::fromTypeId(lt);
        b.rhsType = QualType::fromTypeId(rt);
        b.resultType = b.commonType = QualType::fromTypeId(resultTensor);
        b.m_overflowCheck = false;
        m_actx.facts().setExprType(&b, resultTensor);
        return resultTensor;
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
// Встроенные операторы строкового типа: `+`/`+=` (конкатенация) и `*`/`*=` (повторение).
// Строка — не арифметика, но `+`/`*` принадлежат встроенному строковому типу. Конкатенация —
// только операнды ОДНОГО семейства (неявных конверсий между семействами нет); повторение —
// строка × целое ({s}*n и n*{s}). Тип результата — тип строкового операнда.
TypeId BinaryTyper::typeStringBinary(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const bool lStr = isStringType(reg, lt);
    const bool rStr = isStringType(reg, rt);
    const TypeId strType = lStr ? lt : rt;
    const auto fail = [&]() -> TypeId {
        b.lhsType = QualType::fromTypeId(lt);
        b.rhsType = QualType::fromTypeId(rt);
        b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    };
    if (b.m_op == BinaryOp::Add || b.m_op == BinaryOp::AddAssign) {
        // Конкатенация: оба операнда — строки ОДНОГО семейства (конверсия — toNarrow/toWide/...).
        if (!(lStr && rStr)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "string concatenation '{}' requires two string operands", binaryOpSpelling(b.m_op));
            return fail();
        }
        if (reg.store().desugaredTypeId(lt) != reg.store().desugaredTypeId(rt)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(),
                                       "string concatenation '{}' requires operands of the same string family; "
                                       "convert explicitly with toNarrow/toWide/toUtf8/toUtf16/toUtf32",
                                       binaryOpSpelling(b.m_op));
            return fail();
        }
    } else {
        // Повторение `*`: строка × целое (сторона строки любая); `*=`: получатель (LHS) — строка,
        // RHS — целое. Bool/float/символ/строка как счётчик — ошибка.
        const bool strOk = (b.m_op == BinaryOp::MulAssign) ? lStr : (lStr || rStr);
        const TypeId count = (b.m_op == BinaryOp::MulAssign) ? rt : (lStr ? rt : lt);
        const Group cg = (count == INVALID_TYPE_ID) ? Group::kAuto : typeGroupOf(reg.store().desugaredTypeId(count));
        if (!strOk || (lStr && rStr) || (cg != Group::kIntegers && cg != Group::kUnsigned)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "string repetition '{}' requires a string and an integer count", binaryOpSpelling(b.m_op));
            return fail();
        }
    }
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(strType);
    b.m_overflowCheck = false; // не машинная арифметика — контроль переполнения не применяется
    m_actx.facts().setExprType(&b, strType);
    return strType;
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
    const bool rhsStringLit = rhs != nullptr && (rhs->kind() == ParserToken::Kind::StrWChar || rhs->kind() == ParserToken::Kind::StrChar);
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
        if (rhsGroup != Group::kStrings) {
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

// Coalescing `a ?? b`: левый операнд — `Optional<T>`, результат — значение `T`; правый — значение
// по умолчанию (тип `T`). Optional ссылочного значения пока не поддержан (fail-closed).
TypeId BinaryTyper::typeCoalesce(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    if (lt == INVALID_TYPE_ID || !isOptionalTypeId(reg, lt)) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "left operand of operator ?? must be an Optional<T>, got '{}'",
                                   lt == INVALID_TYPE_ID ? std::string("?") : std::string(reg.printer().typeNameOf(reg.store().desugaredTypeId(lt))));
        b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId inner = optionalInnerTypeOf(reg, lt);
    if (inner == INVALID_TYPE_ID) {
        b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // Optional ссылочного значения (`Optional<Shared<T>>`): fallback-значение ссылочного типа с
    // неявным временем жизни не поддержано — явная ошибка (без тихого fallback, AGENTS §5).
    if (typeRefOf(reg.store().desugaredTypeId(inner)) != RefType::kValue) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "operator ?? on '{}' is not supported yet: coalescing a reference Optional is not implemented",
                                   reg.printer().typeNameOf(reg.store().desugaredTypeId(lt)));
        b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.resultType = b.commonType = QualType::fromTypeId(inner);
    m_actx.facts().setExprType(&b, inner);
    return inner;
}

// Динамический номинальный каст `~>`/`~>?`: результат — тип-цель (`~>`) или `Optional<T>` (`~>?`);
// статический подтип элидируется (`m_castStatic`), `:Any` даёт runtime-проверку (кодоген).
TypeId BinaryTyper::typeCastBinaryResult(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const bool isSafe = (b.m_op == BinaryOp::CastSafe);
    TypeId target = INVALID_TYPE_ID;
    const AstNodeBase* rhs = b.m_right.get();
    if (rhs != nullptr && rhs->kind() == ParserToken::Kind::TypeName) {
        if (auto r = m_actx.types().resolveTypeRef(*rhs)) {
            target = *r;
        }
    }
    if (target == INVALID_TYPE_ID) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "dynamic cast requires a type name on the right");
        b.resultType = QualType{};
        b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    const TypeId targetD = reg.store().desugaredTypeId(target);
    const TypeId ltD = (lt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(lt);
    const TypeId anyD = reg.store().desugaredTypeId(reg.getType(type_generic::Any));
    const bool ltAny = ltD != INVALID_TYPE_ID && ltD == anyD;
    const bool staticSub = ltD != INVALID_TYPE_ID && isSubtypeOf(reg, ltD, targetD);
    if (!staticSub && !ltAny) {
        m_actx.ctx().diag().report(Severity::Error, b.range(),
                                   "cannot dynamically cast to the target: source is neither ':Any' nor a statically known subtype");
        b.resultType = QualType{};
        b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // `~>?` — результат `Optional<T>`; `~>` — сам тип-цель.
    TypeId result = target;
    if (isSafe) {
        result = makeOptionalType(m_actx.registry(), target);
        if (result == INVALID_TYPE_ID) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "unable to build Optional<target> for a safe cast");
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
    b.m_castTarget = target;
    b.m_castStatic = staticSub;
    b.resultType = QualType::fromTypeId(result);
    b.commonType = QualType{};
    m_actx.facts().setExprType(&b, result);
    return result;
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
    // Строковые контейнеры: append принимает значение ТОГО ЖЕ семейства (неявных конверсий между
    // семействами нет). Проверка — по группе kStrings + коду семейства, а не по паре StrChar/StrWChar.
    const TypeReadModel& reg = m_actx.registry();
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

    if (ltC != INVALID_TYPE_ID && rtC != INVALID_TYPE_ID && typeGroupOf(ltC) == Group::kStrings && ltC != rtC) {
        m_actx.ctx().diag().report(Severity::Error, b.range(),
                                   "append '[]=' to a string container requires a value of the same string family; convert explicitly with "
                                   "toNarrow/toWide/toUtf8/toUtf16/toUtf32");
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
    // @[inbounds] применим ТОЛЬКО к индексному оператору `[]` (обрабатывается AccessResolver).
    // На бинарном/префиксном операторе это no-op - явная ошибка (не тихий игнор, AGENTS п.5).
    if (b.has_attr(m_actx.ctx().attrs(), attr::Inbounds)) {
        m_actx.ctx().report(b.range(), semantic::DiagId::InboundsAttr,
                            "'@[inbounds]' applies only to the index operator '[]'; it has no effect on operator '{}'", std::string(binaryOpSpelling(b.m_op)));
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
            // Константную цель нельзя присвоить неконстантной ссылке (`r = &^ v`).
            if (!isSwapOp(b.m_op) && (isAssignOp || compound)) {
                checkConstViewAssignment(b.m_right.get(), m_actx.facts().exprState(*b.m_right), s->type, s->name);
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
            if (!isSwapOp(b.m_op) && isPinnedTarget(m_actx, s)) {
                m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot assign to pinned object '{}': its address is part of its identity", s->name);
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
    // Запись через read-only ссылку/указатель (`*r = ...`, `*p = ...`): цель — константный
    // pointee (top-level const ссылки ЛИБО низкоуровневый const pointee `const T*`). Ошибка на
    // уровне Trust, а не только в C++.
    if (target != nullptr && writes && target->kind() == ParserToken::Kind::RefTakeExpr && m_actx.facts().exprState(*target).isConst()) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot write through a read-only reference: its target is immutable");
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
    const auto fail = [&]() {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        b.m_logicalConversion = LogicalConversion::None;
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    };
    const auto succeed = [&](LogicalConversion form) {
        b.m_logicalConversion = form;
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    };
    if (rt == INVALID_TYPE_ID) {
        return fail();
    }
    b.lhsType = QualType{};
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(boolT);
    b.commonType = QualType{};
    b.m_overflowCheck = std::nullopt;
    // Форма логического приведения операнда `!x` (единственный писатель факта — семантика; кодоген
    // читает): Bool / число-символ / строка / Optional / `:Any` / пользовательская конверсия `_bool_`.
    if (isBoolType(reg, rt)) {
        return succeed(LogicalConversion::Identity);
    }
    if (isAnyType(rt, reg)) {
        return succeed(LogicalConversion::RuntimeAny);
    }
    const TypeId canon = reg.store().desugaredTypeId(rt);
    const Group g = typeGroupOf(canon);
    if (isNumericGroup(g) || g == Group::kChars) {
        return succeed(LogicalConversion::NotZero);
    }
    if (g == Group::kStrings) {
        return succeed(LogicalConversion::NonEmpty);
    }
    if (isOptionalTypeId(reg, rt)) {
        return succeed(LogicalConversion::HasValue);
    }
    // Пользовательский тип: требуется объявленная конверсия `_bool_(): Bool` (member, без параметров).
    if (semantic::isUserOperatorType(reg, rt)) {
        bool ok = false;
        if (const std::optional<::trust::MethodRef> member = reg.methods().findMethodInfo(canon, op::boolConversionFunctionName()); member.has_value()) {
            const std::vector<TypeId> sigs = effectiveMethodSignatures(m_actx.registry(), canon, *member);
            if (sigs.size() == 1) {
                const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(getUnqualifiedType(sigs.front()));
                ok = fd != nullptr && fd->paramTypes.empty() && reg.store().desugaredTypeId(fd->returnType) == reg.store().desugaredTypeId(boolT);
            }
        }
        if (ok) {
            return succeed(LogicalConversion::UserConversion);
        }
        m_actx.ctx().diag().report(Severity::Error, b.m_right->range(), "logical '!' on '{}' requires a boolean conversion '_bool_(): Bool'",
                                   reg.printer().typeNameOf(canon));
        return fail();
    }
    m_actx.ctx().diag().report(Severity::Error, b.m_right->range(), "logical '!' requires Bool or a boolean-convertible operand, got '{}'",
                               reg.printer().typeNameOf(canon));
    return fail();
}

TypeId BinaryTyper::typeBitNot(Binary& b) {
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    // Пользовательский унарный `.~.x` (объявленный `_invert_`) для record/native class.
    if (semantic::isUserOperatorType(reg, rt)) {
        const std::array<TypeId, 1> operands{rt};
        return typeUserOperator(b, operands, binaryOpSpelling(BinaryOp::BitNot));
    }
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
    // Пользовательский унарный `-x` (объявленный `_neg_`) для record/native class.
    if (semantic::isUserOperatorType(reg, rt)) {
        const std::array<TypeId, 1> operands{rt};
        return typeUserOperator(b, operands, binaryOpSpelling(BinaryOp::Sub));
    }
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

TypeId BinaryTyper::typeUnaryPlus(Binary& b) {
    const TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    // Пользовательский унарный `+x` (объявленный `_pos_`) для record/native class.
    if (semantic::isUserOperatorType(reg, rt)) {
        const std::array<TypeId, 1> operands{rt};
        return typeUserOperator(b, operands, binaryOpSpelling(BinaryOp::Add));
    }
    const TypeId promo = (rt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : promoteSingleNumeric(reg, rt);
    if (promo == INVALID_TYPE_ID) {
        m_actx.ctx().diag().report(Severity::Error, b.range(), "unary '+' requires a numeric operand");
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    b.lhsType = QualType::fromTypeId(rt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(promo);
    // Унарный плюс не меняет значение (промоушен) - переполнения не бывает, но узел класса
    // контролируемой арифметики (opcode Add, `isOverflowCheckableOp`) верifier требует
    // КЛАССИФИЦИРОВАННЫЙ признак, поэтому `false` («не контролируется»), а не `nullopt`.
    b.m_overflowCheck = false;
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
        const auto resolved = semantic::resolveUserOperator(m_actx, sym, op::Arity::kIncDec, operands, isPostfixIncDecOp(b.m_op), b.range());
        if (!resolved.has_value()) {
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        b.lhsType = QualType::fromTypeId(ot);
        b.rhsType = QualType::fromTypeId(ot);
        b.resultType = b.commonType = QualType::fromTypeId(resolved->returnType);
        b.m_overflowCheck = false;
        // Единый факт «семантика выбрала объявленный оператор» (R1/R2), как у бинарных форм:
        // кодоген (`emitIncDec`) читает его, а не перепроверяет пользовательский тип.
        semantic::applyResolvedOperator(b, *resolved);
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
    // @[pin]: перемещение/обмен pinned-объекта запрещены (адрес — часть идентичности).
    for (const AstNodeBase* op : {b.m_left.get(), b.m_right.get()}) {
        if (op == nullptr || op->kind() != ParserToken::Kind::Ident) {
            continue;
        }
        const std::string opName(requiredText(*op));
        if (opName == "_") {
            continue; // move-discard `x :=: _`
        }
        if (Symbol* s = m_actx.symbols().resolveMutable(opName); isPinnedTarget(m_actx, s)) {
            m_actx.ctx().diag().report(Severity::Error, b.range(), "cannot move/swap pinned object '{}': its address is part of its identity", s->name);
        }
    }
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
