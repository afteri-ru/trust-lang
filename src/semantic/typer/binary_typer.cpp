// Типизация бинарных узлов, append-присваивания и trust-check выражений; фасад - `ExprTyper`.
#include "types/type_read.hpp"
#include "semantic/core/type_predicates.hpp"
#include "semantic/typer/binary_typer.hpp"
#include "semantic/typer/container_typer.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/type_check_planner.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/typer/operator_resolve.hpp"
#include "utils/operator_spelling.hpp"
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
#include "types/type/ref_operation.hpp"
#include "types/type/ref_modifiers.hpp"
#include "types/type/reference_contract.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "utils/strings.hpp"
#include "ast/ident_name.hpp"
#include "ast/value_slots.hpp"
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

/// Запись операнда оператора (тип как у операнда выражения + узел значения + элемент-тип
/// односимвольного литерала по единому предикату `singleCharLiteralElementOfArg`).
[[nodiscard]] CallArgSite operatorOperandSite(AnalysisContext& actx, TypeId type, const AstNodeBase* node) {
    return CallArgSite{type, node, singleCharLiteralElementOfArg(actx, node)};
}

// @[pin@]: адрес объекта — часть его идентичности; запись/перемещение/перепривязка запрещены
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

/// ЕДИНАЯ классификация логического приведения значения к bool (общая для `!x` и условий
/// управляющих конструкций): форма приведения либо `std::nullopt` — у типа НЕТ логического
/// значения (ни `:Bool`, ни определённой конверсии). Механического приведения к несуществующему
/// логическому значению нет: потребитель обязан выдать диагностику.
/// Результат классификации логического приведения: форма и (для объявленной конверсии `Bool()`) —
/// идентичность члена-конверсии, её эффективная сигнатура и тип-владелец ([call.single-entity-and-axes]).
struct LogicalConversionResolution {
    LogicalConversion form = LogicalConversion::None;
    DeclId decl{};
    TypeId signature{INVALID_TYPE_ID};
    TypeId methodOwner{INVALID_TYPE_ID};
};

std::optional<LogicalConversionResolution> resolveLogicalConversion(AnalysisContext& actx, TypeId rt) {
    if (rt == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    const TypeReadModel& reg = actx.registry();
    const TypeId boolT = reg.getType(type::Bool);
    if (isBoolType(rt, reg)) {
        return LogicalConversionResolution{LogicalConversion::Identity};
    }
    if (isAnyType(rt, reg)) {
        return LogicalConversionResolution{LogicalConversion::RuntimeAny};
    }
    const TypeId canon = reg.store().desugaredTypeId(rt);
    const Group g = typeGroupOf(canon);
    if (isNumericGroup(g) || g == Group::kChars) {
        return LogicalConversionResolution{LogicalConversion::NotZero};
    }
    if (g == Group::kStrings) {
        return LogicalConversionResolution{LogicalConversion::NonEmpty};
    }
    if (isOptionalTypeId(reg, rt)) {
        return LogicalConversionResolution{LogicalConversion::HasValue};
    }
    // Пользовательский тип: логическое значение задаёт объявленная конверсия `Bool(): Bool`.
    if (semantic::isUserOperatorType(reg, rt)) {
        if (const std::optional<::trust::MethodRef> member = reg.methods().findMethodInfo(canon, op::boolConversionFunctionName()); member.has_value()) {
            const std::vector<TypeId> sigs = effectiveMethodSignatures(actx.registry(), canon, *member);
            if (sigs.size() == 1) {
                const TypeId effective = getUnqualifiedType(sigs.front());
                const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(effective);
                if (fd != nullptr && fd->paramTypes.empty() && reg.store().desugaredTypeId(fd->returnType) == reg.store().desugaredTypeId(boolT)) {
                    EXPECT(member->entries.size() == 1 && member->entries.front().decl.isValid() &&
                           "logical conversion: chosen Bool() member has no DeclId ([call.single-entity-and-axes])");
                    if (member->entries.size() == 1 && member->entries.front().decl.isValid()) {
                        return LogicalConversionResolution{LogicalConversion::UserConversion, member->entries.front().decl, effective, member->owner};
                    }
                }
            }
        }
    }
    return std::nullopt;
}

/// Тип принадлежит строковой группе (`kStrings`) — предмет встроенных строковых операторов.
bool isStringType(const TypeReadModel& reg, TypeId t) {
    return t != INVALID_TYPE_ID && reg.groupOf(t) == Group::kStrings;
}

} // namespace

/// Есть ли у типа логическое значение (Bool либо определённая конверсия к bool). Единая
/// классификация — `resolveLogicalConversion`; потребители (условия `if`/`while`/`do-while`)
/// при `false` обязаны выдать ошибку, а не приводить значение «механически».
bool hasLogicalValue(AnalysisContext& actx, TypeId type) {
    return resolveLogicalConversion(actx, type).has_value();
}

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
    TypeId rt = m_actx.facts().exprType(*b.m_right);
    const TypeReadModel& reg = m_actx.registry();
    // Нативная ссылка `ref` (`@[reftype("ref")@]`, C++ `T&`) как ОПЕРАНД выражения ведёт себя как
    // значение (C++-совместимо): `kRef`-операнд разворачивается к pointee, поэтому `x + 1`, `x == 0`
    // работают напрямую. Прочие ссылочные виды (`ptr`/smart) требуют явного `*` (ниже).
    // ИСКЛЮЧЕНИЕ — касты (`~~>`/`~>`): их ветви различают ИСТОЧНИК ref/ptr/value, поэтому тип операнда
    // НЕ разворачиваем (иначе downcast по ref-источнику потеряет runtime-проверку).
    auto unwrapNativeRefOperand = [&reg](TypeId t) -> TypeId {
        if (t == INVALID_TYPE_ID) {
            return t;
        }
        const std::optional<RefType> kind = typeRefOf(t);
        // Нативную `ref`-ссылку разворачиваем по ячейке таблицы `kCopyToValue` ([reference.operation-contract]): она
        // разрешена только для `ref`, прочие ссылочные виды требуют явного `*`.
        if (!kind.has_value() || !refOpAllowed(*kind, RefOperation::kCopyToValue)) {
            return t;
        }
        const QualType pointee = reg.store().getPointeeType(QualType::fromTypeId(t));
        return pointee.isValid() ? pointee.getTypeId() : t;
    };
    if (!isCastOp(b.m_op)) {
        lt = unwrapNativeRefOperand(lt);
        rt = unwrapNativeRefOperand(rt);
    }

    // Запись по подписке `lhs[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_` (insert-on-write):
    // контейнер, объявивший `_setitem_`, обслуживается им (БЕЗ возврата ссылки через `_getitem_`).
    // Кодоген затем эмитит member-вызов по привязке ([target.facts-owner]) вместо ссылочной записи `_getitem_`.
    if (b.kind() == ParserToken::Kind::AssignOp && isPlainAssignOp(b.m_op) && b.m_left && b.m_left->kind() == ParserToken::Kind::ArrayAccess && b.m_right &&
        rt != INVALID_TYPE_ID) {
        const Binary& sub = static_cast<const Binary&>(*b.m_left);
        const TypeId container = sub.lhsType.getTypeId();
        const TypeId containerCanon = container == INVALID_TYPE_ID ? INVALID_TYPE_ID : reg.store().desugaredTypeId(container);
        if (containerCanon != INVALID_TYPE_ID && reg.methods().findMethodInfo(containerCanon, op::setItemFunctionName()).has_value()) {
            std::vector<CallArgSite> sites;
            sites.push_back(operatorOperandSite(m_actx, container, sub.m_left.get()));
            std::vector<AstNodePtr> declaredRaw;
            const auto addIndex = [&](const AstNodePtr& idx) {
                if (idx) {
                    declaredRaw.push_back(idx);
                    sites.push_back(makeCallArgSite(m_actx, idx.get()));
                }
            };
            if (sub.m_indices.empty()) {
                addIndex(sub.m_right);
            } else {
                for (const auto& idx : sub.m_indices) {
                    addIndex(idx);
                }
            }
            declaredRaw.push_back(b.m_right);
            sites.push_back(makeCallArgSite(m_actx, b.m_right.get()));
            if (semantic::rejectOperatorEllipsis(m_actx, b.range(), declaredRaw, spell::kSetItem)) {
                b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
                m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                return INVALID_TYPE_ID;
            }
            if (const auto out = semantic::resolveUserOperator(m_actx, spell::kSetItem, op::Arity::kIndexWrite, sites, &declaredRaw,
                                                               /*postfix=*/false, b.range())) {
                const FinalizedCall finalized = semantic::finishUserOperator(
                    m_actx, b, *out, [this](DictLiteralNode& lit, TypeId target) { m_container.coerceArrayInitToTarget(lit, target); });
                if (finalized.effectiveSignature == INVALID_TYPE_ID) {
                    b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
                    m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                    return INVALID_TYPE_ID;
                }
                b.lhsType = QualType::fromTypeId(container);
                b.rhsType = QualType::fromTypeId(rt);
                b.resultType = b.commonType = QualType::fromTypeId(rt);
                m_actx.facts().setExprType(&b, rt);
                return rt;
            }
        }
    }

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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignTo, b.range(), reg.printer().typeNameOf(rt),
                                            reg.printer().typeNameOf(lt));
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

    // Ссылочная ИДЕНТИЧНОСТЬ (REFType.md §8 I1): `==`/`!=` между `shared` ОДНОГО типа — операция над
    // владением (control block), не над значением. Runtime `std::shared_ptr` имеет identity `operator==`;
    // кодоген эмитит `a == b` без разыменования. Обрабатывается ДО пользовательских операторов (иначе
    // `shared<UserClass>` попадает в `typeUserOperator` и отвергается). Контент-сравнение — `*a == *b`.
    if (b.kind() == ParserToken::Kind::CompareOp && (b.m_op == BinaryOp::Eq || b.m_op == BinaryOp::Ne) && isReferenceType(lt) && isReferenceType(rt)) {
        const TypeId ld = reg.store().desugaredTypeId(lt);
        const TypeId rd = reg.store().desugaredTypeId(rt);
        if (ld == rd && refOperationRule(typeRefOf(ld), RefOperation::kIdentityEq).allowed) {
            const TypeId boolT = reg.store().desugaredTypeId(reg.getType(type::Bool));
            b.lhsType = QualType::fromTypeId(lt);
            b.rhsType = QualType::fromTypeId(rt);
            b.resultType = b.commonType = QualType::fromTypeId(boolT);
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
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
        const bool lRef = isReferenceType(lt);
        const bool rRef = isReferenceType(rt);
        if (lRef || rRef) {
            const AstNodeBase* bad = lRef ? b.m_left.get() : b.m_right.get();
            const char* opname = (b.kind() == ParserToken::Kind::MathOp) ? "arithmetic" : "comparison";
            const std::optional<std::string> badText = fixitTextOf(bad);
            auto* entry =
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOn, b.range(), opname, binaryOpSpelling(b.m_op), badText.value_or(""));
            if (entry != nullptr && badText.has_value()) {
                m_actx.ctx().diag().fixit(entry, bad->range(), "*" + *badText);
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
                DiagnosticEntry* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeSafe, b.range());
                if (entry != nullptr) {
                    // Однозначный fix-it: сравнивать приведённое значение enum с числом
                    // (`x == :Int32(E.A)`), когда один операнд — enum, другой — целое.
                    const bool lInt = lc != INVALID_TYPE_ID && (typeGroupOf(lc) == Group::kIntegers || typeGroupOf(lc) == Group::kUnsigned);
                    const bool rInt = rc != INVALID_TYPE_ID && (typeGroupOf(rc) == Group::kIntegers || typeGroupOf(rc) == Group::kUnsigned);
                    const AstNodeBase* enumNode = (lEnum && rInt) ? b.m_left.get() : ((rEnum && lInt) ? b.m_right.get() : nullptr);
                    const TypeId numType = (lEnum && rInt) ? rc : ((rEnum && lInt) ? lc : INVALID_TYPE_ID);
                    if (enumNode != nullptr && numType != INVALID_TYPE_ID && !enumNode->range().isInvalid()) {
                        std::string enumSpelling;
                        if (enumNode->kind() == ParserToken::Kind::Ident) {
                            enumSpelling = std::string(requiredText(*enumNode));
                        } else {
                            enumSpelling = std::string(m_actx.ctx().source().textOf(enumNode->range()));
                        }
                        const std::string wrapped = ":" + std::string(reg.printer().typeNameOf(numType)) + "(" + enumSpelling + ")";
                        m_actx.ctx().diag().fixit(entry, enumNode->range(), wrapped);
                    }
                }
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
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotUseBool, operand->range(), binaryOpSpelling(b.m_op));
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
            if (lt != INVALID_TYPE_ID && reg.groupOf(lt) == forbidden) {
                return b.m_left.get();
            }
            if (rt != INVALID_TYPE_ID && reg.groupOf(rt) == forbidden) {
                return b.m_right.get();
            }
            return nullptr;
        };
        if (const AstNodeBase* bad = offendingOperand(Group::kChars)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterValue, bad->range(), binaryOpSpelling(b.m_op));
            return failArithmetic();
        }
        if (const AstNodeBase* bad = offendingOperand(Group::kStrings)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStringValue, bad->range(), binaryOpSpelling(b.m_op));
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
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticInteger, b.range(), binaryOpSpelling(b.m_op));
            } else if ((lAP && rg == Group::kNumbers) || (rAP && lg == Group::kNumbers)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMix, b.range());
            }
        }
    }

    // Битовые операторы (`.&. .|. .^. .<. .>>. .>.`) и `//`/`//=` — ТОЛЬКО для целых
    // (kIntegers/kUnsigned): float-подобный операнд дал бы `double & double` в C++ (тихий
    // fallback запрещён, AGENTS §5). Bool/AP/символы/строки/`:Any`/тензор — своими ветками выше.
    if (lt != INVALID_TYPE_ID && rt != INVALID_TYPE_ID) {
        const auto floatish = [&](TypeId t) {
            const Group g = reg.groupOf(t);
            return g == Group::kNumbers || g == Group::kBFloat || g == Group::kComplex;
        };
        const bool needInt = (b.kind() == ParserToken::Kind::BitwiseOp) || isIntDivOp(b.m_op);
        if (needInt && (floatish(lt) || floatish(rt))) {
            const char* what = (b.kind() == ParserToken::Kind::BitwiseOp) ? "bitwise operator" : "integer division";
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRequiresInteger, b.range(), what, binaryOpSpelling(b.m_op),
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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorRequiresOperands, b.range(), binaryOpSpelling(b.m_op),
                                            reg.printer().typeNameOf(lc), reg.printer().typeNameOf(rc));
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
    // Встроенное сравнение совместимостью операндов (`==`/`!=`/`<`/`<=`/`>`/`>=`): односимвольный
    // строковый литерал коэрцируется в элемент-символ СВОЕЙ семьи, если другой операнд — символ той же
    // семьи (`c == " "`, `c >= "A"`). Иначе несовместимость (в т.ч. размер>1/чужая семья) диагностируется
    // ниже единым путём (`comparisonOperandsCompatible` → SemanticOperatorCannot): без молчаливого битого C++.
    TypeId cmpLt = lt;
    TypeId cmpRt = rt;
    if (b.kind() == ParserToken::Kind::CompareOp) {
        const auto groupOfType = [&](TypeId t) { return t == INVALID_TYPE_ID ? Group::kAuto : reg.groupOf(t); };
        const auto coerceSide = [&](AstNodePtr& side, TypeId charType) {
            if (!side || !is_string_literal_kind(side->kind())) {
                return false;
            }
            // Только символ-ЗНАЧЕНИЕ (не C-строка `ptr<Char>`/view): указатель сравнивается обычным путём.
            const TypeId charCanon = reg.store().desugaredTypeId(charType);
            if (typeRefOf(getTypeKind(charCanon)).has_value()) {
                return false;
            }
            const auto& lit = static_cast<const Literal&>(*side);
            const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, reg, m_actx.ctx().target());
            if (!cls.has_value() || reg.store().stringFamilyCodeOf(cls->element) != reg.store().stringFamilyCodeOf(charCanon) || cls->count != 1) {
                return false; // не односимвольный литерал этой семьи — оставляем как есть (диагностика ниже)
            }
            const_cast<Literal&>(lit).convertedCharType = charCanon;
            return true;
        };
        if (groupOfType(lt) == Group::kChars && groupOfType(rt) == Group::kStrings) {
            if (coerceSide(b.m_right, lt)) {
                cmpRt = lt;
            }
        } else if (groupOfType(lt) == Group::kStrings && groupOfType(rt) == Group::kChars) {
            if (coerceSide(b.m_left, rt)) {
                cmpLt = rt;
            }
        }
    }
    // Встроенное сравнение несовместимых операндов (напр. Int32 == std::string) невыразимо в C++:
    // диагностируем здесь (единый источник; value-шаблоны match проверяются тем же путём).
    if (b.kind() == ParserToken::Kind::CompareOp && !comparisonOperandsCompatible(reg, cmpLt, cmpRt)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorCannot, b.range(), binaryOpSpelling(b.m_op), reg.printer().typeNameOf(lt),
                                        reg.printer().typeNameOf(rt));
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
    std::vector<CallArgSite> sites;
    sites.reserve(operands.size());
    if (operands.size() == 2) {
        sites.push_back(operatorOperandSite(m_actx, operands[0], b.m_left.get()));
        sites.push_back(operatorOperandSite(m_actx, operands[1], b.m_right.get()));
    } else {
        sites.push_back(operatorOperandSite(m_actx, operands[0], b.m_right.get()));
    }
    const auto out = semantic::resolveUserOperator(m_actx, symbol, arity, sites, /*declaredRaw=*/nullptr, /*postfix=*/false, b.range());
    if (!out.has_value()) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    // ЕДИНЫЙ финиш ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): факт выбора + аргументные
    // факты + проверка привязки не-const нативной ссылки + материализация array-литералов.
    const FinalizedCall finalized =
        semantic::finishUserOperator(m_actx, b, *out, [this](DictLiteralNode& lit, TypeId target) { m_container.coerceArrayInitToTarget(lit, target); });
    if (finalized.effectiveSignature == INVALID_TYPE_ID) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return INVALID_TYPE_ID;
    }
    const TypeId resolvedReturn = finalized.returnType;
    // Нативный оператор (свободный C++-оператор либо операнд нативного класса/шаблона) эмитится
    // ИНФИКСОМ; без C++-глифа (`//`, `===`, …) он невыразим — требуется привязка `:= %fn`.
    {
        const TypeReadModel& opReg = m_actx.registry();
        const TypeStore& opStore = opReg.store();
        const TypeId canonL = (operands.front() != INVALID_TYPE_ID) ? opStore.desugaredTypeId(operands.front()) : INVALID_TYPE_ID;
        const TypeId canonR = (operands.back() != INVALID_TYPE_ID) ? opStore.desugaredTypeId(operands.back()) : INVALID_TYPE_ID;
        const bool nativeOperand = (canonL != INVALID_TYPE_ID && (opStore.isNativeClassType(canonL) || opStore.isNativeTemplateType(canonL))) ||
                                   (canonR != INVALID_TYPE_ID && (opStore.isNativeClassType(canonR) || opStore.isNativeTemplateType(canonR)));
        const AstNodeBase* opDeclNode = ast::callSiteOf(b).callee().isValid() ? m_actx.ctx().declNodes().find(ast::callSiteOf(b).callee()) : nullptr;
        const bool nativeFreeOperator = isFreeOperatorCall(ast::callSiteOf(b).selection()) && opDeclNode != nullptr && opDeclNode->is<FuncDecl>() &&
                                        opDeclNode->as<FuncDecl>()->isNativeImport();
        if ((nativeFreeOperator || nativeOperand) && m_actx.ctx().target().cppOperatorGlyph(symbol).empty()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNativeOperatorNoInfix, b.range(), std::string(symbol));
        }
    }
    b.lhsType = QualType::fromTypeId(operands.front());
    b.rhsType = QualType::fromTypeId(operands.back());
    b.resultType = b.commonType = QualType::fromTypeId(resolvedReturn);
    // Пользовательская арифметика/составное присваивание: детекция переполнения не применяется
    // (MathOp/CompoundAssign классифицируются, чтобы узел не остался неразмеченным - требует verifier).
    if (b.kind() == ParserToken::Kind::MathOp || isCompoundAssignOp(b.m_op)) {
        b.m_overflowCheck = false;
    }
    m_actx.facts().setExprType(&b, resolvedReturn);
    return resolvedReturn;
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
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorLogical, b.range(), binaryOpSpelling(b.m_op));
                    return fail();
                }
            } else if (reg.store().desugaredTypeId(le) != reg.store().desugaredTypeId(re)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorOperandsMust, b.range());
                return fail();
            }
            const TensorBroadcastShape bc = broadcastTensorShapes(reg.store().tensorDimensions(lt), reg.store().tensorDimensions(rt));
            if (!bc.compatible) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorOperands, b.range());
                return fail();
            }
            resultShape = bc.shape;
        } else {
            // tensor ⊗ скаляр: скаляр приводится к элементу тензора (broadcast по всем осям).
            const TypeId scalar = lTensor ? rt : lt;
            if (isLogical) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorLogicalOperator, b.range(), binaryOpSpelling(b.m_op));
                return fail();
            }
            const Group sg = (scalar == INVALID_TYPE_ID) ? Group::kAuto : reg.groupOf(scalar);
            if (scalar == INVALID_TYPE_ID || !isArithmeticOrBigGroup(sg)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorComparison, b.range());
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
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorOperandsMust, b.range());
                    return fail();
                }
                const TensorBroadcastShape bc = broadcastTensorShapes(reg.store().tensorDimensions(lt), reg.store().tensorDimensions(rt));
                if (!bc.compatible) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorOperands, b.range());
                    return fail();
                }
                resultShape = bc.shape;
            } else {
                const TypeId scalar = lTensor ? rt : lt;
                const Group sg = (scalar == INVALID_TYPE_ID) ? Group::kAuto : reg.groupOf(scalar);
                if (scalar == INVALID_TYPE_ID || !isArithmeticOrBigGroup(sg)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensor, b.range());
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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStringConcatenation, b.range(), binaryOpSpelling(b.m_op));
            return fail();
        }
        if (reg.store().desugaredTypeId(lt) != reg.store().desugaredTypeId(rt)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticString, b.range(), binaryOpSpelling(b.m_op));
            return fail();
        }
    } else {
        // Повторение `*`: строка × целое (сторона строки любая); `*=`: получатель (LHS) — строка,
        // RHS — целое. Bool/float/символ/строка как счётчик — ошибка.
        const bool strOk = (b.m_op == BinaryOp::MulAssign) ? lStr : (lStr || rStr);
        const TypeId count = (b.m_op == BinaryOp::MulAssign) ? rt : (lStr ? rt : lt);
        const Group cg = (count == INVALID_TYPE_ID) ? Group::kAuto : reg.groupOf(count);
        if (!strOk || (lStr && rStr) || (cg != Group::kIntegers && cg != Group::kUnsigned)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStringRepetition, b.range(), binaryOpSpelling(b.m_op));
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
// второе вычисление состава полей здесь запрещено ([fact.owner]/[fact.single-derivation]).

TypeId BinaryTyper::typeCheckBinaryResult(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const TypeId boolT = reg.getType(type::Bool);
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = QualType::fromTypeId(boolT);
    b.commonType = QualType{};
    b.m_typeCheck = {};

    const AstNodeBase* rhs = b.m_right.get();
    const std::optional<RefType> lhsSourceRef = (lt != INVALID_TYPE_ID) ? typeRefOf(lt) : std::nullopt;
    const bool lhsSourceGuarded = lt != INVALID_TYPE_ID && refAccessPolicyOf(reg.store(), lt) != INVALID_TYPE_ID;
    const bool lhsPointeeConst = lt != INVALID_TYPE_ID && lhsSourceRef.has_value() && hasPointeeConstFlag(getTypeKind(lt));
    // Тип ЛЕВОГО операнда: для типового операнда (`:T`) - обозначаемый тип, иначе - тип значения.
    TypeId lhsType = lt;
    if (b.m_left && b.m_left->kind() == ParserToken::Kind::TypeName) {
        if (auto r = m_actx.types().resolveTypeRef(*b.m_left)) {
            lhsType = *r;
        }
    } else if (lhsType != INVALID_TYPE_ID && typeRefOf(lhsType).has_value()) {
        // LHS — ССЫЛКА (ptr/shared/ref/...): членство определяется ЗНАЧЕНИЕМ, на которое ссылка
        // указывает (pointee), а не ref-обёрткой. Иначе `b ~ :T` при `b: T&` давал бы ложную
        // проверку по базовым классам pointee (см. `isSubtypeOf`), а не по самому T.
        const TypeId pointee = reg.store().getPointeeType(lhsType);
        if (pointee != INVALID_TYPE_ID) {
            lhsType = pointee;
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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeName, b.range(), std::string(requiredText(*rhs)));
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
    } else if (rhsStringLit) {
        if (auto f = m_actx.types().lookupTypeName(requiredText(*rhs))) {
            target = *f;
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnknownTypeName, b.range(), std::string(requiredText(*rhs)));
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
    } else if (rhsIdent) {
        const TypeId rhsCanonical = (rt == INVALID_TYPE_ID) ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rt);
        const Group rhsGroup = rhsCanonical == INVALID_TYPE_ID ? Group::kAuto : typeGroupOf(rhsCanonical);
        if (rhsGroup != Group::kStrings) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeName, b.range());
            m_actx.facts().setExprType(&b, boolT);
            return boolT;
        }
        const TypeCheckDecision decision = planTypeCheck(m_actx, TypeCheckRequest{b.range(),
                                                                                  b.range(),
                                                                                  relation,
                                                                                  lhsType,
                                                                                  INVALID_TYPE_ID,
                                                                                  TypeCheckPatternForm::kRuntimeName,
                                                                                  {},
                                                                                  spelling,
                                                                                  lhsSourceRef,
                                                                                  lhsSourceGuarded,
                                                                                  lhsPointeeConst});
        if (!decision.error) {
            b.m_typeCheck = decision.plan;
        }
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    } else if (!rhsPattern) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeCheck, b.range(), spelling);
        m_actx.facts().setExprType(&b, boolT);
        return boolT;
    }

    if (target != INVALID_TYPE_ID) {
        const TypeCheckDecision decision = planTypeCheck(
            m_actx,
            TypeCheckRequest{
                b.range(), b.range(), relation, lhsType, target, TypeCheckPatternForm::kType, {}, spelling, lhsSourceRef, lhsSourceGuarded, lhsPointeeConst});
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
        const TypeCheckDecision decision =
            planTypeCheck(m_actx, TypeCheckRequest{b.range(), b.range(), relation, lhsType, INVALID_TYPE_ID, TypeCheckPatternForm::kLiteralMembers, *members,
                                                   spelling, lhsSourceRef, lhsSourceGuarded, lhsPointeeConst});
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLeftOperand, b.range(),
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
    // Optional ссылочного значения (`Optional<Shared<T>>`): результат — сам ССЫЛОЧНЫЙ тип `inner`
    // (`??` даёт ссылку или fallback-ссылку; кодоген — `has_value() ? *opt : fallback`, копия
    // владения без разыменования). Владение/время жизни остаются явными ([representation.versioned-with-compiler]).
    b.resultType = b.commonType = QualType::fromTypeId(inner);
    m_actx.facts().setExprType(&b, inner);
    return inner;
}

// Динамический номинальный каст `~>`/`~>?`: результат — тип-цель (`~>`) или `Optional<T>` (`~>?`);
// статический подтип элидируется (`m_castStatic`), `:Any` даёт runtime-проверку (кодоген).
TypeId BinaryTyper::typeCastBinaryResult(Binary& b, TypeId lt, TypeId rt) {
    const TypeReadModel& reg = m_actx.registry();
    const bool isSafe = (b.m_op == BinaryOp::CastSafe || b.m_op == BinaryOp::CastExactSafe);
    const bool isExact = (b.m_op == BinaryOp::CastExact || b.m_op == BinaryOp::CastExactSafe);
    TypeId target = INVALID_TYPE_ID;
    const AstNodeBase* rhs = b.m_right.get();
    if (rhs != nullptr && rhs->kind() == ParserToken::Kind::TypeName) {
        if (auto r = m_actx.types().resolveTypeRef(*rhs)) {
            target = *r;
        }
    }
    if (target == INVALID_TYPE_ID) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDynamic, b.range());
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
    // Источник — ССЫЛОЧНЫЙ тип (ptr/shared/ref/...): цель каста — POINTEE источника; upcast/downcast
    // сравниваем с pointee, а результат СОХРАНЯЕТ вид ссылки источника (`p: ptr A; p ~> :B` → `B*`).
    std::optional<RefType> srcRefKind{};
    TypeId srcPointee = INVALID_TYPE_ID;
    if (ltD != INVALID_TYPE_ID) {
        const std::optional<RefType> declaredRef = typeRefOf(ltD);
        if (declaredRef.has_value()) {
            // Источник — ЛЮБОЙ ссылочный вид (ptr/ref/rref/shared/unique/...): подтипы сравниваем по POINTEE
            // (`const Derived& ~> :Derived`/`:Base` — валидный upcast/identity).
            srcPointee = reg.store().desugaredTypeId(reg.store().getPointeeType(QualType::fromTypeId(ltD)).getTypeId());
        }
        // Вид ссылки РЕЗУЛЬТАТА сохраняют только ковариантные по контракту виды (`ptr`/`shared`/`weak`)
        // и только в НЕохраняемой форме (`refAccessPolicyOf == INVALID`). Источником каста-значения
        // допустимы только нативные ссылки (`ref`/`rref`, `dynamic_cast<T&>` по pointee) и
        // ковариантные неохраняемые виды (ptr/shared/weak). Остальные ссылочные виды (unique,
        // guarded shared/weak, mptr) не имеют C++-представления динамического каста — fail-closed.
        const bool unguardedRef = refAccessPolicyOf(reg.store(), ltD) == INVALID_TYPE_ID;
        const bool covariantRef = declaredRef.has_value() && referenceContractOf(*declaredRef).has(kCapCovariant);
        if (declaredRef.has_value() && !isViewRefKind(*declaredRef) && !(covariantRef && unguardedRef)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCastSourceUnsupported, b.range(), refTypeName(*declaredRef));
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        srcRefKind = (covariantRef && unguardedRef) ? declaredRef : std::nullopt;
    }
    const bool refUp = srcPointee != INVALID_TYPE_ID && isSubtypeOf(reg, srcPointee, targetD);
    const bool refDown = srcPointee != INVALID_TYPE_ID && isSubtypeOf(reg, targetD, srcPointee);
    // Источник — ЗНАЧЕНИЕ (без ссылки): downcast — цель является подтипом источника (`Base ~> :Derived`).
    const bool valueDown = srcPointee == INVALID_TYPE_ID && ltD != INVALID_TYPE_ID && isSubtypeOf(reg, targetD, ltD);

    bool castStatic = false;
    bool castDowncast = false;
    if (isExact) {
        // Точный каст: результат ТОЛЬКО при равенстве динамического типа цели (не подтип).
        // Статически identity (S==T) → static_cast; downcast-возможен (ptr/ref к подтипу) → runtime
        // typeid-identity; :Any → runtime exact-tag. Upcast-только / несвязаны / value-downcast
        // (значение срезано и никогда не = T) → ошибка (fail-closed).
        const bool staticIdentity = (srcPointee != INVALID_TYPE_ID) ? (srcPointee == targetD) : (ltD == targetD);
        const bool runtimeDowncast = (srcPointee != INVALID_TYPE_ID) && refDown;
        if (!ltAny && !staticIdentity && !runtimeDowncast) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExactCastImpossible, b.range());
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        castStatic = staticIdentity;
        castDowncast = runtimeDowncast && !staticIdentity;
    } else {
        if (!staticSub && !ltAny && !refUp && !refDown && !valueDown) {
            // Иерархия родителей не доказана. Взгляд компилятора на неё НЕПОЛОН (нативный `::-`-импорт
            // либо нерешённый типовой параметр) → runtime-каст осмыслен: предупреждаем и уходим на
            // downcast-путь. Для ЗАМКНУТОЙ trust-иерархии «недоказуемо» = «заведомо несвязаны» — ошибка.
            const auto hierarchyUnproven = [&](TypeId t) {
                if (t == INVALID_TYPE_ID) {
                    return false;
                }
                const TypeId c = reg.store().desugaredTypeId(t);
                return reg.store().isNativeClassType(c) || reg.store().isNativeTemplateType(c) || reg.store().isTemplateParamType(c);
            };
            const TypeId srcType = (srcPointee != INVALID_TYPE_ID) ? srcPointee : ltD;
            if (hierarchyUnproven(srcType) || hierarchyUnproven(targetD)) {
                m_actx.ctx().report(b.range(), trust::semantic::DiagId::UnprovenDowncast,
                                    "dynamic cast '{}' from '{}' to '{}' cannot be proven at compile time: the parent hierarchy is not visible, so a "
                                    "runtime check (C++ dynamic_cast/RTTI) is generated; declare the parent hierarchy (for a native '::-' import, add "
                                    "its base classes to the import); silence with -Wunproven-downcast=ignore",
                                    isSafe ? "~>?" : "~>", m_actx.registry().printer().typeNameOf(srcType), m_actx.registry().printer().typeNameOf(targetD));
                castStatic = false;
                castDowncast = true;
            } else {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDynamically, b.range());
                b.resultType = QualType{};
                b.commonType = QualType{};
                m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
                return INVALID_TYPE_ID;
            }
        } else {
            castStatic = staticSub || refUp;
            // Downcast — только когда это НЕ upcast/identity: `refUp && refDown` одновременно истинны для
            // identity (`Derived& : Derived`), и тогда нужен static-путь, а не `dynamic_cast`.
            castDowncast = (refDown || valueDown) && !castStatic;
        }
    }
    // Downcast `~>` (не `~~>` — тот идёт через typeid) использует C++ `dynamic_cast`, который требует
    // ПОЛИМОРФНЫЙ источник (виртуальный метод); иначе сгенерированный код не собирается (TL-0112).
    // Диагностика — в анализаторе, в позиции каста, до кодогена.
    if (!isExact && castDowncast) {
        const TypeId polySource = (srcPointee != INVALID_TYPE_ID) ? srcPointee : ltD;
        if (!typeHasVirtualMethodOf(reg, polySource)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDowncastNonPolymorphic, b.range(),
                                            m_actx.registry().printer().typeNameOf(targetD), m_actx.registry().printer().typeNameOf(polySource));
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
    // Итоговый тип результата: для ссылочного источника — цель с сохранением вида ссылки (`B*`),
    // иначе — сам тип-цель (значение). Pointee-const источника сохраняется (`shared<const Base> ~> :Der` →
    // `shared<const Der>`): снятие const запрещено (та же ось, что `hasPointeeConstDrop`).
    const bool srcPointeeConst = ltD != INVALID_TYPE_ID && typeRefOf(ltD).has_value() && hasPointeeConstFlag(getTypeKind(ltD));
    TypeId outcome = target;
    if (srcPointee != INVALID_TYPE_ID && srcRefKind.has_value()) {
        outcome = m_actx.registry().interner().applyRefType(target, *srcRefKind, srcPointeeConst);
        if (outcome == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnable, b.range());
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
    // `~>?`/`~~>?` — результат `Optional<T>`; `~>`/`~~>` — сам тип-цель.
    TypeId result = outcome;
    if (isSafe) {
        result = makeOptionalType(m_actx.registry(), outcome);
        if (result == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnable, b.range());
            b.resultType = QualType{};
            b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
    }
    // `(*smart) ~> :T`: результат — ЗНАЧЕНИЕ pointee (копия), поэтому мутации теряются, а upcast/дальнейший
    // downcast срезает динамический тип. Это не UB, а молчаливая семантическая ошибка — предупреждаем
    // (владелец правила deref — ref_typer; здесь читаем уже решённый вид операнда `RefTakeExpr::m_opRefKind`).
    if (b.m_left != nullptr) {
        const auto* take = b.m_left->is<RefTakeExpr>() ? b.m_left->as<RefTakeExpr>() : nullptr;
        const bool smartDeref = take != nullptr && take->m_opRefKind.has_value() &&
                                (*take->m_opRefKind == RefType::kShared || *take->m_opRefKind == RefType::kWeak || *take->m_opRefKind == RefType::kUnique);
        const bool outcomeIsValue = !typeRefOf(reg.store().desugaredTypeId(outcome)).has_value();
        if (smartDeref && outcomeIsValue) {
            const Severity sev = m_actx.ctx().opts().get(semantic::DiagId::SharedValueCast);
            if (sev != Severity::Ignore) {
                const std::string_view castSpell = isSafe ? "~>?" : (isExact ? "~~>" : "~>");
                m_actx.ctx().diag().report(
                    sev, b.range(), semantic::DiagId::SharedValueCast,
                    "cast '{}' applied to `*` of a smart reference produces a VALUE copy of the pointee: mutations and the dynamic type are lost; "
                    "cast the handle itself instead (e.g. 's ~> :T')",
                    castSpell);
            }
        }
    }
    b.m_castTarget = target;
    b.m_castStatic = castStatic;
    b.m_castDowncast = castDowncast;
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
    // семействами нет). Проверка — по группе kStrings + коду семейства, а не по паре std::string/std::wstring.
    const TypeReadModel& reg = m_actx.registry();
    const TypeId ltC = (lt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(lt) : INVALID_TYPE_ID;
    const TypeId rtC = (rt != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(rt) : INVALID_TYPE_ID;
    if (spread) {
        // Распаковка `[]= ...` допустима только для контейнера-словаря (merge/extend).
        if (ltC != INVALID_TYPE_ID && ltC != reg.getType(type::Dict)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSpread, b.range());
        }
        // Вложенный LHS (`d['x'] []= ...`, `d[0] []= ...`, `d.field []= ...`) - отложено.
        if (b.m_left && (b.m_left->kind() == ParserToken::Kind::ArrayAccess || b.m_left->kind() == ParserToken::Kind::MemberAccess)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNested, b.m_left->range());
        }
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return;
    }

    if (ltC != INVALID_TYPE_ID && rtC != INVALID_TYPE_ID && typeGroupOf(ltC) == Group::kStrings && ltC != rtC) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAppend, b.range());
    } else if (lt != INVALID_TYPE_ID && rt != INVALID_TYPE_ID) {
        // Объявленный оператор наращивания `_appenditem_` (`[]=`): ЕДИНАЯ точка разрешения
        // (как `[]`→`_getitem_`); форма и C++-имя — из привязки объявления ([target.facts-owner]), не по виду
        // контейнера. Встроенные типы без объявленного оператора → nullopt без диагностики
        // (обрабатывает кодоген: Dict/spread). Второго места выбора «что есть append» нет.
        const std::vector<CallArgSite> sites = {operatorOperandSite(m_actx, lt, b.m_left.get()), operatorOperandSite(m_actx, rt, b.m_right.get())};
        std::vector<AstNodePtr> declaredRaw{b.m_right};
        if (semantic::rejectOperatorEllipsis(m_actx, b.range(), declaredRaw, spell::kAppend)) {
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return;
        }
        if (const auto out = semantic::resolveUserOperator(m_actx, spell::kAppend, op::Arity::kBinary, sites, &declaredRaw, /*postfix=*/false, b.range())) {
            (void)semantic::finishUserOperator(m_actx, b, *out,
                                               [this](DictLiteralNode& lit, TypeId target) { m_container.coerceArrayInitToTarget(lit, target); });
        } else if (ltC != reg.getType(type::Dict) && !reg.methods().findMethodInfo(ltC, op::appendFunctionName()).has_value()) {
            // Контейнер без объявленного `_appenditem_` (и не Dict) — append невыразим.
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticAppendUnsupported, b.range(), reg.printer().typeNameOf(ltC));
        }
    }
    // Вложенный LHS (`d['x'] []= v`, `d[0] []= v`, `d.field []= v`) - отложено.
    if (b.m_left && (b.m_left->kind() == ParserToken::Kind::ArrayAccess || b.m_left->kind() == ParserToken::Kind::MemberAccess)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNested, b.m_left->range());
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
    // Блок `{ ... }` в RHS присваивания (`x = { ... }`) — statement в позиции значения:
    // семантическая диагностика до типизации/кодогена ([diag.layer-matches-check]/[codegen.not-validator]).
    if (b.kind() == ParserToken::Kind::AssignOp && rejectStatementInValuePosition(b.m_right.get())) {
        b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
        m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
        return;
    }
    // @[inbounds@] применим ТОЛЬКО к индексному оператору `[]` (обрабатывается AccessResolver).
    // На бинарном/префиксном операторе это no-op - явная ошибка (не тихий игнор, AGENTS п.5).
    if (b.has_attr(m_actx.ctx().attrs(), attr::Inbounds)) {
        m_actx.ctx().report(b.range(), semantic::DiagId::InboundsAttr,
                            "'@[inbounds@]' applies only to the index operator '[]'; it has no effect on operator '{}'", std::string(binaryOpSpelling(b.m_op)));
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
    // `:Dictionary` — только чтение (fail-closed): запись `d[k] = v` / `d.k = v` не эмитится как
    // `d.at(...) = ...` (иначе отсутствующий ключ падал бы в рантайме). Добавление элементов —
    // `d []= value` (позиционный), `d []= ... (name=value,);` / `d.extend((name=value,));` (именованный).
    if (writes && target != nullptr && (target->kind() == ParserToken::Kind::ArrayAccess || target->kind() == ParserToken::Kind::MemberAccess)) {
        const auto* access = static_cast<const Binary*>(target);
        const TypeId objectType = (access != nullptr && access->m_left) ? m_actx.facts().exprType(*access->m_left) : INVALID_TYPE_ID;
        const TypeReadModel& regDict = m_actx.registry();
        const TypeId dictType = regDict.getType(type::Dict);
        if (objectType != INVALID_TYPE_ID && dictType != INVALID_TYPE_ID &&
            regDict.store().desugaredTypeId(objectType) == regDict.store().desugaredTypeId(dictType)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticDictWrite, b.range());
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return;
        }
    }
    // DEF-2: `Base.field = v` в конструкторе наследника — присваивание полю уже созданного
    // базового подобъекта, НЕ инициализация базы (TrustLang не имеет списка инициализации базы).
    if (isPlainAssignOp(b.m_op) && isAssignOp && target != nullptr && target->kind() == ParserToken::Kind::MemberAccess) {
        const auto* access = static_cast<const Binary*>(target);
        const IdentName* leftIdent =
            (access != nullptr && access->m_left != nullptr && access->m_left->is<IdentName>()) ? access->m_left->as<IdentName>() : nullptr;
        const TypeId currentType = m_actx.namespaces().currentTypeBodyId();
        const FuncDecl* currentFunc = m_actx.namespaces().currentFunc();
        if (leftIdent != nullptr && leftIdent->isTypeName() && access->m_right != nullptr && currentType != INVALID_TYPE_ID && currentFunc != nullptr) {
            const TypeId declared = m_actx.ctx().readTypes().store().desugaredTypeId(leftIdent->resolvedTypeId);
            const TypeId curCanon = m_actx.ctx().readTypes().store().desugaredTypeId(currentType);
            const std::string typeShort = std::string(utils::shortNameOf(m_actx.namespaces().namespacePath()));
            if (declared != INVALID_TYPE_ID && declared != curCanon && currentFunc->text() == typeShort &&
                isSubtypeOf(m_actx.ctx().readTypes(), curCanon, declared)) {
                const std::string memberName(requiredText(*access->m_right));
                const std::string qualified = m_actx.ctx().readTypes().printer().typeNameOf(declared) + "." + memberName;
                auto* entry = m_actx.ctx().diag().reportWithOptions(
                    m_actx.ctx().opts(), semantic::DiagId::BaseFieldInit, b.range(),
                    "base-qualified assignment '{}' assigns a field of the already-constructed base subobject, not initializes the "
                    "base; use 'self.{}' and give the base a default constructor or default field values",
                    qualified, memberName);
                m_actx.ctx().diag().fixit(entry, target->range(), "self." + memberName);
            }
        }
    }
    // Target-directed материализация литерала-массива в RHS присваивания к типу цели (явная
    // переменная/поле/элемент): до проверки сужения, чтобы литерал получил тип элемента цели.
    const auto materializeRhsArrayLiteral = [&](TypeId targetType) {
        if (!isPlainAssignOp(b.m_op) || b.m_right == nullptr || b.m_right->kind() != ParserToken::Kind::ArrayInit || targetType == INVALID_TYPE_ID ||
            !m_actx.ctx().readTypes().store().isArrayType(getUnqualifiedType(targetType))) {
            return;
        }
        m_container.coerceArrayInitToTarget(static_cast<DictLiteralNode&>(*b.m_right), targetType);
        if (const TypeId updated = m_actx.facts().exprType(*b.m_right); updated != INVALID_TYPE_ID) {
            b.rhsType = QualType::fromTypeId(updated);
        }
    };
    // Сужение в ЯВНО-типизированную цель (inferred-цели расширяются ниже). У inc/dec нет
    // RHS-значения - сужать нечего.
    if (!incdec && b.m_left && b.m_left->kind() == ParserToken::Kind::Ident) {
        if (Symbol* s = m_actx.symbols().resolveMutable(requiredText(*b.m_left))) {
            if (!s->type.isInferred()) {
                materializeRhsArrayLiteral(s->type.getTypeId());
            }
            // Конструктор record-шаблона в RHS присваивания (`b = Box()`): тип-цель = тип LHS.
            if (isPlainAssignOp(b.m_op)) {
                m_actx.types().coerceTemplateCtor(b.m_right.get(), s->type.getTypeId());
                // Сайт простого присваивания выводимой цели — для отложенной материализации ([target.executability]).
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
    // Запись в ЭЛЕМЕНТ/ПОЛЕ (LHS — `ArrayAccess`/`MemberAccess`): неявная коэрция односимвольного
    // строкового литерала в элемент-`Char` применяется ТЕМ ЖЕ правилом, что и для Ident-цели
    // (`s[i] = "-"`, `obj.c = "-"`); без неё кодоген печатал бы `char = "..."`. Цель правила —
    // тип lvalue (элемент/поле), берётся из `lt` (exprType не-Ident LHS).
    if (isPlainAssignOp(b.m_op) && isAssignOp && target != nullptr && b.m_right != nullptr &&
        (target->kind() == ParserToken::Kind::ArrayAccess || target->kind() == ParserToken::Kind::MemberAccess)) {
        const TypeId lvalueType = b.m_left ? m_actx.facts().exprType(*b.m_left) : INVALID_TYPE_ID;
        materializeRhsArrayLiteral(lvalueType);
        coerceStringLiteralToChar(b.m_right.get(), b.rhsType.getTypeId(), lvalueType);
    }
    // Константность (kConstFlag): запись в константную переменную - ошибка; LHS с `^`
    // (attr::Const на узле Ident) - финальная запись, делающая переменную константой
    // (became-const: `x := 42; x^ += 1;` → x неизменяема со значением 44).
    if (target != nullptr && target->kind() == ParserToken::Kind::Ident && writes) {
        if (Symbol* s = m_actx.symbols().resolveMutable(requiredText(*target))) {
            const bool makeConst = target->as_attr() && target->as_attr()->has_attr(m_actx.ctx().attrs(), attr::Const);
            if (s->type.isConst() && !makeConst) {
                // Статическая const-переменная (объявлена с '^'/const). Became-const
                // (`x^ = ...`) отслеживает CFG/dataflow-проход definite_assignment.
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignToConstantVariable, b.range(), s->name);
            }
            if (!isSwapOp(b.m_op) && isPinnedTarget(m_actx, s)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignToPinned, b.range(), s->name);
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignToConstantField, b.range(), field);
    }
    // Запись через ссылку/указатель (`*r = ...`, `*p = ...`): вид ссылки — таблица `kWriteThrough`,
    // константность цели (top-level const / низкоуровневый const pointee) — отдельный гейт.
    // Ошибка на уровне Trust, а не только в C++.
    if (target != nullptr && writes && target->kind() == ParserToken::Kind::RefTakeExpr) {
        const auto* take = target->as<RefTakeExpr>();
        const std::optional<RefType> targetRefKind = take != nullptr ? take->m_opRefKind : std::nullopt;
        const RefOperationRule writeRule = refOperationRule(targetRefKind, RefOperation::kWriteThrough);
        if (!writeRule.allowed || m_actx.facts().exprState(*target).isConst()) {
            const trust::semantic::ErrorId id =
                !writeRule.allowed ? trust::semantic::errorIdOf(writeRule.diagnostic) : trust::semantic::ErrorId::SemanticCannotWrite;
            m_actx.ctx().diag().reportError(id, b.range());
        }
    }
    // Запись в ЭЛЕМЕНТ через индекс (`s[i] = ...`, `a[i] += ...`, `a[i]++`): для НЕКОНСТАНТНОГО
    // контейнера это законная мутация буфера (`trust::seq_at((s), i)` → ссылка). Для КОНСТАНТНОГО
    // контейнера (`s^`, `@[const@]`) — ошибка на уровне Trust, а не только в C++ (константность
    // получателя `[]` читается у его выражения).
    if (target != nullptr && writes && target->kind() == ParserToken::Kind::ArrayAccess) {
        const auto* acc = target->as<Binary>();
        if (acc != nullptr && acc->m_left && m_actx.facts().exprState(*acc->m_left).isConst()) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotWrite, b.range());
        }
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
    // Форма логического приведения операнда `!x` — ЕДИНАЯ классификация (см. resolveLogicalConversion),
    // общая с проверкой условий `if`/`while`/`do-while`.
    if (const std::optional<LogicalConversionResolution> res = resolveLogicalConversion(m_actx, rt)) {
        if (res->form == LogicalConversion::UserConversion) {
            // [call.single-entity-and-axes]: вызов объявленной конверсии идентифицируется `DeclId` члена-конверсии.
            applyCallSelection(b, res->decl, res->signature, conversionCallAxes(), res->methodOwner);
        }
        return succeed(res->form);
    }
    // Диагностика: пользовательский тип без валидной `Bool()` — своя (подсказка про конверсию);
    // прочие типы без логического значения — общая «требуется Bool-совместимый операнд».
    const TypeId canon = reg.store().desugaredTypeId(rt);
    if (semantic::isUserOperatorType(reg, rt)) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLogical, b.m_right->range(), reg.printer().typeNameOf(canon));
    } else {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLogicalRequires, b.m_right->range(), reg.printer().typeNameOf(canon));
    }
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticBitwise, b.range());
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
    if (!isBoolType(lt, reg) || !isBoolType(rt, reg)) {
        const AstNodeBase* bad = !isBoolType(lt, reg) ? b.m_left.get() : b.m_right.get();
        const TypeId badType = !isBoolType(lt, reg) ? lt : rt;
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticLogicalOperator, bad ? bad->range() : b.range(), binaryOpSpelling(b.m_op),
                                        reg.printer().typeNameOf(reg.store().desugaredTypeId(badType)));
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnary, b.range(), "-");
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticUnary, b.range(), "+");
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
        const std::array<CallArgSite, 1> sites{operatorOperandSite(m_actx, ot, opnd)};
        const auto out = semantic::resolveUserOperator(m_actx, sym, op::Arity::kIncDec, sites, /*declaredRaw=*/nullptr, isPostfixIncDecOp(b.m_op), b.range());
        if (!out.has_value()) {
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        const FinalizedCall finalized =
            semantic::finishUserOperator(m_actx, b, *out, [this](DictLiteralNode& lit, TypeId target) { m_container.coerceArrayInitToTarget(lit, target); });
        if (finalized.effectiveSignature == INVALID_TYPE_ID) {
            b.lhsType = b.rhsType = b.resultType = b.commonType = QualType{};
            m_actx.facts().setExprType(&b, INVALID_TYPE_ID);
            return INVALID_TYPE_ID;
        }
        const TypeId resolvedReturn = finalized.returnType;
        b.lhsType = QualType::fromTypeId(ot);
        b.rhsType = QualType::fromTypeId(ot);
        b.resultType = b.commonType = QualType::fromTypeId(resolvedReturn);
        b.m_overflowCheck = false;
        m_actx.facts().setExprType(&b, resolvedReturn);
        return resolvedReturn;
    }
    // Bool в арифметике запрещён (как и у `+=`/`-=`): `++`/`--` над Bool - ошибка компиляции.
    const bool isBool = (reg.store().desugaredTypeId(ot) == reg.store().desugaredTypeId(reg.getType(type::Bool)));
    const Group g = reg.groupOf(ot);
    const bool numeric = isArithmeticOrBigGroup(g);
    if (isBool || !numeric) {
        if (isBool) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotUse, b.range(), binaryOpSpelling(b.m_op));
        } else {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorRequires, b.range(), binaryOpSpelling(b.m_op));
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
    // @[pin@]: перемещение/обмен pinned-объекта запрещены (адрес — часть идентичности).
    for (const AstNodeBase* op : {b.m_left.get(), b.m_right.get()}) {
        if (op == nullptr || op->kind() != ParserToken::Kind::Ident) {
            continue;
        }
        const std::string opName(requiredText(*op));
        if (opName == "_") {
            continue; // move-discard `x :=: _`
        }
        if (Symbol* s = m_actx.symbols().resolveMutable(opName); isPinnedTarget(m_actx, s)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMove, b.range(), s->name);
        }
    }
    // Swap/move пишет в оба операнда: const-поле целью быть не может.
    for (const AstNodeBase* op : {b.m_left.get(), b.m_right.get()}) {
        if (op != nullptr && op->kind() == ParserToken::Kind::MemberAccess && m_actx.facts().exprState(*op).isConst()) {
            const auto* ma = op->as<Binary>();
            const std::string field = (ma != nullptr && ma->m_right) ? std::string(requiredText(*ma->m_right)) : std::string{};
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotSwap, b.range(), field);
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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSwap, b.range(), typeDisplay(lt), typeDisplay(rt));
        }
    }
    b.lhsType = QualType::fromTypeId(lt);
    b.rhsType = QualType::fromTypeId(rt);
    b.resultType = b.commonType = QualType::fromTypeId(lt);
    m_actx.facts().setExprType(&b, lt);
    return lt;
}

} // namespace trust
