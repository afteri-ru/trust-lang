#include "semantic/diag.hpp"

// ЕДИНЫЙ примитив семейства «замыкающего» многоточия в списках (аргументы вызова/элементы массива):
// разбор, структурные правила, тип-совместимость и МАТЕРИАЛИЗАЦИЯ (разворот в конкретные элементы).
// Кодогенерация о многоточии не знает: в AST она получает готовый список.
#include "types/type_read.hpp"
#include "semantic/typer/ellipsis.hpp"

#include "diag/diag.hpp"
#include "semantic/core/pass.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "semantic/typer/literal_annotation.hpp"

#include <algorithm>
#include <functional>

namespace trust {

namespace {

/// Классификация ЭЛЕМЕНТА списка по его значению.
struct Classified {
    EllipsisForm form = EllipsisForm::None;
    const AstNodeBase* node = nullptr;
    AstNodePtr operand;
};

Classified classifyValue(const AstNodePtr& value) {
    Classified c;
    if (!value) {
        return c;
    }
    // `... expr ...` (Fill): операнд - единственный ребёнок.
    if (value->kind() == ParserToken::Kind::Filling) {
        c.form = EllipsisForm::Fill;
        c.node = value.get();
        const auto& f = static_cast<const Sequence&>(*value);
        if (!f.m_body.empty()) {
            c.operand = f.m_body[0];
        }
        return c;
    }
    // `...` (Repeat) / `... src` (Spread): пустой m_body - повтор, иначе раскрытие источника.
    if (value->kind() == ParserToken::Kind::Ellipsis) {
        c.node = value.get();
        const auto& seq = static_cast<const Sequence&>(*value);
        if (seq.m_body.empty()) {
            c.form = EllipsisForm::Repeat;
        } else {
            c.form = EllipsisForm::Spread;
            c.operand = seq.m_body.back();
        }
        return c;
    }
    return c;
}

/// Значение элемента списка: массив - ElementMember::m_value, вызов - сам элемент.
const AstNodePtr& arrayCarrier(const AstNodePtr& el) {
    static const AstNodePtr kNone;
    if (!el || !el->is<ElementMember>()) {
        return kNone;
    }
    return static_cast<const ElementMember&>(*el).m_value;
}

const AstNodePtr& callCarrier(const AstNodePtr& el) {
    return el;
}

using Carrier = const AstNodePtr& (*)(const AstNodePtr&);

EllipsisInfo scanList(const std::vector<AstNodePtr>& els, Carrier carrier) {
    EllipsisInfo info;
    for (size_t i = 0; i < els.size(); ++i) {
        const Classified c = classifyValue(carrier(els[i]));
        if (c.form == EllipsisForm::None) {
            ++info.explicitCount;
            continue;
        }
        ++info.count;
        info.form = c.form;
        info.isLast = (i + 1 == els.size());
        if (!info.operand) {
            info.operand = c.operand;
        }
    }
    return info;
}

/// Аксессоры приёмника для материализации.
struct ListAccess {
    /// Список элементов массива (значение в ElementMember::m_value) или аргументов вызова.
    bool arrayElements = false;
    /// Превратить элемент-многоточие в носитель операнда Fill (мутация на месте).
    std::function<void(AstNodePtr& el, const AstNodePtr& operand, TypeId operandType)> makeFillElement;
};

/// ЕДИНЫЙ разворот fill/repeat при известной capacity. targetTypes - целевые типы позиций
/// (проверка совместимости операнда Fill). false - диагностика выдана.
bool expandImpl(std::vector<AstNodePtr>& els, AnalysisContext& actx, const EllipsisInfo& info, const ListAccess& acc, size_t capacity,
                const std::vector<TypeId>& targetTypes, const AstNodeBase& node, std::string_view what) {
    if (info.form == EllipsisForm::None || info.form == EllipsisForm::Spread) {
        return true; // Spread - зона пост-прохода (рантайм-раскрытие не материализуется)
    }
    if (capacity < info.explicitCount) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMore, node.range(), what, info.explicitCount, capacity);
        discardEllipsisElements(els, acc.arrayElements);
        return false;
    }
    if (info.form == EllipsisForm::Repeat && info.explicitCount == 0) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNothing, node.range(), what);
        discardEllipsisElements(els, acc.arrayElements);
        return false;
    }
    const TypeReadModel& reg = actx.registry();
    const TypeId opType = info.operand ? actx.facts().exprType(*info.operand) : INVALID_TYPE_ID;
    if (info.form == EllipsisForm::Fill) {
        for (size_t p = info.explicitCount; p < capacity && p < targetTypes.size(); ++p) {
            // Целочисленный литерал-заполнитель влезает в целую цель (target-directed): та же
            // проверка влезания, что у элементов литерала (intFitsTarget).
            bool compatible = fillingTypeCompatible(reg, opType, targetTypes[p]);
            if (!compatible && info.operand != nullptr && info.operand->kind() == ParserToken::Kind::IntLiteral && targetTypes[p] != INVALID_TYPE_ID) {
                const TypeId tc = reg.store().desugaredTypeId(getUnqualifiedType(targetTypes[p]));
                const Group tg = typeGroupOf(getTypeKind(tc));
                compatible = (tg == Group::kIntegers || tg == Group::kUnsigned) && intFitsTarget(requiredText(*info.operand), getTypeKind(tc));
            }
            if (!compatible) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperandType, node.range(), what, reg.printer().typeNameOf(opType),
                                              reg.printer().typeNameOf(targetTypes[p]));
                discardEllipsisElements(els, acc.arrayElements);
                return false;
            }
        }
    }
    // МАТЕРИАЛИЗАЦИЯ: конкретный список (производная величина в AST не хранится).
    const size_t addCount = capacity - info.explicitCount;
    const size_t ellipsisIndex = els.size() - 1; // многоточие - последнее (проверено validateEllipsis)
    std::vector<AstNodePtr> out;
    out.reserve(capacity);
    for (size_t i = 0; i < info.explicitCount; ++i) {
        out.push_back(els[i]);
    }
    if (info.form == EllipsisForm::Fill) {
        AstNodePtr& fillEl = els[ellipsisIndex];
        acc.makeFillElement(fillEl, info.operand, opType);
        for (size_t r = 0; r < addCount; ++r) {
            out.push_back(fillEl); // один узел -> в C++ ПЕРЕВЫЧИСЛЯЕТСЯ на каждую позицию
        }
    } else { // Repeat: циклический повтор явного префикса (последний цикл усекается по capacity)
        for (size_t r = 0; r < addCount; ++r) {
            out.push_back(els[r % info.explicitCount]);
        }
    }
    els = std::move(out);
    return true;
}

} // namespace

bool fillingTypeCompatible(const TypeReadModel& reg, TypeId operand, TypeId target) {
    if (operand == INVALID_TYPE_ID || target == INVALID_TYPE_ID) {
        return true;
    }
    const TypeId oc = reg.store().desugaredTypeId(operand);
    const TypeId tc = reg.store().desugaredTypeId(target);
    if (oc == tc) {
        return true;
    }
    const TypeId anyId = reg.getType(type_generic::Any);
    if (anyId != INVALID_TYPE_ID && tc == reg.store().desugaredTypeId(anyId)) {
        return true;
    }
    const Group og = typeGroupOf(oc);
    const Group tg = typeGroupOf(tc);
    const bool oNum = (og == Group::kIntegers || og == Group::kUnsigned);
    const bool tNum = (tg == Group::kIntegers || tg == Group::kUnsigned);
    return oNum && tNum && og == tg && typeDataOf(oc) <= typeDataOf(tc);
}

EllipsisInfo scanCallEllipsis(const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return scanList(call.m_args ? *call.m_args : kEmpty, callCarrier);
}

EllipsisInfo scanCallEllipsis(const std::vector<AstNodePtr>& args) {
    return scanList(args, callCarrier);
}

EllipsisInfo scanArrayEllipsis(const DictLiteralNode& node) {
    return scanList(node.m_body, arrayCarrier);
}

bool validateEllipsis(const EllipsisInfo& info, const AstNodeBase& node, AnalysisContext& actx, std::string_view what) {
    if (info.form == EllipsisForm::None) {
        return true;
    }
    if (info.count > 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIs, node.range(), what);
        return false;
    }
    if (!info.isLast) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMust, node.range(), what);
        return false;
    }
    return true;
}

bool expandCallEllipsis(CallExpr& call, AnalysisContext& actx, const EllipsisInfo& info, const std::vector<TypeId>& paramTypes, bool variadic) {
    if (info.form == EllipsisForm::None || info.form == EllipsisForm::Spread || !call.m_args) {
        return true;
    }
    return expandCallEllipsisList(*call.m_args, actx, info, paramTypes, variadic, call);
}

bool expandCallEllipsisList(std::vector<AstNodePtr>& els, AnalysisContext& actx, const EllipsisInfo& info, const std::vector<TypeId>& paramTypes, bool variadic,
                            const AstNodeBase& rangeNode) {
    if (info.form == EllipsisForm::None || info.form == EllipsisForm::Spread) {
        return true;
    }
    if (variadic) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallArgumentsNumberOf, rangeNode.range());
        discardEllipsisElements(els, false);
        return false;
    }
    ListAccess acc;
    acc.arrayElements = false;
    // Вызов: элемент-многоточие заменяется самим операндом (в т.ч. выход из обёртки CallArgument/ElementMember).
    acc.makeFillElement = [](AstNodePtr& el, const AstNodePtr& operand, TypeId) { el = operand; };
    return expandImpl(els, actx, info, acc, paramTypes.size(), info.form == EllipsisForm::Fill ? paramTypes : std::vector<TypeId>{}, rangeNode,
                      "call arguments");
}

bool expandArrayEllipsis(DictLiteralNode& node, AnalysisContext& actx, const EllipsisInfo& info, size_t capacity, TypeId elementType) {
    if (info.form == EllipsisForm::None || info.form == EllipsisForm::Spread) {
        return true;
    }
    ListAccess acc;
    acc.arrayElements = true;
    // Массив: элемент-многоточие - ElementMember; операнд кладётся в его значение (+ тип значения).
    acc.makeFillElement = [](AstNodePtr& el, const AstNodePtr& operand, TypeId operandType) {
        if (el && el->is<ElementMember>()) {
            auto& a = static_cast<ElementMember&>(*el);
            a.m_value = operand;
            a.resultType = QualType::fromTypeId(operandType);
        } else {
            el = operand;
        }
    };
    const std::vector<TypeId> targets(capacity, elementType);
    return expandImpl(node.m_body, actx, info, acc, capacity, targets, node, "array elements");
}

void reportUnresolvedEllipsis(AnalysisContext& actx, const std::vector<AstNodePtr>& roots) {
    std::function<void(const AstNodePtr&)> walk = [&](const AstNodePtr& n) {
        if (!n) {
            return;
        }
        // Только СПИСКОВЫЕ позиции: аргументы вызова и элементы коллекций/конструкций
        // (в остальных позициях Ellipsis - служебный маркер: forward-класс, rest-цель, тело без
        // реализации, `X []= ... dict` (реализовано), вариативные параметры макросов).
        const bool isCall = (n->kind() == ParserToken::Kind::CallExpr);
        const bool isCollection =
            (n->kind() == ParserToken::Kind::ArrayInit || n->kind() == ParserToken::Kind::DictLiteral || n->kind() == ParserToken::Kind::Tuple);
        if (isCall || isCollection) {
            std::vector<AstNodePtr> els;
            if (isCall) {
                const auto& call = static_cast<const CallExpr&>(*n);
                if (call.m_args) {
                    els = *call.m_args;
                }
            } else {
                els = static_cast<const Sequence&>(*n).m_body;
            }
            for (const auto& el : els) {
                const Classified c = classifyValue(isCall ? callCarrier(el) : arrayCarrier(el));
                if (c.form == EllipsisForm::None || !c.node) {
                    continue;
                }
                switch (c.form) {
                case EllipsisForm::Fill:
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFilling, c.node->range());
                    break;
                case EllipsisForm::Repeat:
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticRequiresKnown, c.node->range());
                    break;
                case EllipsisForm::Spread:
                    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticExpansion, c.node->range());
                    break;
                case EllipsisForm::None:
                    break;
                }
            }
        }
        std::vector<AstNodePtr*> slots;
        n->collectChildren(slots);
        for (auto* slot : slots) {
            if (slot) {
                walk(*slot);
            }
        }
    };
    for (const auto& r : roots) {
        walk(r);
    }
}

void discardEllipsisElements(std::vector<AstNodePtr>& elements, bool arrayElements) {
    const Carrier carrier = arrayElements ? arrayCarrier : callCarrier;
    elements.erase(
        std::remove_if(elements.begin(), elements.end(), [&](const AstNodePtr& el) { return classifyValue(carrier(el)).form != EllipsisForm::None; }),
        elements.end());
}

void discardCallEllipsisElements(CallExpr& call) {
    if (call.m_args) {
        discardEllipsisElements(*call.m_args, false);
    }
}

namespace {

/// ЕДИНЫЙ маппинг отказа многоточия в диагностику (форма + причина); очистку элементов выполняет
/// вызывающий overload (носитель диагностики — `CallExpr` либо список аргументов оператора).
void reportEllipsisRejection(AnalysisContext& actx, MapperRange range, CallEllipsisForm form, CallEllipsisRejection rejection, std::string_view name,
                             std::string_view owner) {
    switch (form) {
    case CallEllipsisForm::kFunction:
        switch (rejection) {
        case CallEllipsisRejection::kNamedOrDefaults:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticNamedDefaultArgumentsAre, range, name);
            break;
        case CallEllipsisRejection::kGeneric:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticEllipsisIn, range, name);
            break;
        default:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticFunctionIs, range, name);
            break;
        }
        break;
    case CallEllipsisForm::kMethod:
        if (rejection == CallEllipsisRejection::kNamedOrDefaults) {
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticNamedDefaultArgumentsAreNot, range, name);
        } else {
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticMethodOfTypeIs, range, name, owner);
        }
        break;
    case CallEllipsisForm::kOperatorMember:
        switch (rejection) {
        case CallEllipsisRejection::kNamedOrDefaults:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticNamedDefaultArgumentsAreNot, range, name);
            break;
        case CallEllipsisRejection::kGeneric:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticEllipsisInArguments, range, name);
            break;
        default:
            actx.ctx().diag().reportError(semantic::ErrorId::SemanticFunctionIs, range, name);
            break;
        }
        break;
    case CallEllipsisForm::kUnsupported:
        actx.ctx().diag().reportError(semantic::ErrorId::SemanticEllipsis, range, name);
        break;
    }
}

} // namespace

bool acceptCallEllipsis(AnalysisContext& actx, CallExpr& call, const EllipsisInfo& info, CallEllipsisForm form, bool namedOrDefaults, bool generic,
                        std::size_t signatureCount, std::string_view name, std::string_view owner) {
    const bool formSupports = form != CallEllipsisForm::kUnsupported;
    const CallEllipsisRejection rejection = classifyCallEllipsis(info, formSupports, namedOrDefaults, generic, signatureCount);
    if (rejection == CallEllipsisRejection::kNone) {
        return true;
    }
    reportEllipsisRejection(actx, call.range(), form, rejection, name, owner);
    discardCallEllipsisElements(call);
    return false;
}

bool acceptCallEllipsis(AnalysisContext& actx, MapperRange range, std::vector<AstNodePtr>& args, const EllipsisInfo& info, CallEllipsisForm form,
                        bool namedOrDefaults, bool generic, std::size_t signatureCount, std::string_view name, std::string_view owner) {
    const bool formSupports = form != CallEllipsisForm::kUnsupported;
    const CallEllipsisRejection rejection = classifyCallEllipsis(info, formSupports, namedOrDefaults, generic, signatureCount);
    if (rejection == CallEllipsisRejection::kNone) {
        return true;
    }
    reportEllipsisRejection(actx, range, form, rejection, name, owner);
    discardEllipsisElements(args, false);
    return false;
}

void discardCallEllipsisElements(std::vector<AstNodePtr>& args, CallExpr& call) {
    discardEllipsisElements(args, false);
    if (call.m_args && &*call.m_args != &args) {
        discardEllipsisElements(*call.m_args, false);
    }
}

} // namespace trust
