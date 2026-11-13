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
    // проверка границы `T:Bound` обязаны использовать ОДНО правило (R1).
    return isSubtypeOf(reg, sub, root);
}

std::vector<TypeSetMember> parseTypeSetMembers(const Sequence& node, const TypeResolution& types) {
    std::vector<TypeSetMember> members;
    members.reserve(node.m_body.size());
    for (const auto& mem : node.m_body) {
        if (!mem || mem->kind() != ParserToken::Kind::ArgNode) {
            continue;
        }
        const auto& arg = static_cast<const ArgNode&>(*mem);
        TypeSetMember parsed;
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
        if (element->kind() == ParserToken::Kind::ArgNode) {
            const auto& arg = static_cast<const ArgNode&>(*element);
            name = requiredText(arg);
            typeNode = arg.m_type.get();
            // Имя может лежать в значении (`name:Type` парсится как ArgNode{type, value: Ident name}).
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
                diag->report(Severity::Error, element->range(),
                             "unsupported element in a structural pattern: only field members ('name', 'name: Type') are allowed; methods are declared by a "
                             "class/interface pattern ('<~ :T')");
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
            diag->report(Severity::Error, pattern.range(), "a structural bound pattern must declare at least one field");
        }
        return std::nullopt;
    }
    const TypeId requirement = types.registry().interner().getOrCreateRequirementType(std::move(*members));
    // Решённый TypeId — на узле образца: кодоген строит C++-constraint без повторного интернирования.
    pattern.requirementType = requirement;
    return requirement;
}

std::optional<TypeSetModel> validateTypeSet(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag, const Sequence& node, bool allowStructural) {
    const std::vector<TypeSetMember> members = parseTypeSetMembers(node, types);
    TypeSetModel model;
    bool ok = true;
    bool first = true;
    for (const TypeSetMember& member : members) {
        if (first && member.isMinus) {
            diag.report(Severity::Error, member.member->range(), "type set cannot start with '-'");
            ok = false;
            break;
        }
        first = false;
        const std::string_view sign = member.member ? std::string_view(requiredText(*member.member)) : std::string_view{};
        if (sign == "~~~") {
            // Строгое тождество — предикат ВЫРАЖЕНИЙ; как граница/член набора оно вырождает параметр.
            diag.report(Severity::Error, member.member->range(), "strict identity '~~~' is not allowed in a type set");
            ok = false;
            continue;
        }
        // Связка задаёт ПРЕДМЕТ ветки. Всё, что не входит в модель (например `==`/`===`/`!=`/`!==`/`<=`
        // приходят тем же токеном OP_COMPARE), отвергается явно, а не маппится молча в номинал.
        if (sign != "+" && sign != "-" && sign != ":" && sign != "~" && sign != "~~" && sign != "<~" && sign != "<~~") {
            diag.report(Severity::Error, member.member->range(),
                        "invalid connective '{}' in a type set: only ':', '~', '~~', '<~', '<~~' are allowed", sign);
            ok = false;
            continue;
        }
        if (isStructuralRelation(member.relation) && !allowStructural) {
            diag.report(Severity::Error, member.member->range(),
                        "a structural branch '<~' is not allowed in this position (it expresses a bound/interface, not a value type)");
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
            // Член без типа (`ArgNode` без аннотации) — набор невалиден (диагностика вместо null-deref).
            diag.report(Severity::Error, member.member->range(), "type set member must name a type");
            ok = false;
            continue;
        }
        if (member.type == INVALID_TYPE_ID) {
            diag.report(Severity::Error, member.typeNode->range(), "type '{}' not found", requiredText(*member.typeNode));
            ok = false;
            continue;
        }
        const std::string_view name = requiredText(*member.typeNode);
        const MapperRange typeRange = member.typeNode->range();
        if (isStructuralRelation(member.relation) && !reg.read().store().isRecordType(reg.read().store().desugaredTypeId(member.type))) {
            diag.report(Severity::Error, typeRange, "structural bound pattern '{}' must be a record (class/struct) type", name);
            ok = false;
            continue;
        }
        if (isStructuralRelation(member.relation)) {
            // Требования образца-ТИПА берёт ЕДИНЫЙ проектор по предмету ветки: kFields — поля,
            // kIface* — публичные методы. Пустой набор сделал бы границу вакуумной.
            if (memberRequirementsOfPattern(reg.read(), reg.read().store().desugaredTypeId(member.type), member.relation).empty()) {
                // Вакуумный образец ничего не требует: граница была бы вакуумной («подходит
                // любой тип»), а тело функции получило бы доступ к членам образца без гарантии.
                if (member.relation == BoundRelation::kFields) {
                    diag.report(Severity::Error, typeRange, "structural bound pattern '{}' has no fields: a field bound requires at least one field", name);
                } else {
                    diag.report(Severity::Error, typeRange,
                                "structural bound pattern '{}' has no public methods: a structural bound requires behavior (fields are expressed by a member list)",
                                name);
                }
                ok = false;
                continue;
            }
        }
        if (!member.isMinus) {
            bool rejected = false;
            for (const TypeSetBranch& b : model.branches) {
                if (b.root == member.type) {
                    diag.report(Severity::Error, typeRange, "duplicate type set branch start '{}'", name);
                    rejected = true;
                    break;
                }
                // Головные типы веток обязаны быть из РАЗНЫХ цепочек (несравнимы): иначе выбор
                // цепочки для конкретного типа неоднозначен и «сортировка по размерам» невозможна.
                // Запрещено и «уже уже» (`:Integer + :Int8`), и «шире уже объявленной» (`:Int8 + :Integer`).
                // Структурная ветка цепочки не образует — в сравнении не участвует.
                const bool both_nominal = b.relation == BoundRelation::kNominal && member.relation == BoundRelation::kNominal;
                if (both_nominal && (isTypeSetSubtype(reg, member.type, b.root) || isTypeSetSubtype(reg, b.root, member.type))) {
                    diag.report(Severity::Error, typeRange,
                                "type set branch '{}' overlaps branch '{}'; branch heads must be incomparable (from different type chains)", name,
                                reg.read().printer().typeNameOf(b.root));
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
                diag.report(Severity::Error, typeRange, "type '{}' must be narrower than the type set branch start", name);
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
        branches.push_back(TypeSetBranchData{branch.root, branch.excluded, branch.relation});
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
