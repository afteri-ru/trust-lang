#include "semantic/diag.hpp"

#include "types/type_read.hpp"
#include "types/type/numeric_conversion.hpp"
#include "types/type/ref_conversion.hpp"
#include "semantic/typer/arg_casts.hpp"
#include "semantic/typer/overload_call.hpp"

#include "ast/binary_op.hpp"
#include "ast/value_state.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "types/group.hpp"
#include "semantic/typer/char_literal.hpp"
#include "semantic/typer/type_inference.hpp"
#include "types/typekind.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/names.hpp"
#include "sourcemap/writer.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {
namespace {

void fillCall(CallExpr& call, Context& ctx) {
    const TypeReadModel& reg = ctx.readTypes();
    const TypeId signature = ast::callSiteOf(call).effectiveSignature();
    if (signature == INVALID_TYPE_ID) {
        return; // вызов не разрешён (диагностика уже выдана) - материализовать нечего
    }
    // Вызов значения: приведения аргументов нужны только для generic-инстанциации (эффективная
    // сигнатура отличается от объявленной); не-generic value-call и зависимые синтетические
    // объявления (tensor-методы, `std::format`) приводят аргументы на стороне C++/семантики.
    if (isValueCalleeCall(ast::callSiteOf(call).axes())) {
        const CallableOverload* record = reg.callables().find(ast::callSiteOf(call).callee());
        if (record == nullptr || record->signature == signature) {
            return;
        }
    } else if (const CallableOverload* record = reg.callables().find(ast::callSiteOf(call).callee()); record != nullptr && record->signatureDependent) {
        return;
    }
    // Понижение аргументов выбранной операции (print/format/варargs-runtime) — факт записи `Callable`,
    // а не обычные объявленные приведения: аргументы эмитит кодоген, `argumentCasts` не материализуются.
    if (reg.callables().argumentLoweringOf(ast::callSiteOf(call).callee()) != ArgumentLowering::kDeclared) {
        return;
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(signature);
    EXPECT(fd != nullptr && "materializeArgCasts: resolved signature must be a function type");
    checkArgumentFamilyMismatch(ctx, call, *fd);
    call.callResolution.setArgumentCasts(buildArgumentCasts(reg, *fd, ast::argumentCount(call)));
}

void fillDict(DictLiteralNode& dict, Context& ctx) {
    if (ast::callSiteOf(dict).effectiveSignature() == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = ctx.readTypes();
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(dict).effectiveSignature());
    EXPECT(fd != nullptr && "materializeArgCasts: constructor signature must be a function type");
    const std::size_t count = ast::callSiteOf(dict).hasBoundArguments() ? ast::callSiteOf(dict).boundArgumentCount() : dict.m_body.size();
    dict.callResolution.setArgumentCasts(buildArgumentCasts(reg, *fd, count));
    for (std::size_t i = 0; i < count; ++i) {
        const AstNodeBase* value = nullptr;
        bool fromDefault = false;
        if (ast::callSiteOf(dict).hasBoundArguments()) {
            const BoundArgument* bound = ast::callSiteOf(dict).boundArgumentAt(i);
            value = bound != nullptr ? bound->value : nullptr;
            fromDefault = bound != nullptr && bound->isDefault();
        } else if (i < dict.m_body.size() && dict.m_body[i] && dict.m_body[i]->is<ElementMember>()) {
            value = dict.m_body[i]->as<ElementMember>()->m_value.get();
        }
        const TypeId param = i < fd->paramTypes.size() ? fd->paramTypes[i] : fd->variadicType;
        checkArgumentFamilyMismatchForValue(ctx, value, param, i + 1, fromDefault);
    }
}

void fillBinary(Binary& binary, const TypeReadModel& reg) {
    if (!isOperatorCall(ast::callSiteOf(binary).axes())) {
        return; // оператор не выбран - приводить нечего
    }
    // Приведения нужны только пути `emitBinaryOpRaw → emitOperatorDispatch`; inc/dec/type-check/
    // swap обрабатываются до dispatch (их форма параметров иная: member-унарные имеют 0 параметров).
    if (isIncDecOp(binary.m_op) || isTypeCheckOp(binary.m_op) || isSwapOp(binary.m_op)) {
        return;
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(binary).effectiveSignature());
    EXPECT(fd != nullptr && "materializeArgCasts: operator signature must be a function type");
    // Запись по подписке `lhs[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_`: форма — member-вызов
    // с параметрами (индексы…, значение); цели приведения — РОВНО параметры выбранной перегрузки
    // (`fd->paramTypes`, как у call) через единый сборщик `buildArgumentCasts`.
    if (binary.kind() == ParserToken::Kind::AssignOp && binary.m_left && binary.m_left->kind() == ParserToken::Kind::ArrayAccess) {
        binary.callResolution.setArgumentCasts(buildArgumentCasts(reg, *fd, fd->paramTypes.size()));
        return;
    }
    // `[]`: ЕДИНЫЙ владелец целей приведения ИНДЕКСОВ (как у call/deref) — кодоген читает `argumentCasts`.
    // Цель индекса i — i-й параметр выбранной перегрузки; хвостовые индексы вариадической формы
    // (тензор `t[i,j,…]`) не приводятся (INVALID = «без приведения»).
    if (binary.kind() == ParserToken::Kind::ArrayAccess) {
        const std::size_t count = ast::callSiteOf(binary).hasBoundArguments()
                                      ? ast::callSiteOf(binary).boundArgumentCount()
                                      : (!binary.m_indices.empty() ? binary.m_indices.size() : (binary.m_right ? 1u : 0u));
        std::vector<TypeId> casts = buildArgumentCasts(reg, *fd, std::min(count, fd->paramTypes.size()));
        casts.resize(count, INVALID_TYPE_ID);
        binary.callResolution.setArgumentCasts(std::move(casts));
        return;
    }
    // Унарный пользовательский оператор (`-x`/`.~.x`): операнд в m_right, m_left пуст. member — 0
    // параметров (получатель = операнд), free — 1; cast-цель — сам операнд.
    const bool unary = (binary.m_left == nullptr);
    std::size_t castCount = 0;
    if (isMemberOperatorCall(ast::callSiteOf(binary).selection())) {
        if (unary) {
            EXPECT(fd->paramTypes.empty() && "materializeArgCasts: member unary operator takes no parameter");
        } else {
            EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: member operator must have one parameter");
            castCount = 1; // правый операнд; получатель - левый
        }
    } else if (unary) {
        EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: free unary operator must have one parameter");
        castCount = 1;
    } else {
        EXPECT(fd->paramTypes.size() == 2 && "materializeArgCasts: free operator must have two parameters");
        castCount = 2;
    }
    binary.callResolution.setArgumentCasts(buildArgumentCasts(reg, *fd, castCount));
}

void fillRefTake(RefTakeExpr& ref, const TypeReadModel& reg) {
    if (!isOperatorCall(ast::callSiteOf(ref).axes())) {
        return; // пользовательский оператор '*' не выбран
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(ast::callSiteOf(ref).effectiveSignature());
    EXPECT(fd != nullptr && "materializeArgCasts: user operator '*' signature must be a function type");
    const bool freeCall = isFreeOperatorCall(ast::callSiteOf(ref).selection());
    if (freeCall) {
        EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: free operator '*' must have one parameter");
    }
    ref.callResolution.setArgumentCasts(buildArgumentCasts(reg, *fd, freeCall ? 1u : 0u));
}

void walk(AstNodePtr& node, Context& ctx, std::unordered_set<const std::vector<AstNodePtr>*>& visitedBodies) {
    if (!node) {
        return;
    }
    if (node->is<CallExpr>()) {
        fillCall(*node->as<CallExpr>(), ctx);
    } else if (node->is<DictLiteralNode>()) {
        fillDict(*node->as<DictLiteralNode>(), ctx);
    } else if (node->is<Binary>()) {
        fillBinary(*node->as<Binary>(), ctx.readTypes());
    } else if (node->is<RefTakeExpr>()) {
        fillRefTake(*node->as<RefTakeExpr>(), ctx.readTypes());
    }
    // Тело импортируемого модуля — отдельный вектор узлов (`ModuleNode::parts()[].body`), НЕ слот
    // узла: общий обход его не видит, но неявные конверсии в телах модулей обязаны материализоваться
    // так же, как в главном юните (иначе модульный кодоген печатает сырые строковые литералы).
    // `visitedBodies` защищает от повторного/циклического обхода (импорт A↔B).
    if (node->is<ModuleNode>()) {
        for (const auto& part : static_cast<ModuleNode&>(*node).parts()) {
            if (part.body && visitedBodies.insert(part.body.get()).second) {
                for (auto& child : *part.body) {
                    walk(child, ctx, visitedBodies);
                }
            }
        }
    }
    std::vector<AstNodePtr*> children;
    node->collectChildren(children);
    for (AstNodePtr* child : children) {
        walk(*child, ctx, visitedBodies);
    }
}

} // namespace

TypeId callArgCastTarget(const TypeReadModel& reg, TypeId param) {
    if (param == INVALID_TYPE_ID) {
        return INVALID_TYPE_ID;
    }
    const TypeId c = reg.store().desugaredTypeId(param);
    const TypeId autoId = reg.store().desugaredTypeId(reg.getType(type_generic::Auto));
    if (c == autoId) {
        return INVALID_TYPE_ID;
    }
    // Тип замыкания не имеет C++-имени: приведение к нему невыразимо. Аргумент передаётся как есть
    // (C++ выводит типовой параметр из значения / применяет конверсию closure→std::function).
    if (reg.store().isClosureType(c)) {
        return INVALID_TYPE_ID;
    }
    return param;
}

std::vector<TypeId> buildArgumentCasts(const TypeReadModel& reg, const FunctionTypeData& fd, std::size_t argCount, std::size_t paramOffset) {
    std::vector<TypeId> casts;
    casts.reserve(argCount);
    for (std::size_t i = 0; i < argCount; ++i) {
        const std::size_t pi = paramOffset + i;
        const TypeId param = pi < fd.paramTypes.size() ? fd.paramTypes[pi] : fd.variadicType;
        casts.push_back(callArgCastTarget(reg, param));
    }
    return casts;
}

void checkArgumentFamilyMismatchForValue(Context& ctx, const AstNodeBase* value, TypeId param, std::size_t argNumber, bool fromDefault) {
    if (value == nullptr || fromDefault || param == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = ctx.readTypes();
    // `_` (none-литерал) аргументом: пустое значение допустимо только для цели-обёртки;
    // для значения — специализированная диагностика (а не «undeclared identifier» из C++).
    if (isNoneMarker(value)) {
        const TypeId pc = reg.store().desugaredTypeId(param);
        if (!isNoneLiteralTargetType(reg, pc)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticNoneUnsupported, value->range(), reg.printer().typeNameOf(pc));
        }
        return;
    }
    const TypeId argType = ast::materializedValueType(*value).getTypeId();
    if (argType == INVALID_TYPE_ID) {
        return;
    }
    const TypeId argCanon = reg.store().desugaredTypeId(argType);
    TypeId paramCanon = reg.store().desugaredTypeId(param);
    // Снятие pointee-const (`shared<const T>`→`shared<T>`, `ptr<const T>`→`ptr<T>`) запрещено
    // (C++-правило, безопасность): диагностика с ОБОИМИ квалифицированными типами.
    if (hasPointeeConstDrop(reg, argCanon, paramCanon)) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticReferencePointee, value->range(), reg.printer().typeNameOf(argCanon),
                               reg.printer().typeNameOf(paramCanon));
        return;
    }
    // Нативная ссылка `ref` в позиции аргумента читается как значение (единое правило
    // `overloadConversionRank` и `nativeRefOperandValue`): иначе `ref<std::string>` ложно
    // считался бы чужим семейством относительно параметра `std::string`.
    TypeId argOperand = argCanon;
    const std::optional<RefType> argRefKind = typeRefOf(argCanon);
    if (argRefKind.has_value() && isLvalueNativeRefKind(*argRefKind)) {
        const TypeId pointee = reg.store().getPointeeType(argCanon);
        if (pointee != INVALID_TYPE_ID) {
            argOperand = reg.store().desugaredTypeId(pointee);
        }
    }
    // Символьная конверсия литерала допустима только для ПАРАМЕТРА-ЗНАЧЕНИЯ `Char`; параметр-view
    // (`ptr<Char>`/`Char&`, напр. C-строка `printf`-формата) принимает строковый литерал обычным путём.
    const std::optional<RefType> paramRefKind = typeRefOf(getTypeKind(paramCanon));
    const bool paramIsView = paramRefKind.has_value() && isViewRefKind(*paramRefKind);
    // Невладеющая view-ссылка на строку (`ref`/`ptr`/`rref`): семейство
    // сравнивается с Pointee, иначе `const std::string&`-параметр ложно отвергался бы как чужое
    // семейство. Разворачиваем только когда АРГУМЕНТ — значение (не сам view-указатель): передача
    // `ptr<Char>` в `ptr<Char>` должна идти обычным сравнением identity. Владеющие умные обёртки
    // (shared/weak/unique) НЕ разворачиваются.
    if (!typeRefOf(getTypeKind(argOperand)).has_value() && paramIsView) {
        const TypeId pointee = reg.store().getPointeeType(paramCanon);
        if (pointee != INVALID_TYPE_ID) {
            paramCanon = reg.store().desugaredTypeId(pointee);
        }
    }
    const Group argGroup = typeGroupOf(argOperand);
    const Group paramGroup = typeGroupOf(paramCanon);
    // Потеря точности/диапазона при числовой конверсии аргумента (`Float* → Int*`,
    // `Float64 → Float32`) — ошибка с fix-it, единый владелец правила `isLossyNumericConversion`.
    if (isLossyNumericConversion(reg, argOperand, paramCanon)) {
        const std::string srcName = reg.printer().typeNameOf(argOperand);
        const std::string dstName = reg.printer().typeNameOf(paramCanon);
        auto* entry = ctx.diag().reportError(trust::semantic::ErrorId::SemanticValue, value->range(), srcName, dstName, dstName);
        const MapperRange r = value->range();
        if (entry != nullptr && !r.isInvalid() && ctx.source().isValid(r)) {
            const std::string_view text = ctx.source().textOf(r);
            if (!text.empty()) {
                ctx.diag().fixit(entry, r, std::format(":{}({})", dstName, text));
            }
        }
        return;
    }
    // Аргумент-строка в символьный параметр: конверсия разрешена ТОЛЬКО для односимвольного
    // строкового литерала своей семьи (`f(" ")`, `s.push_back(" ")`). Несовпадение размера/семьи и
    // не-литеральное значение — явная диагностика (тихий проход C++ был бы битым кодом).
    if (!paramIsView && paramGroup == Group::kChars && argGroup == Group::kStrings) {
        if (is_string_literal_kind(value->kind())) {
            const auto& lit = static_cast<const Literal&>(*value);
            const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, reg, ctx.target());
            if (!cls.has_value()) {
                return; // тело/ширина не классифицируются (напр. TChar без провайдера) — своя диагностика
            }
            if (reg.store().stringFamilyCodeOf(cls->element) != reg.store().stringFamilyCodeOf(paramCanon)) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), argNumber, reg.printer().typeNameOf(argCanon),
                                       reg.printer().typeNameOf(paramCanon));
            } else if (cls->count != 1) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticCharLiteral, value->range(), cls->count, reg.printer().typeNameOf(paramCanon));
            } else {
                // Кодоген печатает литерал символьным C++-литералом (единственный владелец решения).
                const_cast<Literal&>(lit).convertedCharType = paramCanon;
            }
        } else {
            // Строковое значение (не литерал) в символьный параметр без явного преобразования — ошибка.
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), argNumber, reg.printer().typeNameOf(argCanon),
                                   reg.printer().typeNameOf(paramCanon));
        }
        return;
    }
    // Легальная конверсия ссылочных видов (напр. добавление pointee-const `T*` → `const T*`,
    // единая таблица `refConversionRule`) — не семейное несовпадение даже при совпадении групп.
    const bool allowedRefConversion = typeRefOf(getTypeKind(argOperand)).has_value() && typeRefOf(getTypeKind(paramCanon)).has_value() &&
                                      refConversionRule(reg, argOperand, paramCanon).allowed;
    if (!isCharStringFamilyGroup(argGroup) || argGroup != paramGroup || argOperand == paramCanon || allowedRefConversion) {
        return;
    }
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), argNumber, reg.printer().typeNameOf(argOperand),
                           reg.printer().typeNameOf(paramCanon));
}

void checkArgumentFamilyMismatch(Context& ctx, const CallExpr& call, const FunctionTypeData& fd) {
    const std::size_t count = ast::argumentCount(call);
    for (std::size_t i = 0; i < count; ++i) {
        const AstNodeBase* value = nullptr;
        bool fromDefault = false;
        if (ast::callSiteOf(call).hasBoundArguments()) {
            const BoundArgument* bound = ast::callSiteOf(call).boundArgumentAt(i);
            value = bound != nullptr ? bound->value : nullptr;
            fromDefault = bound != nullptr && bound->isDefault();
        } else if (call.m_args.has_value() && i < call.m_args->size()) {
            value = (*call.m_args)[i].get();
        }
        const TypeId param = i < fd.paramTypes.size() ? fd.paramTypes[i] : fd.variadicType;
        checkArgumentFamilyMismatchForValue(ctx, value, param, i + 1, fromDefault);
    }
}

void materializeArgCasts(std::vector<AstNodePtr>& roots, Context& ctx) {
    // Тела импортируемых модулей достижимы через части сайтов импорта; `visitedBodies`
    // гарантирует однократный обход каждого тела (общий с main-обходом набор).
    std::unordered_set<const std::vector<AstNodePtr>*> visitedBodies;
    for (AstNodePtr& root : roots) {
        walk(root, ctx, visitedBodies);
    }
}

} // namespace trust
