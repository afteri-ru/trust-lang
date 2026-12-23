#include "semantic/diag.hpp"

// Проверка комбинаций наборов допустимых типов: см. include/semantic/typer/type_set.hpp.
#include "types/type_read.hpp"
#include "semantic/typer/type_set.hpp"

#include "ast/ast_nodes.hpp"
#include "ast/token_type.hpp"
#include "diag/diag.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/core/type_resolver.hpp"
#include "types/group.hpp"
#include "types/type_subtype.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/typekind.hpp"

namespace trust::semantic {

bool isTypeSetSubtype(const TypeReadModel& reg, TypeId sub, TypeId root) {
    // Единый владелец отношения подтипа — types (`types/type_subtype.hpp`): проверка наборов и
    // проверка границы `T:Bound` обязаны использовать ОДНО правило ([fact.owner]).
    return isSubtypeOf(reg, sub, root);
}

std::vector<TypeSetMemberSpec> parseTypeSetMembers(const Sequence& node, const TypeResolution& types) {
    std::vector<TypeSetMemberSpec> members;
    members.reserve(node.m_body.size());
    for (const auto& mem : node.m_body) {
        if (!mem || !mem->is<TypeSetMember>()) {
            continue;
        }
        const auto& arg = static_cast<const TypeSetMember&>(*mem);
        TypeSetMemberSpec parsed;
        const std::string_view sign = arg.text();
        parsed.isMinus = (sign == "-");
        // Отношение головного члена задаёт СВЯЗКА: `:`/`~` — номинальное, `~~` — структурное по ПОЛЯМ,
        // `<~`/`<~~` — структурное по МЕТОДАМ (интерфейс, нестрогое/строгое).
        // `~~~` (строгая полевая) в наборе/границе недопустим — диагностирует валидатор.
        if (sign == "~~") {
            parsed.relation = BoundRelation::kFields;
        } else if (sign == "<~") {
            parsed.relation = BoundRelation::kIfaceLoose;
        } else if (sign == "<~~") {
            parsed.relation = BoundRelation::kIfaceStrict;
        } else {
            parsed.relation = BoundRelation::kNominal;
        }
        parsed.member = &arg;
        parsed.typeNode = arg.m_type.get();
        if (parsed.typeNode != nullptr && parsed.typeNode->kind() != ParserToken::Kind::DictLiteral) {
            // Член — тип (в т.ч. составной/шаблонный): резолвим его identity единым `resolveTypeRef`
            // (DictLiteral — не тип, а структурная ветка-требование, разрешается отдельно).
            const std::optional<TypeId> resolved = types.resolveTypeRef(*parsed.typeNode);
            if (resolved.has_value() && *resolved != INVALID_TYPE_ID) {
                // Член — канонический identity-тип: без qualifier-байта (ключа интернирования).
                parsed.type = types.registry().read().store().desugaredTypeId(getUnqualifiedType(*resolved));
            }
        }
        members.push_back(parsed);
    }
    return members;
}

std::optional<std::vector<MemberRequirementTag>> requirementMembersOfPattern(const TypeResolution& types, DiagnosticEngine* diag,
                                                                             const DictLiteralNode& pattern) {
    TypeSystem& reg = types.registry();
    std::vector<MemberRequirementTag> members;
    bool ok = true;
    for (const auto& element : pattern.m_body) {
        if (!element) {
            continue;
        }
        std::string_view name;
        const AstNodeBase* typeNode = nullptr;
        if (element->is<ElementMember>()) {
            const auto& arg = static_cast<const ElementMember&>(*element);
            name = requiredText(arg);
            typeNode = arg.m_type.get();
            // Имя может лежать в значении (`name:Type` парсится как ElementMember{type, value: Ident name}).
            if (name.empty() && arg.m_value && arg.m_value->kind() == ParserToken::Kind::Ident) {
                name = requiredText(*arg.m_value);
            }
        } else if (element->kind() == ParserToken::Kind::Ident) {
            name = requiredText(*element);
        } else if (element->kind() == ParserToken::Kind::AssignOp) {
            // `name=…`: значение по документации не проверяется (значимо только имя поля).
            const auto& assign = static_cast<const Binary&>(*element);
            if (assign.m_left && assign.m_left->kind() == ParserToken::Kind::Ident) {
                name = requiredText(*assign.m_left);
            }
        }
        if (name.empty()) {
            if (diag != nullptr) {
                diag->reportError(trust::semantic::ErrorId::SemanticUnsupportedElement, element->range());
            }
            ok = false;
            continue;
        }
        TypeId memberType = INVALID_TYPE_ID;
        if (typeNode != nullptr) {
            const std::optional<TypeId> resolved = types.resolveTypeRef(*typeNode);
            if (!resolved.has_value()) {
                return std::nullopt; // причину уже выдал resolveTypeRef
            }
            memberType = getUnqualifiedType(reg.read().store().desugaredTypeId(*resolved));
        }
        members.push_back(MemberRequirementTag{MemberRequirementKind::kField, std::string{name}, memberType});
    }
    if (!ok) {
        return std::nullopt;
    }
    if (members.empty()) {
        // Пустой образец `(,)` — «нет требований»: валиден (проверка тривиально истинна).
        return members;
    }
    return members;
}

std::optional<TypeId> requirementTypeOfPattern(const TypeResolution& types, DiagnosticEngine* diag, DictLiteralNode& pattern) {
    std::optional<std::vector<MemberRequirementTag>> members = requirementMembersOfPattern(types, diag, pattern);
    if (!members.has_value()) {
        return std::nullopt; // диагностику уже выдал построитель
    }
    if (members->empty()) {
        // Пустой образец-граница вакуумен: доступ к членам не гарантирован.
        if (diag != nullptr) {
            diag->reportError(trust::semantic::ErrorId::SemanticStructural, pattern.range());
        }
        return std::nullopt;
    }
    const TypeId requirement = types.registry().interner().getOrCreateRequirementType(std::move(*members));
    // Решённый TypeId — на узле образца: кодоген строит C++-constraint без повторного интернирования.
    pattern.requirementType = requirement;
    return requirement;
}

namespace {
/// Проверка ГРУППЫ-КОНЪЮНКЦИИ `op (X, Y, …)` (AND): члены — КОНЪЮНКТЫ одной ветки (кандидат обязан
/// удовлетворить ВСЕ). ЕДИНЫЙ предпросмотр образца ([fact.owner]) — через `memberRequirementsOfPattern`.
/// Одноэлементная группа нормализуется к обычной одиночной ветке (нет conjuncts) — единая identity.
std::optional<TypeSetModel> validateConjunctGroup(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag,
                                                  const std::vector<TypeSetMemberSpec>& members, bool allowStructural) {
    TypeSetModel model;
    if (members.empty()) {
        diag.reportError(trust::semantic::ErrorId::SemanticTypeSetMember, members.empty() ? MapperRange{} : members.front().member->range());
        return std::nullopt;
    }
    TypeSetBranch branch;
    bool ok = true;
    for (std::size_t i = 0; i < members.size(); ++i) {
        const TypeSetMemberSpec& member = members[i];
        const MapperRange memRange = member.member != nullptr ? member.member->range() : MapperRange{};
        const std::string_view sign = member.member ? std::string_view(requiredText(*member.member)) : std::string_view{};
        // В группе связка ОДНА (ставит родительская продукция): `+`/`-`/`~~~` недопустимы.
        if (member.isMinus || sign == "+" || sign == "-") {
            diag.reportError(trust::semantic::ErrorId::SemanticInvalid, memRange, sign);
            ok = false;
            continue;
        }
        if (sign == "~~~") {
            diag.reportError(trust::semantic::ErrorId::SemanticStrict, memRange);
            ok = false;
            continue;
        }
        if (isStructuralRelation(member.relation) && !allowStructural) {
            diag.reportError(trust::semantic::ErrorId::SemanticStructuralBranch, memRange);
            ok = false;
            continue;
        }
        TypeId pattern = INVALID_TYPE_ID;
        if (member.typeNode != nullptr && member.typeNode->kind() == ParserToken::Kind::DictLiteral) {
            const std::optional<TypeId> requirement = requirementTypeOfPattern(types, &diag, static_cast<DictLiteralNode&>(*member.typeNode));
            if (!requirement.has_value()) {
                ok = false;
                continue;
            }
            pattern = *requirement;
        } else if (member.typeNode != nullptr && member.type != INVALID_TYPE_ID) {
            const std::string_view name = requiredText(*member.typeNode);
            const MapperRange typeRange = member.typeNode->range();
            const TypeId canonical = reg.read().store().desugaredTypeId(member.type);
            const bool systemInterface = isSystemInterfaceType(canonical, reg.read());
            if (isStructuralRelation(member.relation) && !systemInterface && !reg.read().store().isRecordType(canonical)) {
                diag.reportError(trust::semantic::ErrorId::SemanticStructuralBoundPatternMust, typeRange, name);
                ok = false;
                continue;
            }
            if (isStructuralRelation(member.relation) && !systemInterface && memberRequirementsOfPattern(reg.read(), canonical, member.relation).empty()) {
                diag.reportError(member.relation == BoundRelation::kFields ? trust::semantic::ErrorId::SemanticStructuralBound
                                                                           : trust::semantic::ErrorId::SemanticStructuralBoundPattern,
                                 typeRange, name);
                ok = false;
                continue;
            }
            pattern = member.type;
        } else {
            diag.reportError(trust::semantic::ErrorId::SemanticTypeSetMember, memRange);
            ok = false;
            continue;
        }
        if (i == 0) {
            branch.root = pattern;
            branch.relation = member.relation;
        } else {
            branch.conjuncts.push_back(pattern);
        }
    }
    if (!ok || branch.root == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    model.branches.push_back(std::move(branch));
    return model;
}
} // namespace

std::optional<TypeSetModel> validateTypeSet(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag, const Sequence& node, bool allowStructural) {
    const std::vector<TypeSetMemberSpec> members = parseTypeSetMembers(node, types);
    // ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)` — отдельная семантика (члены = КОНЪЮНКТЫ одной ветки).
    if (node.isConjunctGroup) {
        return validateConjunctGroup(types, reg, diag, members, allowStructural);
    }
    TypeSetModel model;
    bool ok = true;
    bool first = true;
    for (const TypeSetMemberSpec& member : members) {
        if (first && member.isMinus) {
            diag.reportError(trust::semantic::ErrorId::SemanticTypeSetCannot, member.member->range());
            ok = false;
            break;
        }
        first = false;
        const std::string_view sign = member.member ? std::string_view(requiredText(*member.member)) : std::string_view{};
        if (sign == "~~~") {
            // Строгое тождество — предикат ВЫРАЖЕНИЙ; как граница/член набора оно вырождает параметр.
            diag.reportError(trust::semantic::ErrorId::SemanticStrict, member.member->range());
            ok = false;
            continue;
        }
        // Связка задаёт ПРЕДМЕТ ветки. Всё, что не входит в модель (например `==`/`===`/`!=`/`!==`/`<=`
        // приходят тем же токеном OP_COMPARE), отвергается явно, а не маппится молча в номинал.
        if (sign != "+" && sign != "-" && sign != ":" && sign != "~" && sign != "~~" && sign != "<~" && sign != "<~~") {
            diag.reportError(trust::semantic::ErrorId::SemanticInvalid, member.member->range(), sign);
            ok = false;
            continue;
        }
        if (isStructuralRelation(member.relation) && !allowStructural) {
            diag.reportError(trust::semantic::ErrorId::SemanticStructuralBranch, member.member->range());
            ok = false;
            continue;
        }
        if (member.typeNode != nullptr && member.typeNode->kind() == ParserToken::Kind::DictLiteral) {
            const std::optional<TypeId> requirement = requirementTypeOfPattern(types, &diag, static_cast<DictLiteralNode&>(*member.typeNode));
            if (!requirement.has_value()) {
                ok = false;
                continue;
            }
            model.branches.push_back(TypeSetBranch{*requirement, {}, BoundRelation::kFields});
            continue;
        }
        if (member.typeNode == nullptr) {
            // Член без типа (`ElementMember` без аннотации) — набор невалиден (диагностика вместо null-deref).
            diag.reportError(trust::semantic::ErrorId::SemanticTypeSetMember, member.member->range());
            ok = false;
            continue;
        }
        if (member.type == INVALID_TYPE_ID) {
            diag.reportError(trust::semantic::ErrorId::SemanticTypeNot, member.typeNode->range(), requiredText(*member.typeNode));
            ok = false;
            continue;
        }
        const std::string_view name = requiredText(*member.typeNode);
        const MapperRange typeRange = member.typeNode->range();
        const TypeId memberCanonical = reg.read().store().desugaredTypeId(member.type);
        const bool systemInterface = isSystemInterfaceType(memberCanonical, reg.read());
        if (isStructuralRelation(member.relation) && !systemInterface && !reg.read().store().isRecordType(memberCanonical)) {
            diag.reportError(trust::semantic::ErrorId::SemanticStructuralBoundPatternMust, typeRange, name);
            ok = false;
            continue;
        }
        if (isStructuralRelation(member.relation) && !systemInterface) {
            // Требования образца-ТИПА берёт ЕДИНЫЙ проектор по предмету ветки: kFields — поля,
            // kIface* — публичные методы. Пустой набор сделал бы границу вакуумной.
            if (memberRequirementsOfPattern(reg.read(), memberCanonical, member.relation).empty()) {
                // Вакуумный образец ничего не требует: граница была бы вакуумной («подходит
                // любой тип»), а тело функции получило бы доступ к членам образца без гарантии.
                if (member.relation == BoundRelation::kFields) {
                    diag.reportError(trust::semantic::ErrorId::SemanticStructuralBound, typeRange, name);
                } else {
                    diag.reportError(trust::semantic::ErrorId::SemanticStructuralBoundPattern, typeRange, name);
                }
                ok = false;
                continue;
            }
        }
        if (!member.isMinus) {
            bool rejected = false;
            for (const TypeSetBranch& b : model.branches) {
                if (b.root == member.type) {
                    diag.reportError(trust::semantic::ErrorId::SemanticDuplicateType, typeRange, name);
                    rejected = true;
                    break;
                }
                // Головные типы веток обязаны быть из РАЗНЫХ цепочек (несравнимы): иначе выбор
                // цепочки для конкретного типа неоднозначен и «сортировка по размерам» невозможна.
                // Запрещено и «уже уже» (`:Integer + :Int8`), и «шире уже объявленной» (`:Int8 + :Integer`).
                // Структурная ветка цепочки не образует — в сравнении не участвует.
                const bool both_nominal = b.relation == BoundRelation::kNominal && member.relation == BoundRelation::kNominal;
                if (both_nominal && (isTypeSetSubtype(reg, member.type, b.root) || isTypeSetSubtype(reg, b.root, member.type))) {
                    diag.reportError(trust::semantic::ErrorId::SemanticTypeSetBranch, typeRange, name, reg.read().printer().typeNameOf(b.root));
                    rejected = true;
                    break;
                }
            }
            if (rejected) {
                ok = false;
                continue;
            }
            model.branches.push_back(TypeSetBranch{member.type, {}, member.relation});
        } else {
            // '-' относится к последней ОТКРЫТОЙ ветке. Пустых веток здесь не бывает: старт ветки
            // отбракован выше (ошибка уже выдана) - второй раз не диагностируем.
            if (model.branches.empty()) {
                ok = false;
                continue;
            }
            TypeSetBranch& last = model.branches.back();
            // Исключение обязано быть СТРОГО уже головного типа ветки: более широкий тип исключать
            // бессмысленно, а равный — исключил бы всю ветку.
            if (member.type == last.root || !isTypeSetSubtype(reg, member.type, last.root)) {
                diag.reportError(trust::semantic::ErrorId::SemanticTypeMust, typeRange, name);
                ok = false;
                continue;
            }
            last.excluded.push_back(member.type);
        }
    }
    if (!ok || model.branches.empty()) {
        return std::nullopt;
    }
    return model;
}

std::optional<TypeId> internTypeSet(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag, std::string_view name, const Sequence& node,
                                    bool allowStructural) {
    const std::optional<TypeSetModel> model = validateTypeSet(types, reg, diag, node, allowStructural);
    if (!model) {
        return std::nullopt;
    }
    std::vector<TypeSetBranchData> branches;
    branches.reserve(model->branches.size());
    for (const TypeSetBranch& branch : model->branches) {
        branches.push_back(TypeSetBranchData{branch.root, branch.excluded, branch.relation, branch.conjuncts});
    }
    // Интернирование по СОСТАВУ: эквивалентный inline-набор даст тот же TypeId (именованный — плюс
    // резолв имени). Пустая строка — анонимный (inline) набор.
    const TypeId set_id = reg.interner().getOrCreateTypeSetType(name, branches);
    if (set_id == INVALID_TYPE_ID) {
        return std::nullopt; // имя занято другим типом — диагностику выдал реестр
    }
    return set_id;
}

} // namespace trust::semantic
