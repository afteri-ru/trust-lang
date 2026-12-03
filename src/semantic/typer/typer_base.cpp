// Общая база типизаторов выражений: сервисы драйвера и проверки присваивания.
#include "types/type_read.hpp"
#include "types/call.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/typer_base.hpp"
#include "semantic/typer/tensor_source_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/namespace_scope.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/type_inference.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "types/group.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/union_closure.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "types/tensor_source.hpp"
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace trust {

namespace {
/// Совместимость значения с ВНУТРЕННИМ типом optional-цели: exact, numeric (с последующей
/// проверкой сужения), создание ссылки из значения, либо рекурсивно для вложенного Optional.
bool optionalInnerCompatible(const TypeReadModel& reg, TypeId target, TypeId source) {
    if (target == INVALID_TYPE_ID || source == INVALID_TYPE_ID) {
        return false;
    }
    const TypeId tc = reg.store().desugaredTypeId(target);
    const TypeId sc = reg.store().desugaredTypeId(source);
    if (tc == sc) {
        return true;
    }
    const auto* opt = reg.store().getTypeDataAs<NativeTemplateTypeData>(tc);
    if (opt != nullptr && opt->templateOf != INVALID_TYPE_ID && opt->args.size() == 1 &&
        reg.store().desugaredTypeId(opt->templateOf) == optionalBaseType(reg)) {
        return optionalInnerCompatible(reg, opt->args[0], source);
    }
    if (isArithmeticGroup(typeGroupOf(tc)) && isArithmeticGroup(typeGroupOf(sc))) {
        return true;
    }
    // Создание владеющей ссылки из значения (`Optional<Shared<T>> ← value`).
    if (typeRefOf(tc) != RefType::kValue && typeRefOf(sc) == RefType::kValue) {
        return true;
    }
    return false;
}

} // namespace

TyperBase::TyperBase(AnalysisContext& actx, NameResolutionPass& core)
: m_actx(actx)
, m_core(core) {
}

void TyperBase::recordInferredWriteSite(const AstNodeBase* decl, Binary* assign) {
    if (decl != nullptr && assign != nullptr) {
        m_inferredWriteSites[decl].push_back(assign);
    }
}

void TyperBase::widenInferredTarget(const AstNodeBase* lhs, TypeId result) {
    if (!lhs || lhs->kind() != ParserToken::Kind::Ident || result == INVALID_TYPE_ID) {
        return;
    }
    Symbol* s = m_actx.symbols().resolveMutable(requiredText(*lhs));
    if (!s || !s->type.isInferred()) {
        return;
    }
    const TypeReadModel& reg = m_actx.registry();
    const VarDecl* vd = (s->decl && s->decl->kind() == ParserToken::Kind::VarDecl) ? static_cast<const VarDecl*>(s->decl) : nullptr;
    TypeId stored = result;
    const bool isOptionalDecl = vd != nullptr && vd->has_attr(m_actx.ctx().attrs(), attr::Optional);
    if (isOptionalDecl) {
        const TypeId cur = s->type.getTypeId();
        const bool resultIsOptional = isOptionalTypeId(reg, result);
        if (cur == INVALID_TYPE_ID) {
            if (resultIsOptional) {
                // Нельзя вывести внутренний тип: источник уже Optional — нужен явный тип.
                m_actx.ctx().diag().report(Severity::Error, lhs->range(),
                                           "cannot infer the inner type of optional '{}' from an optional assignment; "
                                           "use an explicit '{}? : Optional<...>' type",
                                           requiredText(*lhs), requiredText(*lhs));
                return;
            }
            stored = makeOptionalType(m_actx.registry(), result);
        } else {
            const auto* curOpt = reg.store().getTypeDataAs<NativeTemplateTypeData>(reg.store().desugaredTypeId(cur));
            if (resultIsOptional) {
                return; // Optional<T> = Optional<U>: совместимость проверит checkAssignmentNarrowing
            }
            if (curOpt != nullptr && !curOpt->args.empty()) {
                const TypeId curInner = reg.store().desugaredTypeId(curOpt->args[0]);
                const TypeId nwInner = reg.store().desugaredTypeId(result);
                const bool compatible = curInner == nwInner || (isArithmeticGroup(typeGroupOf(curInner)) && isArithmeticGroup(typeGroupOf(nwInner)));
                if (!compatible) {
                    m_actx.ctx().diag().report(Severity::Error, lhs->range(), "cannot assign type '{}' to optional '{}' whose inner type was inferred as '{}'",
                                               reg.printer().typeNameOf(nwInner), requiredText(*lhs), reg.printer().typeNameOf(curInner));
                    return;
                }
            }
            stored = makeOptionalType(m_actx.registry(), result);
        }
        if (stored == INVALID_TYPE_ID) {
            m_actx.ctx().diag().report(Severity::Error, lhs->range(), "cannot materialize Optional type for '{}'", requiredText(*lhs));
            return;
        }
    }
    // Тип-состояние выводимой переменной расширяется по записям. Совместимые (равный тип или
    // арифметические) записи ведут общий тип (как раньше); НЕСОВМЕСТИМЫЕ конкретные категории
    // (число ↔ строка и т.п.) расширяются до ЗАМКНУТОГО набора-значения (variant) с настраиваемой
    // диагностикой (default Warning). Открытое множество (нетипизированный источник) — явная ошибка
    // с требованием аннотации `:Any` (тихий std::any-fallback запрещён, AGENTS §5).
    {
        const TypeId cur = s->type.getTypeId();
        const TypeId nw = getUnqualifiedType(stored);
        if (cur != INVALID_TYPE_ID && nw != INVALID_TYPE_ID) {
            const TypeId cc = reg.store().desugaredTypeId(cur);
            const TypeId nc = reg.store().desugaredTypeId(nw);
            const bool compatible = (cc == nc) || (isArithmeticGroup(typeGroupOf(cc)) && isArithmeticGroup(typeGroupOf(nc)));
            if (!compatible) {
                std::string disp{requiredText(*lhs)};
                if (!disp.empty() && disp.front() == '$') {
                    disp.erase(0, 1); // DSL-сигил: показываем имя без служебного '$'
                }
                std::vector<TypeId> members = unionMemberTypes(reg, cc);
                members.push_back(nc);
                // Представление ЗНАЧЕНИЯ by-value не уже объединения наблюдаемых типов: сведение только
                // арифметики; иерархия записей НЕ сводится к базе (копия в базу срезала бы значение —
                // copy/dtor наблюдаемы, R52). Иначе тип переменной не выводится — нужна аннотация.
                const UnionClosure widened = closedUnionOf(m_actx.registry(), members, UnionReduction::kRepresentableTypes);
                if (!widened.type.has_value()) {
                    if (widened.rejection == UnionRejection::kOpenMember) {
                        // Набор не замкнут (есть Auto/Any/нетипизированный источник) — требуется аннотация.
                        m_actx.ctx().diag().report(Severity::Error, lhs->range(),
                                                   "cannot assign type '{}' to '{}' whose type was inferred as '{}'; the value types are not a closed set — "
                                                   "use an explicit '{} :Any := _' to allow values of different types",
                                                   reg.printer().typeNameOf(nc), disp, reg.printer().typeNameOf(cc), disp);
                    } else if (widened.rejection == UnionRejection::kNominalSubtype) {
                        // Набор замкнут, но связанные типы записей невыразимы by-value: молчаливая
                        // срезка запрещена, тип не выводится.
                        m_actx.ctx().diag().report(Severity::Error, lhs->range(),
                                                   "cannot assign type '{}' to '{}' whose type was inferred as '{}'; the value types have no single by-value "
                                                   "representation (related record types would be sliced) — annotate '{}' explicitly",
                                                   reg.printer().typeNameOf(nc), disp, reg.printer().typeNameOf(cc), disp);
                    } else {
                        // Набор замкнут, но невыразим by-value по иной причине (член-набор/нехранимый член):
                        // тип не выводится, нужна аннотация.
                        m_actx.ctx().diag().report(Severity::Error, lhs->range(),
                                                   "cannot assign type '{}' to '{}' whose type was inferred as '{}'; the value types have no single by-value "
                                                   "representation — annotate '{}' explicitly",
                                                   reg.printer().typeNameOf(nc), disp, reg.printer().typeNameOf(cc), disp);
                    }
                    return; // тип не перетираем; ошибка останавливает конвейер
                }
                stored = *widened.type;
                m_actx.ctx().report(lhs->range(), semantic::DiagId::WidenVariant,
                                    "'{}' was inferred as '{}' but is assigned a value of incompatible type '{}'; a group change is not an allowed widening "
                                    "(use an explicit type set or ':Any'; allow with -Wwiden-variant=warning)",
                                    disp, reg.printer().typeNameOf(cc), reg.printer().typeNameOf(nc));
            }
        }
    }
    // Живой type-state расширяется; ранее установленный const сохраняется, inferred взводится.
    const bool wasConst = s->type.isConst();
    s->type = QualType::fromTypeId(stored).withInferred();
    if (wasConst) {
        s->type = s->type.withConst();
    }
    // Отложенная материализация (R47): все ранее типизированные записи цели получают ФИНАЛЬНЫЙ
    // тип. Без этого кодоген видел бы у ранних присваиваний до-widening тип и не выбирал
    // альтернативу variant (артефакт не собирался).
    if (const auto sites = m_inferredWriteSites.find(s->decl); sites != m_inferredWriteSites.end()) {
        for (Binary* site : sites->second) {
            site->lhsType = QualType::fromTypeId(stored);
        }
    }
    // Поле record — ТОТ ЖЕ путь, что переменная (R1): финальный тип материализуется во
    // ВЛАДЕЛЬЦА-форму. Если цель — поле текущего тела типа, обновляем запись формы по `DeclId`
    // (R14); для локальной переменной формы нет — вызов вернёт false (не ошибка).
    if (vd != nullptr) {
        const TypeId body = m_actx.namespaces().currentTypeBodyId();
        if (body != INVALID_TYPE_ID) {
            (void)m_actx.registry().store().updateRecordFieldType(body, vd->declId(), QualType::fromTypeId(stored).withoutInferred());
        }
    }
    // Обновить выведенный тип на узле объявления (VarDecl), чтобы декларация использовала
    // финальный join после сброса скоуп-стека (транспилятор читает VarDecl::inferredType).
    if (s->decl && s->decl->kind() == ParserToken::Kind::VarDecl) {
        static_cast<VarDecl*>(s->decl)->inferredType = QualType::fromTypeId(stored).withoutInferred();
    }
}

void TyperBase::checkConstViewAssignment(const AstNodeBase* valueNode, QualType sourceState, QualType targetState, std::string_view targetName) {
    if (valueNode == nullptr || !sourceState.isValid() || !targetState.isValid()) {
        return;
    }
    // Правило — только для ссылок: константную цель (`&^`/`const T*`/`const Shared<T>`) нельзя
    // присвоить неконстантной ссылке. Обратное (const-цель из неконстантного источника) — разрешено.
    if (typeRefOf(sourceState.getTypeId()) == RefType::kValue || typeRefOf(targetState.getTypeId()) == RefType::kValue) {
        return;
    }
    if (isConstView(sourceState) && !isConstView(targetState)) {
        m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                   "cannot make a non-const reference '{}' from a const reference; declare the target as const "
                                   "(e.g. '&^...' / `@[readonly]`)",
                                   targetName);
    }
}

void TyperBase::checkAssignmentNarrowing(const AstNodeBase* valueNode, TypeId sourceType, TypeId targetType, std::string_view targetName) {
    (void)targetName;
    if (valueNode == nullptr || sourceType == INVALID_TYPE_ID || targetType == INVALID_TYPE_ID) {
        return;
    }
    const TypeReadModel& reg = m_actx.registry();
    const TypeId sc = reg.store().desugaredTypeId(sourceType);
    const TypeId dc = reg.store().desugaredTypeId(targetType);
    // Closure-тип не имеет C++-имени для trust-тега носителя `:Any` — явная семантическая ошибка.
    if (isAnyType(dc, reg) && reg.store().isClosureType(sc)) {
        m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "a closure type cannot be converted to ':Any' (no C++ type name)");
        return;
    }
    // Функциональная цель: совместимость сигнатур — единое правило
    // `functionValueTypesCompatible` (types/call). Не-вызываемое значение в функцию — явная
    // ошибка анализатора, а не отказ C++-компилятора.
    if (reg.store().getTypeDataAs<FunctionTypeData>(dc) != nullptr) {
        if (reg.store().getTypeDataAs<FunctionTypeData>(sc) == nullptr) {
            if (reg.store().isClosureType(sc)) {
                if (!functionValueTypesCompatible(reg, sourceType, targetType)) {
                    m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                               "a closure type cannot be converted to functional type '{}': a generic lambda has a templated call operator",
                                               reg.printer().typeNameOf(dc));
                }
                return;
            }
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "cannot assign a non-callable value of type '{}' to functional type '{}'",
                                       reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
            return;
        }
        if (!functionValueTypesCompatible(reg, sourceType, targetType)) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "functional signature mismatch: cannot assign '{}' to '{}'",
                                       reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
        }
        return;
    }
    // Optional-совместимость: цель Optional<T> принимает значение, совместимое с T
    // (рекурсивно по существующим правилам: value, reference-kind, numeric narrowing).
    const auto* dstOptional = reg.store().getTypeDataAs<NativeTemplateTypeData>(dc);
    if (dstOptional != nullptr && dstOptional->templateOf != INVALID_TYPE_ID && reg.store().desugaredTypeId(dstOptional->templateOf) == optionalBaseType(reg)) {
        const auto* srcOptional = reg.store().getTypeDataAs<NativeTemplateTypeData>(sc);
        const bool sourceIsOptional = srcOptional != nullptr && srcOptional->templateOf != INVALID_TYPE_ID &&
                                      reg.store().desugaredTypeId(srcOptional->templateOf) == optionalBaseType(reg);
        if (sourceIsOptional) {
            if (dstOptional->args.size() == 1 && srcOptional->args.size() == 1 &&
                reg.store().desugaredTypeId(dstOptional->args[0]) == reg.store().desugaredTypeId(srcOptional->args[0])) {
                return;
            }
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "optional inner type mismatch: cannot assign '{}' to '{}'",
                                       reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
            return;
        }
        if (dstOptional->args.size() == 1) {
            if (!optionalInnerCompatible(reg, dstOptional->args[0], sourceType)) {
                m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "type '{}' is incompatible with optional '{}'", reg.printer().typeNameOf(sc),
                                           reg.printer().typeNameOf(dc));
                return;
            }
            checkAssignmentNarrowing(valueNode, sourceType, dstOptional->args[0], targetName);
        }
        return;
    }
    // Optional-источник нельзя молча положить в не-optional цель: нужен явный доступ к значению.
    const auto* srcOptional = reg.store().getTypeDataAs<NativeTemplateTypeData>(sc);
    if (srcOptional != nullptr && srcOptional->templateOf != INVALID_TYPE_ID && reg.store().desugaredTypeId(srcOptional->templateOf) == optionalBaseType(reg)) {
        m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "cannot copy optional '{}' into non-optional '{}'; use an explicit optional access",
                                   reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
        return;
    }
    const TypeKind sKind = getTypeKind(sc);
    const TypeKind dKind = getTypeKind(dc);
    const Group sg = typeGroupOf(sKind);
    const Group dg = typeGroupOf(dKind);
    // Контракт value-vs-reference (см. types/type/REFType.md «двухосевая модель»): источник или цель -
    // ссылочный тип. Правила:
    //   * цель-ссылка + источник-значение: создание владеющей обёртки (Shared/Unique) - ВАЛИДНО
    //     (`x : &Int32 := 5`); Weak из значения невозможен (нужна существующая shared-ссылка);
    //   * источник-ссылка + цель-значение: копирование ссылки в значение - нарушение контракта
    //     (диагностика + fixit `*<name>` - локер);
    //   * обе ссылки: оси владения (shared/weak vs unique) и pointee-типы обязаны совпадать.
    const RefType srt = typeRefOf(sKind);
    const RefType drt = typeRefOf(dKind);
    const bool sRef = srt != RefType::kValue;
    const bool dRef = drt != RefType::kValue;
    if (sRef || dRef) {
        std::string srcName(reg.printer().typeNameOf(sc));
        std::string dstName(reg.printer().typeNameOf(dc));
        if (dRef && !sRef) {
            if (drt == RefType::kWeak) {
                m_actx.ctx().diag().report(
                    Severity::Error, valueNode->range(),
                    "cannot initialize a weak reference from a value '{}'; weak requires an existing shared reference (use '& <shared_var>')", srcName);
            }
            return; // shared/unique из значения - валидно (владеющая обёртка), числовое сужение неприменимо
        }
        if (sRef && !dRef) {
            auto* entry = m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                                     "cannot copy a reference '{}' into a value variable '{}'; use '*{}' (locker) to access the value", srcName,
                                                     targetName, requiredText(*valueNode));
            if (entry != nullptr && !valueNode->range().isInvalid()) {
                m_actx.ctx().diag().fixit(entry, valueNode->range(), "*" + std::string(requiredText(*valueNode)));
            }
            return;
        }
        // Обе ссылки: запрещено смешение невладеющих view (сырые нативные + `dependent`) и умных
        // (shared/weak/unique/locker) ссылок (D8): разная идеология владения. Классификатор вида -
        // единый (isViewRefKind/isSmartRefKind, types/typekind.hpp).
        if (isViewRefKind(srt) != isViewRefKind(drt) && (isViewRefKind(srt) || isViewRefKind(drt))) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "cannot mix native and smart references: cannot assign '{}' to '{}'", srcName,
                                       dstName);
            return;
        }
        // Совпадение осей ссылки (двухосевая модель, единая классификация refAxisOf):
        // shared/weak vs unique - разные оси владения; native (сырой) и locker - отдельные оси.
        if (refAxisOf(srt) != refAxisOf(drt)) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                       "reference ownership mismatch: cannot assign '{}' to '{}' (shared/weak and unique are different ownership axes)",
                                       srcName, dstName);
            return;
        }
        // Эксклюзивное владение (unique) НЕ копируется: владелец единственный, trust::Unique -
        // move-only. Создание из значения (`unique := value`) допустимо (обработано выше);
        // перенос владения - только swap `a :=: b` / discard `a :=: _`.
        if (refAxisOf(srt) == RefAxis::Unique) {
            m_actx.ctx().diag().report(
                Severity::Error, valueNode->range(),
                "cannot copy an exclusive (unique) reference '{}' into '{}'; exclusive ownership is move-only - use swap 'a :=: b' or discard 'a :=: _'",
                srcName, dstName);
            return;
        }
        // И совпадение pointee-типов (канонические).
        const TypeId spo = reg.store().getPointeeType(sc);
        const TypeId dpo = reg.store().getPointeeType(dc);
        if (spo != INVALID_TYPE_ID && dpo != INVALID_TYPE_ID && reg.store().desugaredTypeId(spo) != reg.store().desugaredTypeId(dpo)) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "reference pointee mismatch: cannot assign '{}' to '{}'", srcName, dstName);
        }
        return;
    }
    // Семейство символа/строки — часть идентичности типа: между разными семействами одной группы
    // нет неявного преобразования (`Char`≠`Char16`, `StrChar`≠`StrChar16`, …). Смешение — ошибка типа;
    // явная конверсия — методы семейства (`toWide`/`toNarrow`, `c_str`) или формат-строка.
    const bool sameFamilyGroup = (sg == dg) && isCharStringFamilyGroup(sg);
    if (sameFamilyGroup && sc != dc) {
        m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                   "character/string family mismatch: cannot assign '{}' to '{}' (families are distinct types; use an explicit conversion)",
                                   reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
        return;
    }
    // Сверхразрядный целочисленный литерал (BigInteger-источник): валиден как BigInteger.
    // В фиксированную целую цель (`x:Int64 := <huge>`) не влезает → ошибка переполнения.
    const TypeId bi = reg.store().desugaredTypeId(reg.getType(type::BigInteger));
    if (sc == bi && valueNode->kind() == ParserToken::Kind::IntLiteral) {
        const Literal& intLit = static_cast<const Literal&>(*valueNode);
        // Влезает ли текст литерала в знаковый Int64 (единый предикат intFitsTarget, Int64-вид).
        const TypeKind int64Kind = getTypeKind(reg.store().desugaredTypeId(reg.getType(type::Int64)));
        if (!intFitsTarget(intLit.text(), int64Kind)) {
            // Цель BigInteger - ок (литерал остаётся BigInteger); фикс. целое/беззнаковое - ошибка.
            if (dg == Group::kIntegers || dg == Group::kUnsigned) {
                m_actx.ctx().diag().report(Severity::Error, valueNode->range(),
                                           "integer literal '{}' exceeds the range of Integer (Int64); use BigInteger or a Double (floating point)",
                                           intLit.text());
            }
            return;
        }
    }
    // Тензор-цель: ОБЪЯВЛЕННЫЕ языковые конверсии (единственный владелец — tensorSourceKindOf).
    // Источник-тензор — конверсия Tensor→Tensor (проверка dtype/статической формы); из строки —
    // коды символов, из словаря — структурная конверсия (реализация — фабрики провайдера
    // Tensor::fromString/fromDict, кодоген эмитит именованный вызов). Прочие источники — ошибка:
    // тихого проскока проверки для тензорной цели нет.
    if (reg.store().isTensorType(dc)) {
        // Тензорный литерал/конструкция (`[...]:Float32`, `:Tensor[2,2](...)`): форма и dtype
        // материализованы analyzeTensorInit в node.tensorType (exprType слота - сырой Array).
        const ParserToken::Kind valueKind = valueNode->kind();
        if ((valueKind == ParserToken::Kind::ArrayInit || valueKind == ParserToken::Kind::DictLiteral) &&
            static_cast<const DictLiteralNode&>(*valueNode).tensorType.getTypeId() != INVALID_TYPE_ID) {
            return;
        }
        const TensorSourceKind srcKind = tensorSourceKindOf(reg, sc);
        switch (srcKind) {
        case TensorSourceKind::Str:
        case TensorSourceKind::Dict:
        case TensorSourceKind::Range:
            // Размер источника-литерала против статической формы цели — ЕДИНОЕ правило
            // (tensor_source_check), то же, что у конструкции `:Tensor[dims](...)`: несовпадение
            // (лишние/недостающие элементы) — ошибка компиляции, а не рантайм-reshape.
            if (const auto shapeError = tensor_source::tensorSourceShapeError(valueNode, reg.store().tensorDimensions(dc))) {
                m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "{}", *shapeError);
            }
            return;
        case TensorSourceKind::Tensor:
            break; // dtype/форма источника-тензора проверяются ниже
        case TensorSourceKind::Other:
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "cannot initialize a tensor from '{}': a tensor, a string or a dict is required",
                                       reg.printer().typeNameOf(sc));
            return;
        }
        // Tensor→Tensor: элементные типы (если оба конкретны) и статические формы (если обе известны)
        // обязаны совпадать; иначе конверсия формы/dtype не выражена (нет неявного приведения).
        const TypeId autoType = reg.getType(type_generic::Auto);
        const TypeId se = reg.store().tensorElementType(sc);
        const TypeId de = reg.store().tensorElementType(dc);
        if (se != INVALID_TYPE_ID && se != autoType && de != INVALID_TYPE_ID && de != autoType &&
            reg.store().desugaredTypeId(se) != reg.store().desugaredTypeId(de)) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "cannot convert '{}' to '{}': tensor element types differ",
                                       reg.printer().typeNameOf(sc), reg.printer().typeNameOf(dc));
            return;
        }
        const auto& sourceShape = reg.store().tensorDimensions(sc);
        const auto& targetShape = reg.store().tensorDimensions(dc);
        if (!sourceShape.empty() && !targetShape.empty() && sourceShape != targetShape) {
            m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "tensor initializer shape does not match the declared shape");
        }
        return;
    }
    // Проверка только для целых групп одной категории: сужение по ширине.
    const bool sNum = (sg == Group::kIntegers || sg == Group::kUnsigned);
    const bool dNum = (dg == Group::kIntegers || dg == Group::kUnsigned);
    if (!sNum || !dNum || sg != dg) {
        return;
    }
    const uint8_t sw = typeDataOf(sKind);
    const uint8_t dw = typeDataOf(dKind);
    if (sw <= dw) {
        return; // не сужение (шире или тот же размер)
    }
    // Литерал, влезающий в целевой тип → безопасное сужение (без диагностики).
    if (valueNode->kind() == ParserToken::Kind::IntLiteral && intFitsTarget(requiredText(*valueNode), dKind)) {
        return;
    }
    // Сужение (переменная/неизвестное шире цели) → ошибка + fixit «use cast :Type(expr)».
    std::string dstName(reg.printer().typeNameOf(dc));
    std::string srcName(reg.printer().typeNameOf(sc));
    auto* entry = m_actx.ctx().diag().report(Severity::Error, valueNode->range(), "value of type '{}' cannot be narrowed to '{}' (use cast :{}(expr))", srcName,
                                             dstName, dstName);
    if (entry != nullptr && !valueNode->range().isInvalid()) {
        std::string replacement = std::format(":{}({})", dstName, requiredText(*valueNode));
        m_actx.ctx().diag().fixit(entry, valueNode->range(), replacement);
    }
}

} // namespace trust
