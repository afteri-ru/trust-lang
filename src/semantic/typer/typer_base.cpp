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
#include "semantic/typer/char_literal.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "types/group.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/type_subtype.hpp"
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
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInferTheInner, lhs->range(), requiredText(*lhs), requiredText(*lhs));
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
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignTypeTo, lhs->range(), reg.printer().typeNameOf(nwInner),
                                                    requiredText(*lhs), reg.printer().typeNameOf(curInner));
                    return;
                }
            }
            stored = makeOptionalType(m_actx.registry(), result);
        }
        if (stored == INVALID_TYPE_ID) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMaterialize, lhs->range(), requiredText(*lhs));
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
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignTypeToWhose, lhs->range(), reg.printer().typeNameOf(nc),
                                                        disp, reg.printer().typeNameOf(cc), disp);
                    } else if (widened.rejection == UnionRejection::kNominalSubtype) {
                        // Набор замкнут, но связанные типы записей невыразимы by-value: молчаливая
                        // срезка запрещена, тип не выводится.
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignTypeToWhoseType, lhs->range(),
                                                        reg.printer().typeNameOf(nc), disp, reg.printer().typeNameOf(cc), disp);
                    } else {
                        // Набор замкнут, но невыразим by-value по иной причине (член-набор/нехранимый член):
                        // тип не выводится, нужна аннотация.
                        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignTypeToWhoseType, lhs->range(),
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMake, valueNode->range(), targetName);
    }
}

bool TyperBase::coerceStringLiteralToChar(const AstNodeBase* valueNode, TypeId sourceType, TypeId targetType) {
    if (valueNode == nullptr || sourceType == INVALID_TYPE_ID || targetType == INVALID_TYPE_ID) {
        return false;
    }
    const TypeReadModel& reg = m_actx.registry();
    const TypeId sc = reg.store().desugaredTypeId(sourceType);
    const TypeId dc = reg.store().desugaredTypeId(targetType);
    const Group sg = typeGroupOf(getTypeKind(sc));
    const Group dg = typeGroupOf(getTypeKind(dc));
    // Цель — только символьное ЗНАЧЕНИЕ (не view/указатель): у view-цели (`ptr<Char>`/`Char&`)
    // строковый литерал проходит обычным путём (C-строка).
    if (dg != Group::kChars || sg != Group::kStrings || typeRefOf(getTypeKind(dc)) != RefType::kValue) {
        return false;
    }
    if (is_string_literal_kind(valueNode->kind())) {
        const auto& lit = static_cast<const Literal&>(*valueNode);
        const std::optional<StringLiteralChar> cls = classifyStringLiteral(lit, reg, m_actx.ctx().target());
        if (cls.has_value()) {
            if (reg.store().stringFamilyCodeOf(cls->element) != reg.store().stringFamilyCodeOf(dc)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, valueNode->range(), reg.printer().typeNameOf(sc),
                                                reg.printer().typeNameOf(dc));
            } else if (cls->count != 1) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharLiteral, valueNode->range(), cls->count, reg.printer().typeNameOf(dc));
            } else {
                // Кодоген печатает литерал символьным C++-литералом (единственный владелец решения).
                const_cast<Literal&>(lit).convertedCharType = dc;
            }
        }
        return true; // строковый литерал в символьную цель обработан здесь (без прочих веток)
    }
    // Не-литеральный строковый источник в символьную цель без явного преобразования — ошибка типа.
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, valueNode->range(), reg.printer().typeNameOf(sc),
                                    reg.printer().typeNameOf(dc));
    return true;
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticClosure, valueNode->range());
        return;
    }
    // Функциональная цель: совместимость сигнатур — единое правило
    // `functionValueTypesCompatible` (types/call). Не-вызываемое значение в функцию — явная
    // ошибка анализатора, а не отказ C++-компилятора.
    if (reg.store().getTypeDataAs<FunctionTypeData>(dc) != nullptr) {
        if (reg.store().getTypeDataAs<FunctionTypeData>(sc) == nullptr) {
            if (reg.store().isClosureType(sc)) {
                if (!functionValueTypesCompatible(reg, sourceType, targetType)) {
                    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticClosureType, valueNode->range(), reg.printer().typeNameOf(dc));
                }
                return;
            }
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssign, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
            return;
        }
        if (!functionValueTypesCompatible(reg, sourceType, targetType)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticFunctionalSignature, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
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
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOptional, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
            return;
        }
        if (dstOptional->args.size() == 1) {
            if (!optionalInnerCompatible(reg, dstOptional->args[0], sourceType)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTypeIs, valueNode->range(), reg.printer().typeNameOf(sc),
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
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCopyOptional, valueNode->range(), reg.printer().typeNameOf(sc),
                                        reg.printer().typeNameOf(dc));
        return;
    }
    const TypeKind sKind = getTypeKind(sc);
    const TypeKind dKind = getTypeKind(dc);
    const Group sg = typeGroupOf(sKind);
    const Group dg = typeGroupOf(dKind);
    // Строковый литерал с ровно одним элементом коэрцируется в элемент-`Char` СВОЕЙ семьи в позиции
    // присваивания/записи (единый владелец правила — `coerceStringLiteralToChar`).
    if (coerceStringLiteralToChar(valueNode, sourceType, targetType)) {
        return;
    }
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
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInitializeWeak, valueNode->range(), srcName);
            }
            return; // shared/unique из значения - валидно (владеющая обёртка), числовое сужение неприменимо
        }
        if (sRef && !dRef) {
            auto* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCopy, valueNode->range(), srcName, targetName,
                                                          requiredText(*valueNode));
            if (entry != nullptr && !valueNode->range().isInvalid()) {
                m_actx.ctx().diag().fixit(entry, valueNode->range(), "*" + std::string(requiredText(*valueNode)));
            }
            return;
        }
        // Обе ссылки: запрещено смешение невладеющих view (сырые нативные + `dependent`) и умных
        // (shared/weak/unique/locker) ссылок (D8): разная идеология владения. Классификатор вида -
        // единый (isViewRefKind/isSmartRefKind, types/typekind.hpp).
        if (isViewRefKind(srt) != isViewRefKind(drt) && (isViewRefKind(srt) || isViewRefKind(drt))) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotMixNative, valueNode->range(), srcName, dstName);
            return;
        }
        // Совпадение осей ссылки (двухосевая модель, единая классификация refAxisOf):
        // shared/weak vs unique - разные оси владения; native (сырой) и locker - отдельные оси.
        if (refAxisOf(srt) != refAxisOf(drt)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferenceOwnership, valueNode->range(), srcName, dstName);
            return;
        }
        // Прямое weak -> shared (без разыменования) запрещено: это скрытый upgrade, который может
        // отказать на истёкшей ссылке. Явная форма — разыменование `*w` (снять уровень наблюдателя).
        if (srt == RefType::kWeak && drt == RefType::kShared) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticWeakToShared, valueNode->range(), srcName, dstName);
            return;
        }
        // Эксклюзивное владение (unique) НЕ копируется: владелец единственный, trust::Unique -
        // move-only. Создание из значения (`unique := value`) допустимо (обработано выше);
        // перенос владения - только swap `a :=: b` / discard `a :=: _`.
        if (refAxisOf(srt) == RefAxis::Unique) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotCopyAn, valueNode->range(), srcName, dstName);
            return;
        }
        // И совпадение pointee-типов (канонические); КОВАРИАНТНОСТЬ (shared<D>→shared<B>,
        // ptr<D>→ptr<B> при D <: B) разрешена единым владельцем правила (R1/R2) — control block
        // сохраняется, динамический тип объекта не срезается (upcast указателя).
        const TypeId spo = reg.store().getPointeeType(sc);
        const TypeId dpo = reg.store().getPointeeType(dc);
        if (spo != INVALID_TYPE_ID && dpo != INVALID_TYPE_ID && reg.store().desugaredTypeId(spo) != reg.store().desugaredTypeId(dpo) &&
            !isCovariantRefConversion(reg, sc, dc)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferencePointee, valueNode->range(), srcName, dstName);
        }
        return;
    }
    // Нативные шаблоны (контейнеры, курсоры, пары): копирование требует ТОЧНОЙ идентичности
    // (шаблон + аргументы). Иначе разные типы одной группы молча присваивались бы
    // (`std::vector = std::list`, `IterForward = IterReverseBidirectional`), а C++-код расходился бы
    // с языковой моделью. Ссылочные цели обработаны блоком выше; здесь — value-копии.
    if (reg.store().isNativeTemplateType(sc) && reg.store().isNativeTemplateType(dc) && sc != dc) {
        // ИСКЛЮЧЕНИЕ (R57-контекст views): невладеющий срез `SeqView<Elem>` присваивается владеющему
        // последовательному контейнеру (`Vector<Elem>`/`Array<Elem,N>`) с ТЕМ ЖЕ элементом — копирование
        // (Rust/Go-семантика среза). Это не «смешение шаблонов», а материализация view в контейнер.
        const std::optional<TypeId> seqView = reg.findType(type::TSeqView);
        const auto& srcArgs = reg.store().nativeTemplateArgs(sc);
        const bool srcIsSeqView = seqView.has_value() && reg.store().nativeTemplateOwner(sc) == reg.store().desugaredTypeId(*seqView);
        const bool viewToContainer = srcIsSeqView && reg.store().isArrayType(dc) && srcArgs.size() == 1 && reg.store().arrayElementType(dc) == srcArgs.front();
        // Цель — ОБОБЩЁННЫЙ builtin-маркер контейнера (`:Array`/`:Vector` без аргументов, R57): он
        // авто-специализируется по источнику (var_typer фиксирует inferredType), поэтому «смешение
        // шаблонов» здесь не диагностируется.
        const bool dstGeneralizedMarker = reg.store().isBuiltinType(reg.store().desugaredTypeId(dc)) && reg.store().nativeTemplateArgs(dc).empty();
        if (!viewToContainer && !dstGeneralizedMarker) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignNative, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
            return;
        }
    }
    // Семейство символа/строки — часть идентичности типа: между разными семействами одной группы
    // нет неявного преобразования (`Char`≠`Char16`, `StrChar`≠`StrChar16`, …). Смешение — ошибка типа;
    // явная конверсия — методы семейства (`toWide`/`toNarrow`, `c_str`) или формат-строка.
    const bool sameFamilyGroup = (sg == dg) && isCharStringFamilyGroup(sg);
    if (sameFamilyGroup && sc != dc) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCharacterString, valueNode->range(), reg.printer().typeNameOf(sc),
                                        reg.printer().typeNameOf(dc));
        return;
    }
    // Сверхразрядный целочисленный литерал (BigInteger-источник): валиден как BigInteger.
    // В ФИКСИРОВАННУЮ цель: если значение влезает в её диапазон (напр. UINT64_MAX в UInt64) —
    // литерал принимает ТИП ЦЕЛИ (кодоген печатает сырое десятичное значение, без BigInteger);
    // иначе (напр. в знаковый Int64) — ошибка переполнения.
    const TypeId bi = reg.store().desugaredTypeId(reg.getType(type::BigInteger));
    if (sc == bi && valueNode->kind() == ParserToken::Kind::IntLiteral) {
        const Literal& intLit = static_cast<const Literal&>(*valueNode);
        if (dg == Group::kIntegers || dg == Group::kUnsigned) {
            const TypeKind targetKind = getTypeKind(dc);
            if (intFitsTarget(intLit.text(), targetKind)) {
                const_cast<Literal&>(intLit).typeState = QualType::fromTypeId(targetType);
            } else {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticIntegerLiteralExceeds, valueNode->range(), intLit.text());
            }
        }
        return;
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
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError10, valueNode->range(), *shapeError);
            }
            return;
        case TensorSourceKind::Tensor:
            break; // dtype/форма источника-тензора проверяются ниже
        case TensorSourceKind::Other:
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInitialize, valueNode->range(), reg.printer().typeNameOf(sc));
            return;
        }
        // Tensor→Tensor: элементные типы (если оба конкретны) и статические формы (если обе известны)
        // обязаны совпадать; иначе конверсия формы/dtype не выражена (нет неявного приведения).
        const TypeId autoType = reg.getType(type_generic::Auto);
        const TypeId se = reg.store().tensorElementType(sc);
        const TypeId de = reg.store().tensorElementType(dc);
        if (se != INVALID_TYPE_ID && se != autoType && de != INVALID_TYPE_ID && de != autoType &&
            reg.store().desugaredTypeId(se) != reg.store().desugaredTypeId(de)) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotConvert, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
            return;
        }
        const auto& sourceShape = reg.store().tensorDimensions(sc);
        const auto& targetShape = reg.store().tensorDimensions(dc);
        if (!sourceShape.empty() && !targetShape.empty() && sourceShape != targetShape) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTensorInitializerShape, valueNode->range());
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
    auto* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticValue, valueNode->range(), srcName, dstName, dstName);
    if (entry != nullptr && !valueNode->range().isInvalid()) {
        std::string replacement = std::format(":{}({})", dstName, requiredText(*valueNode));
        m_actx.ctx().diag().fixit(entry, valueNode->range(), replacement);
    }
}

} // namespace trust
