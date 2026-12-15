#include "semantic/diag.hpp"

#include "types/type_read.hpp"
#include "semantic/typer/arg_casts.hpp"

#include "ast/binary_op.hpp"
#include "ast/value_state.hpp"
#include "ast/ast_nodes.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "types/group.hpp"
#include "semantic/typer/char_literal.hpp"
#include "types/typekind.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/names.hpp"

#include <cstddef>
#include <unordered_set>
#include <utility>
#include <vector>

namespace trust {
namespace {

/// Цель приведения аргумента вызова: параметр `:Any` — цель `Any` (эмиттер конструирует носитель с
/// ТОЧНЫМ trust-тегом значения: C++-приведение к носителю тег не выражает); Auto (внутренний
/// sentinel «не выведен») и неразрешённый вызов — INVALID (приводить некуда).
TypeId callCastTarget(const TypeReadModel& reg, TypeId param) {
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

void fillCall(CallExpr& call, Context& ctx) {
    const TypeReadModel& reg = ctx.readTypes();
    // Обычный вызов - resolvedSignature; перегруженный `operator()` может иметь только
    // resolvedOperator.signature (форма выбрана семантикой, effective-сигнатура не строилась).
    const TypeId signature = call.resolvedSignature != INVALID_TYPE_ID ? call.resolvedSignature : call.resolvedOperator.signature;
    if (signature == INVALID_TYPE_ID) {
        return; // вызов не разрешён (диагностика уже выдана) - материализовать нечего
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(signature);
    EXPECT(fd != nullptr && "materializeArgCasts: resolved signature must be a function type");
    checkArgumentFamilyMismatch(ctx, call, *fd);
    const std::size_t count = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
    std::vector<TypeId> casts;
    casts.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const TypeId param = i < fd->paramTypes.size() ? fd->paramTypes[i] : fd->variadicType;
        casts.push_back(callCastTarget(reg, param));
    }
    call.argCasts = std::move(casts);
}

void fillBinary(Binary& binary, const TypeReadModel& reg) {
    if (binary.resolvedOperator.form == OperatorForm::None) {
        return; // оператор не выбран - приводить нечего
    }
    // Приведения нужны только пути `emitBinaryOpRaw → emitOperatorDispatch`; inc/dec/type-check/
    // swap обрабатываются до dispatch (их форма параметров иная: member-унарные имеют 0 параметров).
    if (isIncDecOp(binary.m_op) || isTypeCheckOp(binary.m_op) || isSwapOp(binary.m_op)) {
        return;
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(binary.resolvedOperator.signature);
    EXPECT(fd != nullptr && "materializeArgCasts: operator signature must be a function type");
    // Запись по подписке `lhs[k] = v` с ОБЪЯВЛЕННЫМ оператором `_setitem_`: форма — member-вызов
    // с параметрами (индексы…, значение); цели приведения — РОВНО параметры выбранной перегрузки
    // (`fd->paramTypes`, как у call). Индексные узлы `[]` несут собственную форму `_getitem_`.
    if (binary.kind() == ParserToken::Kind::AssignOp && binary.m_left && binary.m_left->kind() == ParserToken::Kind::ArrayAccess) {
        binary.argCasts.assign(fd->paramTypes.begin(), fd->paramTypes.end());
        return;
    }
    // `[]`: ЕДИНЫЙ владелец целей приведения ИНДЕКСОВ (как у call/deref) — кодоген читает `argCasts`.
    // Цель индекса i — i-й параметр выбранной перегрузки; хвостовые индексы вариадической формы
    // (тензор `t[i,j,…]`) не приводятся (INVALID = «без приведения»).
    if (binary.kind() == ParserToken::Kind::ArrayAccess) {
        const std::size_t count = !binary.m_indices.empty() ? binary.m_indices.size() : (binary.m_right ? 1u : 0u);
        std::vector<TypeId> casts;
        casts.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            casts.push_back(i < fd->paramTypes.size() ? fd->paramTypes[i] : INVALID_TYPE_ID);
        }
        binary.argCasts = std::move(casts);
        return;
    }
    // Унарный пользовательский оператор (`-x`/`.~.x`): операнд в m_right, m_left пуст. member — 0
    // параметров (получатель = операнд), free — 1; cast-цель — сам операнд.
    const bool unary = (binary.m_left == nullptr);
    std::vector<TypeId> casts;
    if (binary.resolvedOperator.form == OperatorForm::Member) {
        if (unary) {
            EXPECT(fd->paramTypes.empty() && "materializeArgCasts: member unary operator takes no parameter");
        } else {
            EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: member operator must have one parameter");
            casts.push_back(fd->paramTypes[0]); // правый операнд; получатель - левый
        }
    } else if (unary) {
        EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: free unary operator must have one parameter");
        casts.push_back(fd->paramTypes[0]);
    } else {
        EXPECT(fd->paramTypes.size() == 2 && "materializeArgCasts: free operator must have two parameters");
        casts.push_back(fd->paramTypes[0]);
        casts.push_back(fd->paramTypes[1]);
    }
    binary.argCasts = std::move(casts);
}

void fillRefTake(RefTakeExpr& ref, const TypeReadModel& reg) {
    if (ref.resolvedOperator.form == OperatorForm::None) {
        return; // пользовательский оператор '*' не выбран
    }
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(ref.resolvedOperator.signature);
    EXPECT(fd != nullptr && "materializeArgCasts: user operator '*' signature must be a function type");
    std::vector<TypeId> casts;
    if (ref.resolvedOperator.form == OperatorForm::Free) {
        EXPECT(fd->paramTypes.size() == 1 && "materializeArgCasts: free operator '*' must have one parameter");
        casts.push_back(fd->paramTypes[0]);
    }
    ref.argCasts = std::move(casts);
}

void walk(AstNodePtr& node, Context& ctx, std::unordered_set<const std::vector<AstNodePtr>*>& visitedBodies) {
    if (!node) {
        return;
    }
    if (node->is<CallExpr>()) {
        fillCall(*node->as<CallExpr>(), ctx);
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

void checkArgumentFamilyMismatch(Context& ctx, const CallExpr& call, const FunctionTypeData& fd) {
    const TypeReadModel& reg = ctx.readTypes();
    const std::size_t count = call.boundArgs.has_value() ? call.boundArgs->size() : (call.m_args.has_value() ? call.m_args->size() : 0);
    for (std::size_t i = 0; i < count; ++i) {
        const AstNodeBase* value = nullptr;
        bool fromDefault = false;
        if (call.boundArgs.has_value() && i < call.boundArgs->size()) {
            value = (*call.boundArgs)[i].value;
            fromDefault = (*call.boundArgs)[i].isDefault();
        } else if (call.m_args.has_value() && i < call.m_args->size()) {
            value = (*call.m_args)[i].get();
        }
        if (value == nullptr || fromDefault) {
            continue; // default-слот: тип задан объявлением, не аргументом
        }
        const TypeId param = i < fd.paramTypes.size() ? fd.paramTypes[i] : fd.variadicType;
        if (param == INVALID_TYPE_ID) {
            continue;
        }
        const TypeId argType = ast::materializedValueType(*value).getTypeId();
        if (argType == INVALID_TYPE_ID) {
            continue;
        }
        const TypeId argCanon = reg.store().desugaredTypeId(argType);
        TypeId paramCanon = reg.store().desugaredTypeId(param);
        // Нативная ссылка `ref` в позиции аргумента читается как значение (единое правило
        // `overloadConversionRank` и `nativeRefOperandValue`): иначе `ref<StrChar>` ложно
        // считался бы чужим семейством относительно параметра `StrChar`.
        TypeId argOperand = argCanon;
        if (typeRefOf(argCanon) == RefType::kRef) {
            const TypeId pointee = reg.store().getPointeeType(argCanon);
            if (pointee != INVALID_TYPE_ID) {
                argOperand = reg.store().desugaredTypeId(pointee);
            }
        }
        // Символьная конверсия литерала допустима только для ПАРАМЕТРА-ЗНАЧЕНИЯ `Char`; параметр-view
        // (`ptr<Char>`/`Char&`, напр. C-строка `printf`-формата) принимает строковый литерал обычным путём.
        const bool paramIsView = isViewRefKind(typeRefOf(getTypeKind(paramCanon)));
        // Невладеющая view-ссылка на строку (`ref`/`ptr`/`rref`/`ptrptr`/`dependent`): семейство
        // сравнивается с Pointee, иначе `const StrChar&`-параметр ложно отвергался бы как чужое
        // семейство. Разворачиваем только когда АРГУМЕНТ — значение (не сам view-указатель):
        // передача `ptr<Char>` в `ptr<Char>` должна идти обычным сравнением identity.
        // Владеющие умные обёртки (shared/weak/unique/locker) НЕ разворачиваются.
        if (typeRefOf(getTypeKind(argOperand)) == RefType::kValue && paramIsView) {
            const TypeId pointee = reg.store().getPointeeType(paramCanon);
            if (pointee != INVALID_TYPE_ID) {
                paramCanon = reg.store().desugaredTypeId(pointee);
            }
        }
        const Group argGroup = typeGroupOf(argOperand);
        const Group paramGroup = typeGroupOf(paramCanon);
        // Аргумент-строка в символьный параметр: конверсия разрешена ТОЛЬКО для односимвольного
        // строкового литерала своей семьи (`f(" ")`, `s.push_back(" ")`). Несовпадение размера/семьи и
        // не-литеральное значение — явная диагностика (тихий проход C++ был бы битым кодом).
        if (!paramIsView && paramGroup == Group::kChars && argGroup == Group::kStrings) {
            if (is_string_literal_kind(value->kind())) {
                const auto& lit = static_cast<const Literal&>(*value);
                const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, reg, ctx.target());
                if (!cls.has_value()) {
                    continue; // тело/ширина не классифицируются (напр. TChar без провайдера) — своя диагностика
                }
                if (reg.store().stringFamilyCodeOf(cls->element) != reg.store().stringFamilyCodeOf(paramCanon)) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), i + 1, reg.printer().typeNameOf(argCanon),
                                           reg.printer().typeNameOf(paramCanon));
                } else if (cls->count != 1) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticCharLiteral, value->range(), cls->count, reg.printer().typeNameOf(paramCanon));
                } else {
                    // Кодоген печатает литерал символьным C++-литералом (единственный владелец решения).
                    const_cast<Literal&>(lit).convertedCharType = paramCanon;
                }
            } else {
                // Строковое значение (не литерал) в символьный параметр без явного преобразования — ошибка.
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), i + 1, reg.printer().typeNameOf(argCanon),
                                       reg.printer().typeNameOf(paramCanon));
            }
            continue;
        }
        if (!isCharStringFamilyGroup(argGroup) || argGroup != paramGroup || argOperand == paramCanon) {
            continue;
        }
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticCall, value->range(), i + 1, reg.printer().typeNameOf(argOperand),
                               reg.printer().typeNameOf(paramCanon));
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
