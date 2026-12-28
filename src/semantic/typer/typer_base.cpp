// Общая база типизаторов выражений: сервисы драйвера и проверки присваивания.
#include "types/type_read.hpp"
#include "types/call.hpp"
#include "semantic/typer/literal_annotation.hpp"
#include "semantic/typer/typer_base.hpp"
#include "semantic/typer/optional_compatible.hpp"
#include "semantic/typer/tensor_source_check.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/core/namespace_scope.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/type_inference.hpp"
#include "semantic/typer/char_literal.hpp"
#include "symbols/symbol_table.hpp"
#include "ast/token.hpp"
#include "ast/binary_op.hpp"
#include "ast/kind_dispatch.hpp"
#include "diag/diag.hpp"
#include "types/group.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/type_subtype.hpp"
#include "types/type/ref_conversion.hpp"
#include "types/type/numeric_conversion.hpp"
#include "semantic/typer/ref_op_diag.hpp"
#include "types/union_closure.hpp"
#include "types/names.hpp"
#include "types/typekind.hpp"
#include "types/intrinsics.hpp"
#include "types/tensor_source.hpp"
#include "sourcemap/writer.hpp"
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace trust {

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
                // copy/dtor наблюдаемы, [safety.observability]). Иначе тип переменной не выводится — нужна аннотация.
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
    // Отложенная материализация ([target.executability]): все ранее типизированные записи цели получают ФИНАЛЬНЫЙ
    // тип. Без этого кодоген видел бы у ранних присваиваний до-widening тип и не выбирал
    // альтернативу variant (артефакт не собирался).
    if (const auto sites = m_inferredWriteSites.find(s->decl); sites != m_inferredWriteSites.end()) {
        for (Binary* site : sites->second) {
            site->lhsType = QualType::fromTypeId(stored);
        }
    }
    // Поле record — ТОТ ЖЕ путь, что переменная ([fact.owner]): финальный тип материализуется во
    // ВЛАДЕЛЬЦА-форму. Если цель — поле текущего тела типа, обновляем запись формы по `DeclId`
    // ([fact.no-ordinal-coupling]); для локальной переменной формы нет — вызов вернёт false (не ошибка).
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

bool TyperBase::rejectStatementInValuePosition(const AstNodeBase* valueNode) {
    if (valueNode == nullptr || kindCategory(valueNode->kind()) != KindCategory::StmtOnly) {
        return false;
    }
    m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticStatementInValuePosition, valueNode->range());
    return true;
}

void TyperBase::checkConstViewAssignment(const AstNodeBase* valueNode, QualType sourceState, QualType targetState, std::string_view targetName) {
    if (valueNode == nullptr || !sourceState.isValid() || !targetState.isValid()) {
        return;
    }
    // Правило — только для ссылок: константную цель (`&^`/`const T*`/`const Shared<T>`) нельзя
    // присвоить неконстантной ссылке. Обратное (const-цель из неконстантного источника) — разрешено.
    if (!typeRefOf(sourceState.getTypeId()).has_value() || !typeRefOf(targetState.getTypeId()).has_value()) {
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
    if (dg != Group::kChars || sg != Group::kStrings || typeRefOf(getTypeKind(dc)).has_value()) {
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

std::optional<std::string> TyperBase::fixitTextOf(const AstNodeBase* node) const {
    if (node == nullptr) {
        return std::nullopt;
    }
    // Узел с интернированным текстом (Ident/литерал) — берём его (нормализованная форма,
    // напр. сигил `$x`); вычисляемые узлы — из исходного диапазона.
    if (const HasText* ownText = node->as_text(); ownText != nullptr && !ownText->text().empty()) {
        return std::string(ownText->text());
    }
    const MapperRange r = node->range();
    if (r.isInvalid()) {
        return std::nullopt;
    }
    const SourceMapWriter& src = m_actx.ctx().source();
    if (!src.isValid(r)) {
        return std::nullopt;
    }
    const std::string_view text = src.textOf(r);
    if (text.empty()) {
        return std::nullopt;
    }
    return std::string(text);
}

void TyperBase::reportWeakFromShared(const AstNodeBase* valueNode, std::string_view sourceTypeName) {
    if (valueNode == nullptr) {
        return;
    }
    auto* entry = m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(RefOpDiagnostic::kWeakFromShared), valueNode->range(), sourceTypeName);
    if (entry != nullptr && !valueNode->range().isInvalid() && valueNode->kind() == ParserToken::Kind::Ident) {
        std::string bare(requiredText(*valueNode));
        if (!bare.empty() && bare.front() == '$') {
            bare.erase(0, 1);
        }
        m_actx.ctx().diag().fixit(entry, valueNode->range(), "&?" + bare);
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
    // `x :=: _` (move-discard) переносит владение: инициализация/присваивание unique из него
    // допустимы (единственный способ передать move-only значение без swap).
    const bool moveDiscardExpr = valueNode->is<Binary>() && isSwapOp(valueNode->as<Binary>()->m_op) && valueNode->as<Binary>()->m_right &&
                                 valueNode->as<Binary>()->m_right->kind() == ParserToken::Kind::Ident && requiredText(*valueNode->as<Binary>()->m_right) == "_";
    if (moveDiscardExpr && refAxisOf(sc) == RefAxis::Unique && refAxisOf(dc) == RefAxis::Unique) {
        return;
    }
    // Явная смена вида владения (`to_unique(s)`/`to_shared(u)`): результат — rvalue-владение,
    // источник уже опустошён (move-out) — инициализация/присваивание unique из него есть перенос.
    const bool ownershipMoveExpr = valueNode->kind() == ParserToken::Kind::CallExpr && valueNode->as<CallExpr>()->m_callee != nullptr &&
                                   valueNode->as<CallExpr>()->m_callee->kind() == ParserToken::Kind::Ident;
    if (ownershipMoveExpr && refAxisOf(sc) == RefAxis::Unique && refAxisOf(dc) == RefAxis::Unique) {
        const auto* calleeIdent = valueNode->as<CallExpr>()->m_callee->as<IdentName>();
        const auto descriptor = calleeIdent != nullptr ? builtinCallableOfDecl(calleeIdent->resolvedBuiltin) : std::nullopt;
        if (descriptor.has_value() && descriptor->intrinsic().has_value() &&
            (*descriptor->intrinsic() == IntrinsicId::kToUnique || *descriptor->intrinsic() == IntrinsicId::kToShared)) {
            return;
        }
    }
    // `self` (текущий объект) → владеющая `shared`-ссылка: неявная конверсия значения создала бы
    // независимую копию и потеряла идентичность объекта; алиас control block без
    // `enable_shared_from_this` невозможен.
    const std::optional<RefType> selfTargetRef = typeRefOf(getTypeKind(dc));
    if (valueNode->kind() == ParserToken::Kind::SelfExpr && selfTargetRef.has_value() && refOwnershipOf(*selfTargetRef) == RefOwnership::kShared) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticSelfToShared, valueNode->range(), reg.printer().typeNameOf(dc));
        return;
    }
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
    // Контракт value-vs-reference ([reference.operation-contract]): единственное правило конверсии в позиции — таблица
    // `RefType × операция` + владелец подтипа/ковариантности (`types/type/ref_conversion.hpp`).
    // Позиции (аргумент/init/assign/return/поле/элемент) не переписывают правила заново.
    const std::optional<RefType> srt = typeRefOf(sKind);
    const std::optional<RefType> drt = typeRefOf(dKind);
    if (srt.has_value() || drt.has_value()) {
        std::string srcName(reg.printer().typeNameOf(sc));
        std::string dstName(reg.printer().typeNameOf(dc));
        const RefOperationRule conv = refConversionRule(reg, sc, dc);
        if (conv.allowed) {
            if (hasPointeeConstDrop(reg, sc, dc)) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticReferencePointee, valueNode->range(), srcName, dstName);
            }
            return;
        }
        switch (conv.diagnostic) {
        case RefOpDiagnostic::kWeakFromValue:
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(conv.diagnostic), valueNode->range(), srcName);
            break;
        case RefOpDiagnostic::kWeakFromShared: {
            reportWeakFromShared(valueNode, srcName);
            break;
        }
        case RefOpDiagnostic::kCopyRefToValue: {
            const std::optional<std::string> text = fixitTextOf(valueNode);
            auto* entry =
                m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(conv.diagnostic), valueNode->range(), srcName, targetName, text.value_or(""));
            if (entry != nullptr && text.has_value()) {
                m_actx.ctx().diag().fixit(entry, valueNode->range(), "*" + *text);
            }
            break;
        }
        case RefOpDiagnostic::kMixNativeSmart:
        case RefOpDiagnostic::kOwnershipMismatch:
        case RefOpDiagnostic::kLockMismatch:
        case RefOpDiagnostic::kWeakToShared:
        case RefOpDiagnostic::kCopyUnique:
        case RefOpDiagnostic::kPointeeMismatch:
            m_actx.ctx().diag().reportError(trust::semantic::errorIdOf(conv.diagnostic), valueNode->range(), srcName, dstName);
            break;
        default:
            FAULT("unexpected ref conversion diagnostic {}", static_cast<int>(conv.diagnostic));
        }
        return;
    }
    // Нативные шаблоны (контейнеры, курсоры, пары): копирование требует ТОЧНОЙ идентичности
    // (шаблон + аргументы). Иначе разные типы одной группы молча присваивались бы
    // (`std::vector = std::list`, `Iterator<Int32,0,0> = Iterator<Int32,1,1>`), а C++-код расходился бы
    // с языковой моделью. Ссылочные цели обработаны блоком выше; здесь — value-копии.
    if (reg.store().isNativeTemplateType(sc) && reg.store().isNativeTemplateType(dc) && sc != dc) {
        // ИСКЛЮЧЕНИЕ ([naming.generic-vs-concrete]-контекст views): невладеющий срез `std::span<Elem>` присваивается владеющему
        // последовательному контейнеру (`Vector<Elem>`/`Array<Elem,N>`) с ТЕМ ЖЕ элементом — копирование
        // (Rust/Go-семантика среза). Это не «смешение шаблонов», а материализация view в контейнер.
        const std::optional<TypeId> seqView = reg.findType(type::Span);
        const auto& srcArgs = reg.store().nativeTemplateArgs(sc);
        const auto& dstArgs = reg.store().nativeTemplateArgs(dc);
        const bool srcIsSpan = seqView.has_value() && reg.store().nativeTemplateOwner(sc) == reg.store().desugaredTypeId(*seqView);
        const bool dstIsSpan = seqView.has_value() && reg.store().nativeTemplateOwner(dc) == reg.store().desugaredTypeId(*seqView);
        // Элемент view-источника может быть `const T` (`std::span<const T>`): материализация
        // во владеющий контейнер даёт `T` (C++ `std::vector<T>(span<const T>)`).
        const TypeId srcElem = srcArgs.size() == 1 && isLowConstValueType(srcArgs.front()) ? withoutLowConst(srcArgs.front())
                                                                                           : (srcArgs.empty() ? INVALID_TYPE_ID : srcArgs.front());
        // Материализация — только в `std::vector` (единственный std-контейнер с C++-конструктором
        // от диапазона итераторов; `std::array` диапазонного конструктора не имеет).
        const bool viewToContainer = srcIsSpan && reg.store().isVectorType(dc) && srcArgs.size() == 1 && reg.store().arrayElementType(dc) == srcElem;
        // C++-конверсия `std::span<T>` → `std::span<const T>` (добавление const элементу — разрешено;
        // снятие const запрещено: `span<const T>` → `span<T>` в это правило не попадает).
        const bool spanConstAdd = srcIsSpan && dstIsSpan && srcArgs.size() == 1 && dstArgs.size() == 1 && !isLowConstValueType(srcArgs.front()) &&
                                  isLowConstValueType(dstArgs.front()) && withoutLowConst(dstArgs.front()) == srcArgs.front();
        // Цель — ОБОБЩЁННЫЙ builtin-маркер контейнера (`:Array`/`:Vector` без аргументов, [naming.generic-vs-concrete]): он
        // авто-специализируется по источнику (var_typer фиксирует inferredType), поэтому «смешение
        // шаблонов» здесь не диагностируется.
        const bool dstGeneralizedMarker = reg.store().isBuiltinType(reg.store().desugaredTypeId(dc)) && reg.store().nativeTemplateArgs(dc).empty();
        // Строковый литерал → static_view (капабилити `isStaticViewType`, напр. `std::string_view`):
        // представление строится из (ptr, size) литерала (кодоген `transpiler.cpp`), проверка целевого вида — capability.
        const bool literalToStaticView = valueNode->kind() == ParserToken::Kind::StrChar && reg.store().isStaticViewType(reg.store().desugaredTypeId(dc));
        if (!viewToContainer && !spanConstAdd && !dstGeneralizedMarker && !literalToStaticView) {
            m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotAssignNative, valueNode->range(), reg.printer().typeNameOf(sc),
                                            reg.printer().typeNameOf(dc));
            return;
        }
    }
    // Семейство символа/строки — часть идентичности типа: между разными семействами одной группы
    // нет неявного преобразования (`Char`≠`Char16`, `std::string`≠`std::u16string`, …). Смешение — ошибка типа;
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
    // Сужение целых одной группы (ширина меньше) либо потеря точности/диапазона вещественных
    // конверсий (`Float* → Int*`, `Float64 → Float32`) — ошибка + fixit «use cast :Type(expr)».
    // Правило потерь — единый владелец `isLossyNumericConversion` (types/type/numeric_conversion.hpp).
    const bool sInt = (sg == Group::kIntegers || sg == Group::kUnsigned);
    const bool dInt = (dg == Group::kIntegers || dg == Group::kUnsigned);
    const bool intGroupNarrowing = sInt && dInt && sg == dg && typeDataOf(sKind) > typeDataOf(dKind);
    const bool lossyNumeric = isLossyNumericConversion(reg, sc, dc);
    if (!intGroupNarrowing && !lossyNumeric) {
        return;
    }
    // Литерал, влезающий в целевой тип → безопасное сужение (без диагностики).
    if (valueNode->kind() == ParserToken::Kind::IntLiteral && intFitsTarget(requiredText(*valueNode), dKind)) {
        return;
    }
    // Вещественный литерал — константа, принимающая тип целевой вещественной группы
    // (как целочисленный литерал выше); сужение переменной `Float64 → Float32` остаётся ошибкой.
    if (valueNode->kind() == ParserToken::Kind::FloatLiteral && isFloatingGroup(dg)) {
        return;
    }
    // Сужение (переменная/неизвестное шире цели) → ошибка + fixit «use cast :Type(expr)».
    std::string dstName(reg.printer().typeNameOf(dc));
    std::string srcName(reg.printer().typeNameOf(sc));
    auto* entry = m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticValue, valueNode->range(), srcName, dstName, dstName);
    if (entry != nullptr && fixitCanWrapExpression(valueNode)) {
        if (const std::optional<std::string> text = fixitTextOf(valueNode); text.has_value()) {
            m_actx.ctx().diag().fixit(entry, valueNode->range(), std::format(":{}({})", dstName, *text));
        }
    }
}

} // namespace trust
