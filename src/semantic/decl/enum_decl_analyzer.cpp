// Объявление типа-набора значений `Name ::= (...):Enum`: единый тип значений (явные аннотации /
// значения / JOIN → Any с WidenAny) и классические методы. Домен enum-типов — отдельная зона:
// будущие формы наборов (Sum/serialization-порядок) расширяют только её.

#include "semantic/decl/decl_analyzer.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "attrs/attr_args.hpp"
#include "semantic/decl/type_declaration.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/core/name_resolution.hpp"
#include "semantic/typer/expr_typer.hpp"
#include "semantic/typer/type_set.hpp"
#include "semantic/typer/typer_base.hpp"
#include "semantic/diag.hpp"
#include "types/call.hpp"
#include "types/group.hpp"
#include "types/names/type_names.hpp"
#include "types/type_data.hpp"
#include "types/type_system.hpp"
#include "types/types.hpp"
#include "diag/diag.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/token.hpp"
#include "utils/strings.hpp"
#include <string>
#include <utility>
#include <vector>

namespace trust {

void DeclAnalyzer::analyzeEnumDecl(Binary& binary_node) {
    const std::string enum_name = std::string(requiredText(*binary_node.m_left));
    TypeSystem& reg = m_actx.registry();
    const MapperRange decl_range = binary_node.range();
    if (!semantic::checkTypeNameConflictsWithNamespace(m_actx, enum_name, decl_range)) {
        return;
    }

    auto* right = binary_node.m_right.get();
    EXPECT(right && right->kind() == ParserToken::Kind::DictLiteral && "analyzeEnumDecl: RHS must be Enum-annotated DictLiteral");
    auto& dict = static_cast<DictLiteralNode&>(*right);

    const auto& body = dict.m_body;
    const auto isMember = [](const AstNodePtr& el) { return el && el->is<ElementMember>(); };

    // Атрибуты членов: единая матрица применимости (носитель — static const член генерируемого struct).
    for (const auto& el : body) {
        semantic::checkSumMemberAttributes(m_actx, el);
    }

    // -Wreserved-identifier: имя элемента enum эмитится C++-идентификатором (static const член).
    for (const auto& el : body) {
        if (!isMember(el)) {
            continue;
        }
        const auto& member = static_cast<const ElementMember&>(*el);
        if (utils::isCppReservedIdent(utils::encodeIdent(member.text()))) {
            m_actx.ctx().report(member.range(), semantic::DiagId::ReservedIdentifier,
                                "enum member identifier '{}' is reserved in C++ ('__' or '_' followed by an uppercase letter); rename it", member.text());
        }
    }

    size_t memberCount = 0;
    for (const auto& el : body) {
        if (isMember(el)) {
            ++memberCount;
        }
    }
    if (memberCount == 0) {
        m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEnumMust, decl_range, enum_name);
        return;
    }

    std::vector<EnumMemberData> md;
    md.reserve(memberCount);
    TypeId valueType = INVALID_TYPE_ID;

    bool haveExplicitType = false;
    for (const auto& el : body) {
        if (isMember(el) && static_cast<const ElementMember&>(*el).m_type) {
            haveExplicitType = true;
            break;
        }
    }
    if (haveExplicitType) {
        for (const auto& el : body) {
            if (!isMember(el)) {
                continue;
            }
            const auto& a = static_cast<const ElementMember&>(*el);
            const AstNodePtr ta = a.m_type;
            if (!ta) {
                continue;
            }
            const TypeId c = semantic::resolveSumMemberAnnotationType(m_actx, *ta, "enum", enum_name);
            if (c == INVALID_TYPE_ID) {
                continue; // аннотация не разрешилась (диагностика выдана)
            }
            if (valueType == INVALID_TYPE_ID) {
                valueType = c;
            } else if (valueType != c) {
                m_actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticEnumMember, ta->range(), enum_name,
                                                reg.read().printer().typeNameOf(valueType), reg.read().printer().typeNameOf(c));
                return;
            }
        }
        if (valueType == INVALID_TYPE_ID) {
            valueType = reg.read().getType(type::Int64);
        }
    } else {
        // Тип из явных значений (exprType + join); если явных нет - минимальный Int по числу членов.
        std::vector<TypeId> explicitTypes;
        for (const auto& el : body) {
            if (!isMember(el)) {
                continue;
            }
            const AstNodePtr v = enumVariantMember(static_cast<const ElementMember&>(*el)).value;
            if (v) {
                explicitTypes.push_back(m_actx.facts().exprType(*v));
            }
        }
        if (explicitTypes.empty()) {
            valueType = intTypeForLiteral(reg, memberCount - 1);
        } else {
            TypeId common = INVALID_TYPE_ID;
            bool allSame = true;
            for (const TypeId vt : explicitTypes) {
                const TypeId c = (vt != INVALID_TYPE_ID) ? reg.read().store().desugaredTypeId(vt) : INVALID_TYPE_ID;
                if (common == INVALID_TYPE_ID) {
                    common = c;
                } else if (c != INVALID_TYPE_ID && common != c) {
                    allSame = false;
                }
            }
            if (allSame && common != INVALID_TYPE_ID) {
                valueType = common;
            } else {
                std::vector<TypeId> nat;
                nat.reserve(explicitTypes.size());
                for (const TypeId vt : explicitTypes) {
                    nat.push_back(m_core.typer().naturalRuntimeType(vt));
                }
                valueType = m_core.typer().resolveUnionType(nat, ScalarWidthPolicy::kRuntime, nullptr);
                if (valueType == INVALID_TYPE_ID) {
                    valueType = reg.read().getType(type_generic::Any);
                    m_actx.ctx().report(decl_range, semantic::DiagId::WidenAny, "enum '{}' members have incompatible value types; value type widened to Any",
                                        enum_name);
                } else if (isTypeSetType(valueType, reg.read())) {
                    m_actx.ctx().report(decl_range, semantic::DiagId::WidenVariant,
                                        "enum '{}' members have incompatible value types; a group change is not an allowed widening "
                                        "(use explicit member types; allow with -Wwiden-variant=warning)",
                                        enum_name);
                }
            }
        }
    }
    // valueType всегда разрешён выше (тип из аннотаций / значений / JOIN → Any с предупреждением
    // WidenAny). Ветка INVALID здесь невозможна - молча не подменяем, а ловим инвариантом.
    EXPECT(valueType != INVALID_TYPE_ID && "analyzeEnumDecl: value type must be resolved");

    // Представление — производный факт от типа значений (владелец — предикат `types`):
    // машинное целое → CPlain (`enum`), иначе Wrapped (`struct : trust::Enum`).
    const Group valueGroup = reg.read().groupOf(valueType);
    const bool cRepresentation = isCEnumValueTypeGroup(valueGroup);
    const bool integerVT = cRepresentation;

    // CPlain-перечисление эмитится как обычный `enum`: его члены — перечислители (не переменные),
    // поэтому атрибуты, применимые только к переменным/статическим членам (`used`/`section`),
    // невыразимы — отключаемая диагностика (`-Wenum-member-attr=ignore`); в кодогене эти атрибуты
    // на перечислителе не печатаются.
    if (cRepresentation) {
        for (const auto& el : body) {
            if (!isMember(el)) {
                continue;
            }
            const auto& member = static_cast<const ElementMember&>(*el);
            for (const std::string_view forbidden : {attr::Used, attr::Section}) {
                if (member.has_attr(m_actx.ctx().attrs(), forbidden)) {
                    m_actx.ctx().report(member.range(), semantic::DiagId::EnumMemberAttr,
                                        "attribute '@[{}@]' is not applicable to a C-enum enumerator of '{}' (variable-only attribute)", forbidden, enum_name);
                }
            }
        }
    }
    unsigned long long cur = 0;
    bool haveValue = false;
    size_t ordinal = 0;
    for (const auto& el : body) {
        if (!isMember(el)) {
            continue;
        }
        const EnumVariantMember m = enumVariantMember(static_cast<const ElementMember&>(*el));
        const AstNodePtr v = m.value;
        std::string vstr;
        if (v) {
            // Значение-член может быть составным (литерал/конструкция) - текста у него нет;
            // строковое значение нужно только для скалярной формы (Literal).
            if (const HasText* vt = v->as_text()) {
                vstr = std::string(vt->text());
                if (integerVT) {
                    unsigned long long parsed = 0;
                    if (parseDecimalUInt(vt->text(), parsed)) {
                        cur = parsed;
                        haveValue = true;
                    }
                }
            }
        } else if (integerVT) {
            // Автоинкремент: безнарный член = предыдущее значение + 1 (первый = 0).
            cur = haveValue ? (cur + 1) : 0;
            haveValue = true;
            vstr = std::to_string(cur);
        } else {
            // Не-целый тип: безнарный член = ординал (позиция).
            vstr = std::to_string(ordinal);
        }
        md.push_back(EnumMemberData{m.name, std::move(vstr)});
        ++ordinal;
    }

    const auto enum_keys = m_actx.types().typeStorageKeys(binary_node, enum_name);
    // `@[export("TAG")@]` на объявлении enum задаёт точный C-тег типа (не символ) — требует
    // C-представления (целочисленный тип значений); тег — простое C-имя без `::`.
    std::string cppName;
    const AstNodeAttr* leftAttr = binary_node.m_left ? binary_node.m_left->as_attr() : nullptr;
    const bool hasExport = leftAttr != nullptr && leftAttr->has_attr(m_actx.ctx().attrs(), attr::Export);
    if (hasExport) {
        if (!cRepresentation) {
            // Отключаемая ошибка (-Wenum-export-integral=ignore): без C-представления export-тег
            // игнорируется, enum остаётся Wrapped.
            m_actx.ctx().report(decl_range, semantic::DiagId::EnumExportIntegral, "exported enum '{}' requires an integer value type, but '{}' was resolved",
                                enum_name, reg.read().printer().typeNameOf(valueType));
        } else {
            const std::string* exportTag = firstAttrArg(m_actx.ctx().attrs(), *leftAttr, attr::Export);
            if (exportTag == nullptr) {
                m_actx.ctx().report(binary_node.range(), semantic::DiagId::EnumExportTag,
                                    "exported enum '{}' requires a plain C tag argument: @[export(\"TAG\")@]", enum_name);
            } else if (exportTag->find("::") != std::string::npos) {
                m_actx.ctx().report(binary_node.range(), semantic::DiagId::EnumExportTagIs,
                                    "exported enum '{}' tag '{}' must be a plain C identifier without '::'", enum_name, *exportTag);
            } else {
                cppName = *exportTag;
            }
        }
    }
    const TypeId enum_id =
        reg.registrar().registerEnumType(enum_name, valueType, std::move(md), decl_range, !binary_node.m_trust.empty(), enum_keys.front(), std::move(cppName));
    if (enum_id != INVALID_TYPE_ID && binary_node.visibility == AstNodeBase::Visibility::Protected) {
        reg.registrar().markProtected(enum_id);
    }
    semantic::materializeTypeScopeRoles(m_actx, enum_id);

    if (enum_id == INVALID_TYPE_ID) {
        return;
    }
    semantic::checkDeclarationExportVisibility(m_actx, valueType, decl_range, "enum type '" + enum_name + "'");
    if (!semantic::finalizeSumTypeName(m_actx, m_core, enum_id, enum_keys, binary_node, decl_range, enum_name)) {
        return;
    }

    // Enum-специфичные методы: fromName(name: std::string) -> Enum; fromValue(value: Value) -> Enum.
    // (count() -> Int64 регистрирует общий хвост `finalizeSumTypeName`.) Методы регистрируются для
    // ОБОИХ представлений; кодоген CPlain проецирует их на свободные функции в области имени enum.
    {
        const TypeId strCharId = reg.read().getType(type::String);
        auto ftype = [&](TypeId ret, std::vector<TypeId> args) { return reg.interner().getOrCreateFunctionType(ret, std::move(args)); };
        // [call.single-entity-and-axes]: синтетические методы получают синтетическое объявление с валидным DeclId;
        // идентичность синтетики — единый владелец (`location::syntheticDeclId`).
        const DeclId enumDecl = declarationIdOf(binary_node);
        EXPECT(enumDecl.isValid() && "enum declaration must carry DeclId (assigned before semantics)");
        const std::uint32_t ownerHash = enumDecl.ownerHash();
        const DeclId fromNameDecl = syntheticDeclId(ownerHash, "enum.fromName:" + std::to_string(enum_id.raw()));
        const DeclId fromValueDecl = syntheticDeclId(ownerHash, "enum.fromValue:" + std::to_string(enum_id.raw()));
        m_actx.ctx().declCppFacts().setCppName(fromNameDecl, std::string(enum_helper::FromName));
        m_actx.ctx().declCppFacts().setCppName(fromValueDecl, std::string(enum_helper::FromValue));
        reg.methods().addMethod(enum_id, std::string(enum_helper::FromName), ftype(enum_id, {strCharId}), fromNameDecl, {}, {}, {}, Visibility::Public);
        reg.methods().addMethod(enum_id, std::string(enum_helper::FromValue), ftype(enum_id, {valueType}), fromValueDecl, {}, {}, {}, Visibility::Public);
    }
}

} // namespace trust
