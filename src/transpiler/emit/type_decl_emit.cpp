#include "transpiler/emit/decl_emit.hpp"
#include "transpiler/emit/cpp_names.hpp"
#include "transpiler/emit/decl_emit_common.hpp"
#include "analysis/builtin_class.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/value_slots.hpp"
#include "ast/enum_variant_decl.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/group.hpp"
#include "types/call.hpp"
#include "types/types.hpp"
#include "types/inheritance.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/type_data.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <cstdint>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace trust {

namespace {

/// Гарантировать перевод строки в текущем выводе: закрытие тела функции (`}`/`;`) не печатает
/// собственный `\n`, а следующие члены/определения обязаны начинаться с новой строки.
void ensureTrailingNewline(CppEmitContext& ectx, MapperFile output_idx) {
    const std::string_view body = ectx.m_services.source().outputBody(output_idx);
    if (!outputAtLineStart(body)) {
        ectx.appendTo(output_idx, "\n");
    }
}

/// Склейка фрагментов C++-инициализатора с разделителем (без внешней зависимости).
std::string joinCpp(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) {
            out += sep;
        }
        out += parts[i];
    }
    return out;
}

/// Префикс каждой НЕПУСТОЙ строки текста (out-of-class определения членов вложенного типа у
/// владельца-ШАБЛОНА получают `template <...>`-шапку). Пустые строки сохраняются как есть.
std::string prefixEachLine(std::string_view text, std::string_view prefix) {
    std::string out;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string_view line = (nl == std::string_view::npos) ? text.substr(start) : text.substr(start, nl - start);
        if (!line.empty()) {
            out += prefix;
            out += line;
        }
        out += '\n';
        if (nl == std::string_view::npos) {
            break;
        }
        start = nl + 1;
    }
    return out;
}

/// Out-of-class определение члена Enum/Variant: `const <memberCpp> <ownerCpp>::<cppName>{<payload>};`.
/// Имя — тем же кодеком `cppDeclName`, что и объявление (`emitStaticConstMember`). `payload` —
/// значение (Enum — `value, ordinal`; Variant — значение либо ordinal). Локально (`type_decl_emit`
/// в allowlist C++-домена: сборка `Owner::name` — C++-имя, не trust-имя).
void appendStaticConstDefinition(std::string& out, std::string_view definitionAttr, std::string_view memberCpp, std::string_view ownerCpp,
                                 std::string_view trustName, std::string_view payload, bool constexprDef = false) {
    // `constexpr` (литеральные значения — целочисленные enum): член пригоден как константная
    // метка `case Enum::MEMBER:` и (C++17) неявно inline; нелитеральные значения — `const`.
    out += std::string(definitionAttr) + (constexprDef ? "constexpr " : "const ") + std::string(memberCpp) + " " + std::string(ownerCpp) +
           "::" + utils::cppDeclName(trustName) + "{" + std::string(payload) + "};\n";
}

/// Имя определения для типа ВЕРХНЕГО уровня (`ns::Color`): `header`/`self` — короткое имя области
/// объявления, `qualified` — полное C++-имя (текущий namespace-стек).
CppDefName makeTopLevelDefName(std::string_view trust, std::string_view qualified) {
    const std::string shortName = utils::cppDeclName(trust);
    return CppDefName{/*header=*/shortName, /*self=*/shortName, /*qualified=*/std::string(qualified),
                      /*display=*/std::string(trust)};
}

/// Верхнеуровневый enum/variant: внутренний (protected `_::` / file-private `__::`) тип получает
/// модуль-суффикс (`$<enc>`/`$$<enc>`) — та же формула, что у record (`emitRecordDecl`) и ссылок
/// (`nominalCppName`). Иначе объявление и ссылки разошлись бы.
CppDefName withInternalTypeSuffix(CppDefName name, const TypeCppFactsView& facts, TypeId id) {
    const std::string suffix = facts.internalTypeSuffix(id);
    if (!suffix.empty()) {
        name.header += suffix;
        name.self += suffix;
        name.qualified += suffix;
    }
    return name;
}

/// Член — конструктор (имя = имя КЛАССА) или деструктор (`~Имя`)? Кодоген эмитит их как C++ ctor/dtor
/// (владелец передаётся синтезом имени и НЕ квалифицируется). Для прочих членов владелец не нужен.
bool isCtorDtorMember(const FuncDecl& method, std::string_view ownerTrustName) {
    if (ownerTrustName.empty()) {
        return false;
    }
    const std::string_view name = method.text();
    return name == ownerTrustName || name == ("~" + std::string(ownerTrustName));
}

} // namespace

void DeclEmitter::generateTypeDeclToFile(const Binary& binary_node, MapperFile output_idx) {
    auto* left = binary_node.m_left.get();
    // Имя типа слева от `::=`: `Name` (Ident) или `:Name` (TypeName, напр. в `:Point ::= :Struct{...}`).
    if (!left || (left->kind() != ParserToken::Kind::Ident && left->kind() != ParserToken::Kind::TypeName)) {
        FAULT("type declaration must have a name on the left");
        return;
    }

    // Имя типа-алиаса: манглинг trust-имени в C++-идентификатор (MyInt → c_MyInt).
    std::string type_name = utils::cppDeclName(requiredText(*left));
    // Требование стандарта `@[cpp_std@]` объявления НЕ проверяется здесь: тип регистрируется ВСЕГДА
    // (загрузка модуля не должна отвергать программу), а требование материализовано семантикой в
    // целевые факты типа и проверяется ON-USE (TypeNameResolver::resolveCppTypeId).
    // Атрибуты объявления типа (ISO/GNU). Для record они уже скопированы на RecordDecl;
    // для enum/variant/номинального алиаса носитель — имя слева (+ Binary).
    const AstNodeAttr* leftAttr = left->as_attr();
    EXPECT(leftAttr != nullptr && "type declaration name must carry attributes");
    if (const AstNodeAttr* nameAttr = binary_node.as_attr(); nameAttr != nullptr) {
    }
    const std::string typeAttrs = cppTypeAttrPrefix(m_ectx.m_services.attrs(), *leftAttr, binary_node.as_attr());

    auto* right = binary_node.m_right.get();
    // Enum/Variant-объявление: `(...):Enum`/`(...):Variant` (постфикс) - правая часть DictLiteral
    // с аннотацией типа «Enum»/«Variant». Форму различает единый предикат `enumVariantDeclKindOf`
    // ([fact.single-derivation]); префикс `:Enum(...)`/`:Variant(...)` — type-call, не объявление.
    if (right && right->kind() == ParserToken::Kind::DictLiteral) {
        const auto& dl = static_cast<const DictLiteralNode&>(*right);
        switch (enumVariantDeclKindOf(dl)) {
        case EnumVariantDeclKind::Enum: {
            // Тип объявления материализован семантикой на имени (`IdentName::resolvedTypeId`) —
            // кодоген не резолвит имя типа в реестре.
            const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
            if (typeId == INVALID_TYPE_ID) {
                FAULT("enum type '{}' is not resolved by semantic analysis", requiredText(*left));
                return;
            }
            // Отображение объявления (trust-range → cpp): MapperScope охватывает struct +
            // out-of-class определения; маппинг имени типа выполняет emitEnumDecl.
            std::unique_ptr<MapperScope> scope;
            if (!binary_node.range().begin.isInvalid()) {
                scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), binary_node.range(), output_idx);
            }
            emitEnumDecl(requiredText(*left), dl, typeId, output_idx, left->range(), typeAttrs);
            return;
        }
        case EnumVariantDeclKind::Variant: {
            const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
            if (typeId == INVALID_TYPE_ID) {
                FAULT("variant type '{}' is not resolved by semantic analysis", requiredText(*left));
                return;
            }
            std::unique_ptr<MapperScope> scope;
            if (!binary_node.range().begin.isInvalid()) {
                scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), binary_node.range(), output_idx);
            }
            emitVariantStruct(requiredText(*left), dl, typeId, output_idx, left->range(), typeAttrs);
            return;
        }
        case EnumVariantDeclKind::None:
            break;
        }
    }
    // Объявление пользовательского Record-типа (Struct/Class): RHS - RecordDecl. Struct vs Class
    // уже закодирован группой зарегистрированного типа (kStructs/kClassDefs) - emitRecordDecl
    // различает по ней (static_assert только для Struct).
    if (right && right->kind() == ParserToken::Kind::StructDecl) {
        const auto& rec = static_cast<const RecordDecl&>(*right);
        // Материализованный тип — на самом объявлении (`RecordDecl::resolvedTypeId`, писатель —
        // семантика); единственный владелец факта, переживает клон в HIR ([identity.declaration-determinism]).
        const TypeId typeId = rec.resolvedTypeId;
        if (typeId == INVALID_TYPE_ID) {
            FAULT("record type '{}' is not resolved by semantic analysis", requiredText(*left));
            return;
        }
        std::unique_ptr<MapperScope> recScope;
        if (!binary_node.range().begin.isInvalid()) {
            recScope = std::make_unique<MapperScope>(m_ectx.m_services.source(), binary_node.range(), output_idx);
        }
        emitRecordDecl(rec, typeId, output_idx, left->range());
        return;
    }
    // Forward-объявление НАТИВНОГО класса `MyStr ::= %std::string { ... };`: под (B) кодоген
    // ГЕНЕРИРУЕТ класс-обёртку `class MyStr : public std::string { ... };` (C++-имя = trust-имя).
    // Совпадение trust-имени и RHS (`CountDel ::= %CountDel`) — чистый алиас: класс определён
    // в C++-заголовке, C++-struct НЕ эмитится.
    if (right && right->kind() == ParserToken::Kind::ClassDecl) {
        // ADOPTION (`Builtin ::- TrustTemplate<:Arg> { }`) НЕ эмитит C++-класса: интерфейс перенесён
        // на предобъявленный builtin (overlay), C++-представление — проекция аргумента.
        if (static_cast<const ClassDecl&>(*right).isTemplateAdoption()) {
            return;
        }
        emitNativeClassWrapper(binary_node, static_cast<const ClassDecl&>(*right), output_idx);
        return;
    }
    // Набор допустимых типов `Name ::= :A + :B;`: у самого набора C++-представления НЕТ (в C++
    // он не существует как тип). Определения генерируются РАЗВОРОТОМ набора в позициях параметров
    // (пока не реализован), поэтому объявление набора не эмитит C++-тип (как `::-`-синоним).
    if (right && right->kind() == ParserToken::Kind::TypeSet) {
        return;
    }
    // База алиаса: TypeName (:Int32) или Ident (MyInt - существующий алиас/переменная).
    // TypeName рендерится из материализованного `resolvedTypeId`; Ident-ссылка на алиас
    // разрешается в реестре по имени (декларация типа, не аннотация).
    if (!right || (right->kind() != ParserToken::Kind::TypeName && right->kind() != ParserToken::Kind::Ident)) {
        FAULT("unsupported type alias definition");
        return;
    }

    // `:A ::- T;` — ВТОРОЕ имя существующего типа (синоним): LHS и RHS разрешились в ОДИН TypeId.
    // `::=` создаёт НОВЫЙ номинальный тип (LHS отличается от цели). Аннотация RHS с квалификаторами
    // (`@[reftype(...)@]`) материализована в `resolvedState` — берём итоговую identity, а не base.
    const auto nodeIdentity = [](const AstNodeBase& node) -> TypeId {
        if (node.kind() == ParserToken::Kind::TypeName) {
            const auto& it = static_cast<const IdentType&>(node);
            if (it.resolvedState.isValid() && it.resolvedState.getTypeId() != INVALID_TYPE_ID) {
                return it.resolvedState.getTypeId();
            }
        }
        return static_cast<const IdentName&>(node).resolvedTypeId;
    };
    const TypeId alias_id = nodeIdentity(*left);
    const TypeId target_id = nodeIdentity(*right);
    const bool synonym = (alias_id != INVALID_TYPE_ID && alias_id == target_id);

    // Алиас на АБСТРАКТНЫЙ нативный ШАБЛОН (`:TVector ::- :Vector;`, [naming.generic-vs-concrete]) — языковое ВТОРОЕ ИМЯ
    // семейства шаблона: у C++ отдельной сущности «алиас шаблона» здесь нет, C++-имя — сам шаблон
    // (с аргументами в точке использования). `using` не эмитится (иначе `using TVector = std::vector<>`).
    if (synonym && m_ectx.m_services.readTypes().store().isNativeTemplateType(target_id) &&
        m_ectx.m_services.readTypes().store().nativeTemplateArgs(target_id).empty()) {
        return;
    }

    // База алиаса: C++-имя цели (раскрытая цепочка номиналов) — ЕДИНЫЙ резолвер с вложенным алиасом.
    const std::optional<std::string> base = resolveAliasBaseCpp(*right);
    if (!base) {
        return; // диагностика выдана
    }
    const std::string& base_cpp = *base;

    MapperScope scope(m_ectx.m_services.source(), binary_node.range(), output_idx);
    const std::string using_prefix = "using ";
    if (const AstNodeAttr* nameAttr = binary_node.as_attr(); nameAttr != nullptr) {
    }
    const std::string aliasAttrs = cppTypeAliasAttrPrefix(m_ectx.m_services.attrs(), *leftAttr, binary_node.as_attr());
    std::string cpp_line;
    if (synonym) {
        // `::-` — второе имя: C++ `using` (не typedef), идентификатор совпадает с trust-именем.
        cpp_line = using_prefix + type_name + " " + aliasAttrs + "= " + base_cpp + ";";
    } else {
        // `::=` — номинал: отдельный C++-тип `trust::Nominal<Tag, Base>` (`Tag` — маркер номинала),
        // иначе две перегрузки, различающиеся лишь номиналом, дали бы одну C++-сигнатуру.
        m_driver.m_includes.recordRequiredInclude("@trust/nominal.hpp");
        cpp_line = using_prefix + type_name + " " + aliasAttrs + "= trust::Nominal<struct " + type_name + "_tag, " + base_cpp + ">;";
    }
    m_ectx.appendTo(output_idx, cpp_line);

    // Add name mapping for the type name (hover links): name starts right after the "using " prefix.
    // trust-имя в маппинге - исходное (requiredText(*left)), cpp-имя - манглированное (type_name).
    mapDeclaredName(output_idx, left->range(), static_cast<uint32_t>(using_prefix.length()), requiredText(*left), type_name);
}

std::optional<std::string> DeclEmitter::resolveAliasBaseCpp(const AstNodeBase& right) {
    std::string base_cpp;
    if (right.kind() == ParserToken::Kind::TypeName) {
        // Полный тип-узел (в т.ч. нативный шаблон `:vector<Int32>` и размерности `[...]`):
        // emitTypeNameForNode рендерит материализованный `resolvedTypeId` (инстансиация/размерности).
        const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(&right);
        if (!resolved) {
            return std::nullopt; // имени нет: диагностику уже выдал TypeNameResolver (без дубля)
        }
        base_cpp = *resolved;
    } else if (right.kind() == ParserToken::Kind::Ident) {
        // База-алиас обозначает тип: факт материализован семантикой на имени.
        const TypeId baseId = right.as<IdentName>()->resolvedTypeId;
        if (baseId != INVALID_TYPE_ID) {
            if (auto n = m_driver.m_names.emitTypeName(baseId)) {
                base_cpp = std::move(*n);
            }
        }
    }
    if (base_cpp.empty()) {
        FAULT("unable to generate C++ type '{}'", requiredText(right));
        return std::nullopt;
    }
    // База — базовый тип после раскрытия цепочки номинальных алиасов (иначе `Big ::= MyInt` дал бы
    // вложенный Nominal и две пользовательские конверсии). На record/native-классе — стоп.
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    const TypeId directBase = right.as<IdentName>()->resolvedTypeId;
    TypeId canonical = directBase;
    while (canonical != INVALID_TYPE_ID) {
        const TypeId next = store.baseTypeOf(canonical);
        if (next == INVALID_TYPE_ID || store.isRecordType(canonical) || store.isNativeClassType(canonical)) {
            break;
        }
        canonical = next;
    }
    if (canonical != INVALID_TYPE_ID && canonical != directBase) {
        if (auto n = m_driver.m_names.emitTypeName(canonical)) {
            base_cpp = std::move(*n);
        }
    }
    return base_cpp;
}

// Эмиссия enum-типа (ЕДИНЫЙ генератор обоих представлений, представление — производный факт
// от типа значений `enumRepresentationOf`):
//   CPlain (valueType — машинное целое) → `enum <tag> : <underlying> { MEMBER = value, ... };`
//     + helper-функции count/fromName/fromValue в области имени enum (`<Enum>$`; вложенный —
//     статические члены владельца) + ADL `printData`; без @trust/enum.hpp (самодостаточно).
//   Wrapped (нецелый valueType) → `struct <name> : trust::Enum<ValueCpp, N, Self> { ... }`
//     + out-of-class `const <name> <name>::MEMBER{value, ordinal};` + таблица kMembers.
DeclEmitter::StructEmitParts DeclEmitter::buildEnumDecl(const CppDefName& name, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx,
                                                        std::string_view attributePrefix, bool mapNames) {
    StructEmitParts parts;
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const auto* ed = reg.store().getTypeDataAs<EnumTypeData>(enum_id);
    if (!ed) {
        FAULT("enum '{}' has no member data", name.display);
        return parts;
    }
    auto vn = m_driver.m_names.emitTypeName(ed->valueType);
    if (!vn) {
        FAULT("unable to generate C++ type for enum '{}' value type", name.display);
        return parts;
    }
    std::string valueCpp = std::move(*vn);
    const size_t N = ed->members.size();
    // Член формы ↔ элемент AST — по ИМЕНИ ([fact.no-ordinal-coupling]); одна запись на члена.
    std::vector<std::string> memberNames;
    memberNames.reserve(N);
    for (const EnumMemberData& member : ed->members) {
        memberNames.push_back(member.name);
    }
    const std::vector<DictElement> memberElements = enumVariantRegistryOrder(dict, memberNames);

    if (enumRepresentationOf(*ed, reg) == EnumRepresentation::CPlain) {
        const std::string enumSelf = ed->cppName.empty() ? name.self : ed->cppName;
        const bool nested = isNestedTypeInOwner(reg, enum_id);
        const std::string displayEsc = utils::escapeCppString(name.display);
        m_driver.m_includes.recordRequiredInclude("@trust/enum.hpp");
        m_driver.m_includes.recordRequiredInclude("#include <cstdint>");
        m_driver.m_includes.recordRequiredInclude("#include <string>");

        std::string out = "enum " + std::string(attributePrefix) + enumSelf + " : " + valueCpp + " {";
        for (std::size_t i = 0; i < N; ++i) {
            if (i) {
                out += ", ";
            }
            const DictElement* element = nullptr;
            if (!memberElements.empty()) {
                element = &memberElements[i];
            }
            const std::string memberAttrs =
                (element != nullptr && element->attr != nullptr) ? cppEnumMemberAttrPrefix(m_ectx.m_services.attrs(), *element->attr) : std::string();
            out += ed->members[i].name + (memberAttrs.empty() ? std::string(" = ") : " " + memberAttrs + "= ") + ed->members[i].value;
        }
        out += "};\n";
        parts.nameOffset = static_cast<std::uint32_t>(std::string_view("enum ").size() + attributePrefix.size());
        parts.body = std::move(out);

        // Единая таблица членов (значение↔имя) — единственный источник данных для helpers/печати;
        // логика поиска/печати живёт ОДИН раз в рантайме (`trust::enumFromName/...`, `@trust/enum.hpp`).
        std::string table = "{";
        for (std::size_t i = 0; i < N; ++i) {
            if (i) {
                table += ", ";
            }
            const std::string memberValue = memberValueCpp(reg, m_ectx.cppFactsView(), ed->valueType, ed->members[i].value);
            table += "{" + memberValue + ", \"" + utils::escapeCppString(ed->members[i].name) + "\"}";
        }
        table += "}";
        if (nested) {
            const std::string tableName = enumSelf + "_members";
            parts.body += "    static inline constexpr trust::EnumMember<" + valueCpp + "> " + tableName + "[" + std::to_string(N) + "] = " + table + ";\n";
            parts.body += "    static int64_t " + enumSelf + "_count() { return trust::enumCount(" + tableName + "); }\n";
            parts.body += "    static " + enumSelf + " " + enumSelf + "_fromName(const std::string& name) { return trust::enumFromName<" + enumSelf + ">(" +
                          tableName + ", name); }\n";
            parts.body += "    static " + enumSelf + " " + enumSelf + "_fromValue(" + valueCpp + " v) { return trust::enumFromValue<" + enumSelf + ">(" +
                          tableName + ", v); }\n";
            parts.body += "    friend std::string printData(" + enumSelf + " v) { return trust::enumNameOf<" + enumSelf + ">(" + tableName + ", v, \"" +
                          displayEsc + "\"); }\n";
        } else {
            parts.trailing += "namespace " + enumSelf + "$ {\n";
            parts.trailing += "inline constexpr trust::EnumMember<" + valueCpp + "> kMembers[" + std::to_string(N) + "] = " + table + ";\n";
            parts.trailing += "inline int64_t count() { return trust::enumCount(kMembers); }\n";
            parts.trailing += "inline " + enumSelf + " fromName(const std::string& name) { return trust::enumFromName<" + enumSelf + ">(kMembers, name); }\n";
            parts.trailing += "inline " + enumSelf + " fromValue(" + valueCpp + " v) { return trust::enumFromValue<" + enumSelf + ">(kMembers, v); }\n";
            parts.trailing += "} // namespace " + enumSelf + "$\n";
            parts.trailing += "inline std::string printData(" + enumSelf + " v) { return trust::enumNameOf<" + enumSelf + ">(" + enumSelf +
                              "$::kMembers, v, \"" + displayEsc + "\"); }\n";
        }
        parts.ok = true;
        return parts;
    }

    // Wrapped: struct : trust::Enum<ValueCpp, N, Self>; логика (значение/ординал, сравнение,
    // count/fromName/fromValue, printData) — в рантайм-шаблоне trust::Enum; кодоген эмитит данные.
    const std::string& enum_self = name.self;
    const std::string& enum_qualified = name.qualified;
    m_driver.m_includes.recordRequiredInclude("@trust/enum.hpp");
    const std::string base = "trust::Enum<" + valueCpp + ", " + std::to_string(N) + ", " + enum_self + ">";
    struct MemberEmit {
        const EnumMemberData* member;
        const DictElement* element;
    };
    std::vector<MemberEmit> members;
    members.reserve(N);
    for (std::size_t i = 0; i < N; ++i) {
        members.push_back(MemberEmit{&ed->members[i], &memberElements[i]});
    }
    // Каркас — единый `cppClassFrame`; базис trust::Enum печатается без спецификатора доступа.
    const CppClassFrame frame = cppClassFrame("struct", "", {}, attributePrefix, name.header, {CppBase{base, Visibility::Public, /*omitAccessKeyword=*/true}});
    parts.body = frame.open;
    parts.body += "    using " + base + "::Enum;\n";
    // Декларации членов + name-маппинг (hover) — единый helper с Variant.
    for (const MemberEmit& m : members) {
        emitStaticConstMember(parts.body, output_idx, enum_self, m.member->name, *m.element, mapNames);
    }
    // Таблица имя↔значение (для fromName/fromValue в trust::Enum); порядок = объявление (ordinal).
    parts.body += "    static inline const trust::EnumMember<" + valueCpp + "> kMembers[" + std::to_string(N) + "] = {";
    std::string defs;
    for (size_t idx = 0; idx < members.size(); ++idx) {
        const EnumMemberData& member = *members[idx].member;
        const AstNodeBase* valNode = nullptr;
        if (!resolveEnumVariantMemberValue(m_ectx, *members[idx].element, "enum", name.display, valNode)) {
            return StructEmitParts{};
        }
        const std::string val_str = memberValueCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), ed->valueType, member.value);
        if (idx) {
            parts.body += ", ";
        }
        parts.body += "{" + val_str + ", \"" + member.name + "\"}";
        const std::string defAttr =
            members[idx].element->attr != nullptr ? cppMemberDefinitionAttrPrefix(m_ectx.m_services.attrs(), *members[idx].element->attr) : std::string();
        appendStaticConstDefinition(defs, defAttr, enum_qualified, enum_qualified, member.name, val_str + ", " + std::to_string(idx));
    }
    parts.body += "};\n";
    parts.body += frame.close;
    parts.trailing += defs;
    parts.nameOffset = frame.nameOffset;
    parts.ok = true;
    return parts;
}

void DeclEmitter::emitEnumDecl(std::string_view enum_trust, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx, MapperRange typeNameRange,
                               std::string_view attributePrefix) {
    const CppDefName name =
        withInternalTypeSuffix(makeTopLevelDefName(enum_trust, m_ectx.m_output.qualifiedCppName(enum_trust)), m_ectx.cppFactsView(), enum_id);
    const StructEmitParts parts = buildEnumDecl(name, dict, enum_id, output_idx, attributePrefix, /*mapNames=*/true);
    if (!parts.ok) {
        return;
    }
    const auto* ed = m_ectx.m_services.readTypes().store().getTypeDataAs<EnumTypeData>(enum_id);
    const std::string emittedName = (ed != nullptr && !ed->cppName.empty()) ? ed->cppName : name.self;
    // Маппинг имени типа: оффсет — сразу после "enum "/"struct " (из каркаса).
    if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, typeNameRange, parts.nameOffset, enum_trust, emittedName);
    }
    m_ectx.appendTo(output_idx, parts.body + parts.trailing);
}

// Вложенные типы тела класса (`:Type ::= …;`): истинное вложение C++ — тип определяется ВНУТРИ тела
// владельца (hoist), адрес `Owner::Type` совпадает и в Trust, и в C++. `:Enum`/`:Variant` поддержаны;
// record/класс — явная диагностика (не тихий пропуск). Владелец-ШАБЛОН (`Box<T>::Type`) поддержан:
// out-of-class определения членов вложенного типа получают `template <...>`-префикс и полную
// квалификацию `Box<T>::Type::` (см. ниже).
NestedTypeEmit DeclEmitter::buildNestedTypes(const RecordDecl& rec, MapperFile output_idx, const NestedOwnerContext* owner) {
    NestedTypeEmit result;
    if (!rec.body()) {
        return result;
    }
    const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
        return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
    };
    // Контекст владельца: из override (рекурсия вложенного record) либо выводится из самого record.
    // Владелец-ШАБЛОН: адрес `Box<T>::Type` требует АРГУМЕНТОВ, а out-of-class определения членов
    // вложенного типа — `template <...>`-шапки (тем же кодеком `cppTemplateParams`, что и владелец).
    bool ownerIsTemplate = false;
    std::string ownerTemplateHeader;
    std::string ownerQualified;
    if (owner != nullptr) {
        ownerQualified = owner->qualified;
        ownerIsTemplate = owner->isTemplate;
        ownerTemplateHeader = owner->templateHeader;
    } else {
        std::string ownerCpp = utils::cppDeclName(rec.text());
        // Файл-приватный (`__::`) владелец получает модуль-уникальный суффикс — ТА ЖЕ формула, что у
        // его объявления (`emitRecordDecl`): иначе out-of-class определения вложенных типов
        // (`const A::Type A::Type::X`) разошлись бы с объявлением `struct A__<enc> { struct Type … };`.
        if (rec.isFilePrivate() || (rec.resolvedTypeId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isFilePrivate(rec.resolvedTypeId))) {
            ownerCpp += m_ectx.internalNameSuffix(m_ectx.m_output.currentModule);
        } else if (rec.visibility == AstNodeBase::Visibility::Protected ||
                   (rec.resolvedTypeId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isProtected(rec.resolvedTypeId))) {
            ownerCpp += m_ectx.internalProtectedNameSuffix(m_ectx.m_output.currentModule);
        }
        ownerIsTemplate = hasTemplateParams(rec.m_templateParams);
        const CppTemplateParams tpl = ownerIsTemplate ? cppTemplateParams(rec.m_templateParams, valueTypeCpp) : CppTemplateParams{};
        std::string ownerArgs;
        if (ownerIsTemplate) {
            ownerTemplateHeader = tpl.header + templateRequiresClause(rec.m_templateParams, rec.range()) + "\n";
            ownerArgs = "<";
            for (std::size_t i = 0; i < tpl.names.size(); ++i) {
                if (i != 0) {
                    ownerArgs += ", ";
                }
                ownerArgs += tpl.names[i];
                if (i < tpl.packs.size() && tpl.packs[i]) {
                    ownerArgs += "...";
                }
            }
            ownerArgs += ">";
        }
        // Полное C++-имя владельца (с namespace-сегментами и аргументами шаблона): для out-of-class
        // кода, эмитируемого ПОСЛЕ владельца (или в ХВОСТ, глобально) — `ns::Owner<T>::Type`.
        ownerQualified = m_ectx.m_output.qualifiedCppName(ownerCpp) + ownerArgs;
    }
    for (const AstNodePtr& member : *rec.body()) {
        if (!member || member->kind() != ParserToken::Kind::TypeDecl) {
            continue;
        }
        const Binary& def = *member->as<Binary>();
        const AstNodeBase* right = def.m_right.get();
        const AstNodeBase* left = def.m_left.get();
        const auto* ident = (left != nullptr) ? left->as<IdentName>() : nullptr;
        const TypeId typeId = (ident != nullptr) ? ident->resolvedTypeId : INVALID_TYPE_ID;
        if (right == nullptr || left == nullptr || typeId == INVALID_TYPE_ID) {
            continue; // диагностику уже выдала семантика
        }
        const std::string typeShort = utils::cppDeclName(requiredText(*left));
        CppDefName name;
        name.header = typeShort;                            // определение — ВНУТРИ тела владельца (hoist)
        name.self = typeShort;                              // injected-имя внутри определения
        name.qualified = ownerQualified + "::" + typeShort; // out-of-class определения членов
        name.display = std::string(rec.text()) + "::" + std::string(requiredText(*left));
        // Вложенный АЛИАС (`:Type ::= <T>;` — номинал / `:Type ::- <T>;` — синоним): C++ `using`
        // внутри тела владельца, адрес `Owner::Type` совпадает. Out-of-class членов у алиаса нет.
        if (right->kind() == ParserToken::Kind::TypeName || right->kind() == ParserToken::Kind::Ident) {
            const std::optional<std::string> aliasBase = resolveAliasBaseCpp(*right);
            if (!aliasBase) {
                continue; // диагностика выдана
            }
            std::string line = "    using " + typeShort + " = ";
            if (def.isTypeAlias()) {
                line += *aliasBase;
            } else {
                m_driver.m_includes.recordRequiredInclude("@trust/nominal.hpp");
                line += "trust::Nominal<struct " + typeShort + "_tag, " + *aliasBase + ">";
            }
            line += ";\n";
            result.bodies.push_back(std::move(line));
            continue;
        }
        // Вложенный record/класс (`:Type ::= :Base{ … };`): истинное вложение C++ —
        // `struct Owner { struct Type { … }; }`. Тело собирается в буфер (capture); out-of-class
        // член-определения — с квалификацией `Owner[<T>]::Type::`.
        if (right->kind() == ParserToken::Kind::StructDecl) {
            const auto& nrec = static_cast<const RecordDecl&>(*right);
            if (nrec.resolvedTypeId == INVALID_TYPE_ID) {
                continue; // диагностику уже выдала семантика
            }
            if (hasTemplateParams(nrec.m_templateParams)) {
                FAULT("nested templated record is not supported yet");
                continue;
            }
            StructEmitParts recParts =
                buildNestedRecord(nrec, nrec.resolvedTypeId, typeShort, name.qualified, ownerIsTemplate, ownerTemplateHeader, output_idx);
            if (!recParts.ok) {
                continue;
            }
            result.bodies.push_back(std::move(recParts.body));
            result.trailing += std::move(recParts.trailing);
            continue;
        }
        if (right->kind() != ParserToken::Kind::DictLiteral) {
            FAULT("nested type declaration is not supported in code generation");
            continue;
        }
        const auto& dict = static_cast<const DictLiteralNode&>(*right);
        StructEmitParts parts;
        switch (enumVariantDeclKindOf(dict)) {
        case EnumVariantDeclKind::Enum:
            parts = buildEnumDecl(name, dict, typeId, output_idx, /*attributePrefix=*/{}, /*mapNames=*/false);
            break;
        case EnumVariantDeclKind::Variant:
            parts = buildVariantStruct(name, dict, typeId, output_idx, /*attributePrefix=*/{}, /*mapNames=*/false);
            break;
        default:
            FAULT("nested type declaration is not supported in code generation");
            continue;
        }
        if (!parts.ok) {
            continue;
        }
        // body → в НАЧАЛО тела владельца (полный тип виден полям/возвратам); trailing (out-of-class
        // определения членов) → ПОСЛЕ владельца. Для владельца-ШАБЛОНА каждый out-of-class член
        // получает `template <...>`-префикс (иначе невалидный C++).
        result.bodies.push_back(std::move(parts.body));
        if (ownerIsTemplate) {
            result.trailing += prefixEachLine(parts.trailing, ownerTemplateHeader);
        } else {
            result.trailing += parts.trailing;
        }
    }
    return result;
}

// Определение ВЛОЖЕННОГО record/класса как части эмиссии владельца. Тело строится в буфер
// (`beginOutputCapture`) — вставляется в тело владельца (hoist); out-of-class член-определения
// (методы при выносе, nested-of-nested) идут в `trailing` с квалификацией `Owner[<T>]::Type::`.
// Mapping подавляется (offsets от длины ТЕЛА владельца неприменимы).
DeclEmitter::StructEmitParts DeclEmitter::buildNestedRecord(const RecordDecl& nrec, TypeId nid, std::string_view nestedShort, std::string_view nestedQualified,
                                                            bool outerIsTemplate, std::string_view outerTemplateHeader, MapperFile output_idx) {
    StructEmitParts parts;
    const TypeStore& store = m_ectx.m_services.readTypes().store();
    const std::vector<TupleElementData>* fields = store.fieldsOf(nid);
    if (fields == nullptr) {
        FAULT("record '{}' has no member data", nrec.text());
        return parts;
    }
    // C++-имена типов полей (инклуды записывает emitTypeName). Ключ — `DeclId` объявления поля.
    std::vector<CppClassSpec::CppFieldSpec> fieldSpecs;
    fieldSpecs.reserve(fields->size());
    for (const auto& f : *fields) {
        auto tn = m_driver.m_names.emitTypeName(f.type);
        if (!tn) {
            FAULT("unable to generate C++ type for field '{}' of nested record '{}'", f.name, nrec.text());
            return parts;
        }
        fieldSpecs.push_back(CppClassSpec::CppFieldSpec{f.declId, std::move(*tn), f.name});
    }
    // Базовые классы вложенного record (для Class с наследованием).
    std::vector<CppBase> baseCpp;
    for (const BaseClass& b : store.basesOf(nid)) {
        auto bn = m_driver.m_names.resolveCppTypeId(b.type);
        baseCpp.push_back(CppBase{std::move(bn.first), b.access, /*omitAccessKeyword=*/false, b.isVirtual});
    }
    // Вложенные типы САМОГО вложенного record (рекурсия): контекст владельца — сам вложенный record.
    NestedOwnerContext innerCtx{std::string(nestedQualified), outerIsTemplate, std::string(outerTemplateHeader)};
    NestedTypeEmit inner = buildNestedTypes(nrec, output_idx, &innerCtx);
    const bool nestedHasInner = !inner.bodies.empty();
    // Методы выносятся out-of-line ТОЛЬКО если вложенный record не внутри C++-шаблона (иначе шапка
    // `template<...>` обязательна — проще держать тела в заголовке) и у него есть свои вложенные типы.
    const bool methodOutOfLine = nestedHasInner && !outerIsTemplate;

    CppClassSpec spec;
    spec.keyword = "struct";
    spec.className = std::string(nestedShort);
    spec.bases = std::move(baseCpp);
    spec.recordIsTemplate = outerIsTemplate; // внутри C++-шаблона — тела методов в заголовке
    spec.isFinal = nrec.has_attr(m_ectx.m_services.attrs(), attr::Final);
    spec.ownerTrustName = nrec.text();
    spec.members = *nrec.body();
    spec.fields = std::move(fieldSpecs);
    spec.podStruct = store.isStructType(nid);
    spec.bodiesOutOfLine = methodOutOfLine;
    spec.nestedTypeBodies = std::move(inner.bodies);

    m_ectx.m_services.source().suppressMapping();
    {
        std::string body;
        m_ectx.beginOutputCapture(output_idx, body);
        emitCppClass(spec, output_idx);
        m_ectx.endOutputCapture();
        parts.body = std::move(body);
    }
    m_ectx.m_services.source().resumeMapping();

    std::string trailing = std::move(inner.trailing);
    if (methodOutOfLine && !m_ectx.m_mode.forwardDeclOnly) {
        std::string methodText;
        m_ectx.m_services.source().suppressMapping();
        m_ectx.beginOutputCapture(output_idx, methodText);
        emitOutOfLineMethods(*nrec.body(), nestedQualified, /*recordIsTemplate=*/false);
        m_ectx.endOutputCapture();
        m_ectx.m_services.source().resumeMapping();
        trailing = methodText + trailing;
    }
    parts.trailing = std::move(trailing);
    parts.ok = true;
    return parts;
}

// Эмиссия Variant-типа (значение-обёртка): `struct c_V : trust::Variant<c_V, Alts...> { ... }`.
// Член-альтернатива → своя альтернатива (payload-тип; bare → unit `trust::None`); член-константа остаётся
// константой уровня типа И даёт альтернативу своего типа (count сохраняется).
DeclEmitter::StructEmitParts DeclEmitter::buildVariantStruct(const CppDefName& name, const DictLiteralNode& dict, TypeId variant_id, MapperFile output_idx,
                                                             std::string_view attributePrefix, bool mapNames) {
    StructEmitParts parts;
    const std::string& vcpp = name.self;
    const std::string& vqualified = name.qualified;
    const auto* vd = m_ectx.m_services.readTypes().store().getTypeDataAs<VariantTypeData>(variant_id);
    if (!vd) {
        FAULT("variant '{}' has no member data", name.display);
        return parts;
    }

    m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");

    // Один именованный контейнер записей ([fact.no-ordinal-coupling]): член формы (реестр) + его C++-тип АЛЬТЕРНАТИВЫ +
    // элемент AST, найденный по ИМЕНИ члена.
    struct MemberEmit {
        const VariantMemberData* member;
        std::string cppType; // тип альтернативы (= тип значения у члена-константы); у альтернативы — payload/bare
        const DictElement* element;
    };
    std::vector<std::string> memberNames;
    memberNames.reserve(vd->members.size());
    for (const VariantMemberData& member : vd->members) {
        memberNames.push_back(member.name);
    }
    const std::vector<DictElement> elements = enumVariantRegistryOrder(dict, memberNames);
    std::vector<MemberEmit> members;
    members.reserve(vd->members.size());
    for (std::size_t i = 0; i < vd->members.size(); ++i) {
        const VariantMemberData& member = vd->members[i];
        const DictElement* element = &elements[i];
        std::string cppType;
        if (member.alternative && member.type == INVALID_TYPE_ID) {
            // bare-альтернатива: payload НЕТ -> тип payload = unit `trust::None` (языковой `:None`),
            // НЕ std::monostate (STL-деталь не утекает в генерируемый тип). Единственное представление
            // «нет значения»; различает bare-альтернативы по индексу std::variant.
            m_driver.m_includes.recordRequiredInclude("@trust/none.hpp");
            cppType = "trust::None";
        } else {
            // Тип альтернативы (в т.ч. Tuple-кортеж) рендерит emitTypeName: он же записывает
            // рантайм-заголовок (`#include <tuple>`/`@trust/variant.hpp` и т.п.).
            auto cpp = m_driver.m_names.emitTypeName(member.type);
            if (!cpp) {
                FAULT("unable to generate C++ type for variant '{}' member '{}'", name.display, member.name);
                return StructEmitParts{};
            }
            cppType = std::move(*cpp);
        }
        members.push_back(MemberEmit{&member, std::move(cppType), element});
    }

    // Каркас — единый `cppClassFrame`. Носитель значения (CRTP) хранит std::variant<Alts...>;
    // базис печатается без спецификатора доступа (как trust::Enum у enum).
    std::string baseCls = "trust::Variant<" + vcpp;
    for (const MemberEmit& m : members) {
        baseCls += ", " + m.cppType;
    }
    baseCls += ">";
    const CppClassFrame frame =
        cppClassFrame("struct", "", {}, attributePrefix, name.header, {CppBase{baseCls, Visibility::Public, /*omitAccessKeyword=*/true}});
    parts.body = frame.open;
    parts.body += "    using Base = " + baseCls + ";\n";
    parts.body += "    using Variant = Base::Storage;\n";
    // Константы-члены уровня типа (альтернативы значения константами НЕ являются) — единый helper с Enum.
    for (const MemberEmit& m : members) {
        if (!m.member->alternative) {
            emitStaticConstMember(parts.body, output_idx, m.cppType, m.member->name, *m.element, mapNames);
        }
    }
    parts.body += "    static constexpr int count() { return static_cast<int>(std::variant_size_v<Variant>); }\n";
    // Таблица имён альтернатив (для печати значения: имя по индексу активной альтернативы).
    parts.body += "    static inline const char* const kMemberNames[" + std::to_string(members.size()) + "] = {";
    for (size_t i = 0; i < members.size(); ++i) {
        if (i) {
            parts.body += ", ";
        }
        parts.body += "\"" + members[i].member->name + "\"";
    }
    parts.body += "};\n";
    parts.body += frame.close;
    parts.nameOffset = frame.nameOffset;

    // out-of-class определения — ТОЛЬКО для констант-членов: значение из РЕЕСТРА (единственный владелец,
    // [fact.owner]); AST-элемент нужен лишь для attr/range и диагностики «нелитеральное значение не реализовано».
    // Формат — единый memberValueCpp.
    for (size_t i = 0; i < members.size(); ++i) {
        if (members[i].member->alternative) {
            continue;
        }
        // Единый разбор значения члена с common-helper'ом Enum (диагностика «не реализовано»).
        const AstNodeBase* valNode = nullptr;
        if (!resolveEnumVariantMemberValue(m_ectx, *members[i].element, "variant", name.display, valNode)) {
            return StructEmitParts{};
        }
        const std::string& rawValue = members[i].member->value;
        std::string val_str =
            rawValue.empty() ? std::to_string(i) : memberValueCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), members[i].member->type, rawValue);
        appendStaticConstDefinition(parts.trailing,
                                    members[i].element->attr != nullptr ? cppMemberDefinitionAttrPrefix(m_ectx.m_services.attrs(), *members[i].element->attr)
                                                                        : std::string(),
                                    members[i].cppType, vqualified, members[i].member->name, val_str);
    }
    parts.ok = true;
    return parts;
}

void DeclEmitter::emitVariantStruct(std::string_view variant_trust, const DictLiteralNode& dict, TypeId variant_id, MapperFile output_idx,
                                    MapperRange typeNameRange, std::string_view attributePrefix) {
    const CppDefName name =
        withInternalTypeSuffix(makeTopLevelDefName(variant_trust, m_ectx.m_output.qualifiedCppName(variant_trust)), m_ectx.cppFactsView(), variant_id);
    const StructEmitParts parts = buildVariantStruct(name, dict, variant_id, output_idx, attributePrefix, /*mapNames=*/true);
    if (!parts.ok) {
        return;
    }
    // Маппинг имени типа: оффсет из каркаса (сразу после "struct ").
    if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, typeNameRange, parts.nameOffset, variant_trust, name.self);
    }
    m_ectx.appendTo(output_idx, parts.body + parts.trailing);
}

// Декларация `static const <memberCpp> c_NAME;` члена Enum/Variant + name-маппинг (тип/имя — из
// реестра, диапазон — из AST-элемента того же порядка).
void DeclEmitter::emitStaticConstMember(std::string& out, MapperFile output_idx, std::string_view memberCpp, std::string_view trustName,
                                        const DictElement& element, bool mapName) {
    const std::string cname = utils::cppDeclName(trustName);
    // Атрибуты члена (deprecated/maybe_unused/unused/visibility/aligned/section) — перед
    // `static const` (валидная позиция C++-атрибутов для static data member).
    if (element.attr != nullptr) {
    }
    const std::string memberAttrs = element.attr != nullptr ? cppMemberAttrPrefix(m_ectx.m_services.attrs(), *element.attr) : std::string();
    out += "    " + memberAttrs + "static const ";
    out += memberCpp;
    out += " ";
    const auto nameOff = static_cast<uint32_t>(out.size());
    out += cname;
    out += ";\n";
    if (mapName && m_ectx.m_services.source().mappingActive() && !element.range.begin.isInvalid()) {
        mapDeclaredName(output_idx, element.range, nameOff, trustName, cname);
    }
}

// Эмиссия пользовательского Record-типа (Struct/Class): единый `struct Name [: public Base...] {
// поля; методы };`. Struct (Group::kStructs) дополнительно получает static_assert POD; Class
// (Group::kClassDefs) - нет (виртуальные/наследование допустимы). Все члены публичные.
void DeclEmitter::emitRecordDecl(const RecordDecl& rec, TypeId rec_id, MapperFile output_idx, MapperRange typeNameRange) {
    const bool specialization = rec.isSpecialization();
    const std::string qualifiedRecName = [&]() {
        if (rec_id != INVALID_TYPE_ID) {
            const std::string_view ns = m_ectx.m_services.readTypes().store().namespacePath(rec_id);
            if (!ns.empty()) {
                return std::string(ns) + "::" + std::string(utils::shortNameOf(std::string_view(rec.text())));
            }
        }
        return std::string(rec.text());
    }();
    const std::string recordNamespacePath(utils::namespacePathOf(qualifiedRecName));
    const bool wrapInNamespace = !recordNamespacePath.empty() && m_ectx.m_output.namespaceStack.empty();
    if (wrapInNamespace) {
        m_ectx.appendTo(output_idx, "namespace " + namespaceCppPath(m_ectx.m_services.readTypes(), recordNamespacePath) + " {\n");
    }
    struct NamespaceCloseGuard {
        CppEmitContext* ectx = nullptr;
        MapperFile out{};
        bool active = false;
        ~NamespaceCloseGuard() {
            if (active && ectx != nullptr) {
                ectx->appendTo(out, "}\n");
            }
        }
    } namespaceGuard{wrapInNamespace ? &m_ectx : nullptr, output_idx, wrapInNamespace};
    std::string rec_cpp = utils::cppDeclName(rec.text());
    // Файл-приватный (`__::`) тип — модуль-уникальный суффикс C++-имени (единая формула с
    // `TypeCppFactsView::internalTypeSuffix`): иначе одноимённые приватные типы двух модулей
    // столкнулись бы при их агрегации в один TU. Признак — факт регистрации типа
    // (`isFilePrivate(TypeId)`), а не видимость AST-узла: `__::`-область изолирует объявление,
    // но у самого узла типа visibility может оставаться публичной.
    if (rec.isFilePrivate() || m_ectx.m_services.readTypes().store().isFilePrivate(rec_id)) {
        rec_cpp += m_ectx.internalNameSuffix(m_ectx.m_output.currentModule);
    } else if (rec.visibility == AstNodeBase::Visibility::Protected || m_ectx.m_services.readTypes().store().isProtected(rec_id)) {
        rec_cpp += m_ectx.internalProtectedNameSuffix(m_ectx.m_output.currentModule);
    }
    // Явная специализация: `template <> struct c_Box<int32_t> { … };` — шапка БЕЗ параметров,
    // имя типа — первичный шаблон + аргументы-паттерны в `<>`.
    if (specialization) {
        std::string specArgs;
        const auto& specPatternArgs = *rec.specializationArgs();
        for (std::size_t i = 0; i < specPatternArgs.size(); ++i) {
            if (i != 0) {
                specArgs += ", ";
            }
            const std::optional<std::string> cpp = m_driver.m_names.emitTypeNameForNode(specPatternArgs[i].get());
            if (!cpp.has_value()) {
                return; // диагностику выдал TypeNameResolver (без дубля)
            }
            specArgs += *cpp;
        }
        rec_cpp += "<" + specArgs + ">";
    }

    // Пользовательский шаблон-класс (`<T> :Box ::= :Class{...}`): заголовок
    // `template <typename T, ...>` и активные имена параметров на время эмиссии членов
    // (аннотации `: T` рендерятся как `T`; см. TypeNameResolver::emitTypeNameForNode).
    // Источник параметров — объявление (единый helper с функциями и обёртками нативных классов);
    // реестр хранит те же имена, поэтому `:T` и шапка совпадают.
    const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
        return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
    };
    const CppTemplateParams tpl = specialization ? CppTemplateParams{} : cppTemplateParams(rec.m_templateParams, valueTypeCpp);
    const std::vector<std::string>& paramNames = tpl.names;
    const std::string tplRequires = specialization ? std::string() : templateRequiresClause(rec.m_templateParams, rec.range());
    const std::string tplHeader = specialization ? std::string("template <>\n") : (tpl.header.empty() ? std::string() : tpl.header + tplRequires + "\n");

    // Предварительное объявление (все члены - forward): C++ - incomplete type `struct c_Name;`
    // (полное определение будет в другом месте). Полное определение - ниже.
    const std::string recAttrs = cppTypeAttrPrefix(m_ectx.m_services.attrs(), rec);
    if (!rec.hasBody()) {
        // "struct " — тот же текст-префикс используется и для эмиссии, и для offset имени (source-map).
        const std::string_view structKeyword = "struct ";
        const std::string fwd = tplHeader + std::string(structKeyword) + recAttrs + rec_cpp + ";\n";
        m_ectx.appendTo(output_idx, fwd);
        if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
            mapDeclaredName(output_idx, typeNameRange, static_cast<uint32_t>(tplHeader.size() + structKeyword.size() + recAttrs.size()), rec.text(), rec_cpp);
        }
        return;
    }

    const std::vector<TupleElementData>* fields = m_ectx.m_services.readTypes().store().fieldsOf(rec_id);
    if (fields == nullptr) {
        FAULT("record '{}' has no member data", rec.text());
        return;
    }
    const bool isPod = m_ectx.m_services.readTypes().store().isStructType(rec_id);
    const bool recordIsTemplate = !paramNames.empty();

    // C++-имена типов полей (инклуды записывает emitTypeName). Тип поля - QualType:
    // квалификатор `const` объявленного поля уже сохранён семантикой. Ключ записи — `DeclId`
    // объявления поля (связь с членом AST по ключу, не по индексу; [fact.no-ordinal-coupling]).
    std::vector<CppClassSpec::CppFieldSpec> fieldSpecs;
    fieldSpecs.reserve(fields->size());
    for (const auto& f : *fields) {
        auto tn = m_driver.m_names.emitTypeName(f.type);
        if (!tn) {
            FAULT("unable to generate C++ type for field '{}' of record '{}'", f.name, rec.text());
            return;
        }
        fieldSpecs.push_back(CppClassSpec::CppFieldSpec{f.declId, std::move(*tn), f.name});
    }
    // Базовые классы: C++-имена + вариант наследования (абстрактные маркеры `:Struct`/`:Class`
    // семантика в baseClasses не кладёт). Дефолт record-типа (C++ `struct`) — public.
    std::vector<CppBase> baseCpp;
    for (const BaseClass& b : m_ectx.m_services.readTypes().store().basesOf(rec_id)) {
        auto bn = m_driver.m_names.resolveCppTypeId(b.type);
        baseCpp.push_back(CppBase{std::move(bn.first), b.access, /*omitAccessKeyword=*/false, b.isVirtual});
    }
    if (rec.has_attr(m_ectx.m_services.attrs(), attr::EnableSharedFromThis)) {
        m_driver.m_includes.recordRequiredInclude("#include <memory>");
        std::string selfCpp = rec_cpp;
        if (!paramNames.empty()) {
            selfCpp += "<";
            for (std::size_t i = 0; i < paramNames.size(); ++i) {
                if (i) {
                    selfCpp += ", ";
                }
                selfCpp += paramNames[i];
            }
            selfCpp += ">";
        }
        baseCpp.push_back(CppBase{"std::enable_shared_from_this<" + selfCpp + ">", Visibility::Public, /*omitAccessKeyword=*/false, /*isVirtual=*/false});
    }

    // Активные имена типовых параметров - на время эмиссии членов (RAII: снимаются на ЛЮБОМ
    // выходе, не затирая объемлющий контекст).
    std::optional<ActiveTemplateParamsGuard> templateGuard;
    if (!paramNames.empty()) {
        templateGuard.emplace(m_ectx, paramNames);
    }

    // Каркас + члены — ЕДИНЫЙ генератор (`emitCppClass`): без namespace-сегментов (пользовательский
    // тип живёт в области имён программиста, не в C++-имени). Поля берутся из РЕЕСТРА (порядок
    // объявления), обход членов — в порядке AST; секции доступа печатает генератор.
    CppClassSpec spec;
    spec.keyword = "struct";
    spec.templateHeader = tplHeader;
    spec.attributePrefix = recAttrs;
    spec.className = rec_cpp;
    spec.bases = std::move(baseCpp);
    spec.recordIsTemplate = recordIsTemplate;
    spec.isFinal = rec.has_attr(m_ectx.m_services.attrs(), attr::Final);
    spec.ownerTrustName = rec.text();
    spec.members = *rec.body();
    spec.fields = std::move(fieldSpecs);
    spec.podStruct = isPod;
    // POD-проверка - только для КОНКРЕТНЫХ Struct (не для шаблона: static_assert над шаблоном
    // невыразим/зависит от T). Для Struct-шаблонов assert эмитится на инстанциациях.
    if (isPod && paramNames.empty()) {
        // `std::is_trivial_v`/`std::is_standard_layout_v` — variable templates, C++17; гейт стандарта.
        m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
        spec.trailer = podAssertText(rec_cpp, rec.text()) + "\n";
    }
    spec.typeNameRange = typeNameRange;
    // Вложенные типы тела (`:Type ::= ...;`) — истинное вложение C++ (см. buildNestedTypes):
    // ОПРЕДЕЛЕНИЕ типа вставляется в начало тела владельца (hoist — полный тип виден полям/возвратам
    // независимо от порядка), out-of-class определения членов, helper и `std::formatter` эмитятся
    // ПОСЛЕ класса. Методы владельца при наличии вложенных типов выносятся out-of-line.
    NestedTypeEmit nestedEmit = buildNestedTypes(rec, output_idx);
    const bool hasNested = !nestedEmit.bodies.empty();
    if (hasNested) {
        spec.bodiesOutOfLine = true;
        spec.nestedTypeBodies = std::move(nestedEmit.bodies);
    }
    emitCppClass(spec, output_idx);
    // Автоспециализация импортированного нативного шаблона `std::hash<T>` для trust-класса с
    // контрактным `hash(): UInt64` (const): делает `std::unordered_map<K,V>`/`OrderedMap<K,V>`
    // с дефолтным `Hash = std::hash<K>` работоспособными без ручной C++-специализации.
    if (!recordIsTemplate && !specialization && rec_id != INVALID_TYPE_ID && m_ectx.m_services.readTypes().annotations().hasHashContract(rec_id)) {
        m_driver.m_includes.recordRequiredInclude("#include <functional>");
        const std::string hashTarget =
            recordNamespacePath.empty() ? rec_cpp : namespaceCppPath(m_ectx.m_services.readTypes(), recordNamespacePath) + "::" + rec_cpp;
        const std::string spec = "namespace std {\ntemplate <> struct hash<" + hashTarget + "> {\n    std::size_t operator()(const " + hashTarget +
                                 "& value) const { return static_cast<std::size_t>(value.hash()); }\n};\n} // namespace std\n";
        // Специализация std::hash обязана быть на глобальном уровне: из namespace-блока/обёртки
        // уходит в postlude (flush на выходе на глобальный уровень).
        if (wrapInNamespace || !m_ectx.m_output.namespaceStack.empty()) {
            m_ectx.m_services.source().outputPostlude(output_idx, spec);
        } else {
            m_ectx.appendTo(output_idx, spec);
        }
    }
    if (hasNested) {
        // Out-of-class код (определения членов вложенного типа) и тела методов владельца обязаны
        // стоять ПОСЛЕ класса. Если владелец НЕ на глобальном C++-уровне (внутри `namespace` или
        // anonymous-`namespace`), out-of-class код уходит в ХВОСТ (postlude), сбрасываемый в тело при
        // выходе на глобальный уровень (`flushPostlude`).
        const bool needsPostlude = !m_ectx.m_output.namespaceStack.empty();
        if (needsPostlude) {
            m_ectx.m_services.source().outputPostlude(output_idx, nestedEmit.trailing);
            if (!m_ectx.m_mode.forwardDeclOnly) {
                const std::string ownerQualified = m_ectx.m_output.qualifiedCppName(rec_cpp);
                PostludeEmitGuard postludeGuard(m_ectx, output_idx);
                // Хвост лежит за телом файла: source-map (offsets от длины ТЕЛА) неприменим — подавляем
                // маппинг для этих тел (hover/навигация теряются, корректность C++ не страдает).
                m_ectx.m_services.source().suppressMapping();
                emitOutOfLineMethods(*rec.body(), ownerQualified, recordIsTemplate);
                m_ectx.m_services.source().resumeMapping();
            }
        } else {
            m_ectx.appendTo(output_idx, nestedEmit.trailing);
            // Тела методов — ПОСЛЕ определения вложенного типа. В header-проходе публикуемого типа
            // out-of-line определения эмитит `emitPublishedRecordMembers`.
            if (!m_ectx.m_mode.forwardDeclOnly) {
                emitOutOfLineMethods(*rec.body(), rec_cpp, recordIsTemplate);
            }
        }
    }

    // Не опубликованный заголовком record (single-file/`.cppt`): определение статических данных
    // эмитится здесь; для опубликованного — `emitPublishedRecordMembers`.
    if (!m_ectx.m_mode.forwardDeclOnly && rec_id != INVALID_TYPE_ID) {
        emitNativeStaticDataMembers(*rec.body(), rec_id, rec.m_templateParams, output_idx);
    }

    // Рантайм-дескриптор типа: методы (полей нет) для динамических `<~`/`<~~>`.
    // Header-pass публикуемого типа несёт дескриптор (интерфейс модуля пригоден для клиента);
    // реализация эмитит части строго по планам HIR (`RuntimeMetadataNeed`) — zero-cost иначе.
    const bool headerPass = m_ectx.m_mode.forwardDeclOnly;
    const bool capabilityEnabled = m_ectx.m_behavioral.runtimeTypeInfo || m_ectx.m_behavioral.methodTables || m_ectx.m_behavioral.reflection;
    const bool implementationNeeded = headerPass || anyRuntimeMetadataNeed(m_driver.runtimeMetadataNeed());
    if (recordIsTemplate || rec_id == INVALID_TYPE_ID || !capabilityEnabled || !implementationNeeded) {
        return; // специализация без собственного TypeId не имеет рантайм-дескриптора
    }
    const std::string decl = headerPass ? "inline const " : "static const ";
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const auto runtimeId = [&](TypeId id) { return m_driver.m_names.toRuntimeType(QualType::fromTypeId(id)).getTypeId(); };
    const TypeId self = runtimeId(rec_id);
    // Префикс `u_` зарезервирован кодеком (любое пользовательское `u_...`-имя экранируется),
    // поэтому сгенерированный uid не пересекается с C++-именами пользователя.
    const std::string uid = std::format("u_rt_{:x}", self.raw());
    // Methods нужны только реальной runtime-интерфейсной проверке (или header-интерфейсу).
    const bool emitMethods =
        m_ectx.m_behavioral.methodTables && (headerPass || hasRuntimeMetadataNeed(m_driver.runtimeMetadataNeed(), RuntimeMetadataNeed::kMethods));
    const bool emitName = m_ectx.m_behavioral.reflection && (headerPass || hasRuntimeMetadataNeed(m_driver.runtimeMetadataNeed(), RuntimeMetadataNeed::kNames));
    const std::vector<MemberRequirementTag> methods =
        emitMethods ? memberRequirementsOfPattern(reg, rec_id, BoundRelation::kIfaceLoose) : std::vector<MemberRequirementTag>{};

    // Полнота дескриптора: невалидный тип члена/базы (напр. требования ПЕРВИЧНОГО шаблона у полной
    // специализации) невыразим в рантайм-идентификаторе (`toRuntimeType` не должен получить тип 0) —
    // дескриптор такого типа не эмитируем (без частичных/повреждённых таблиц).
    for (const MemberRequirementTag& req : methods) {
        if (req.kind != MemberRequirementKind::kMethod) {
            continue;
        }
        const auto* fn = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(req.type));
        if (fn == nullptr || !fn->returnType.isValid()) {
            return;
        }
        for (const TypeId param : fn->paramTypes) {
            if (!param.isValid()) {
                return;
            }
        }
    }
    for (const BaseClass& base : reg.store().basesOf(rec_id)) {
        if (!base.type.isValid()) {
            return;
        }
    }

    m_driver.m_includes.recordRequiredInclude("@trust/type_info.hpp");
    std::string rt;
    std::vector<std::string> methodInits;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        const MemberRequirementTag& req = methods[i];
        if (req.kind != MemberRequirementKind::kMethod) {
            continue;
        }
        const auto* fn = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(req.type));
        EXPECT(fn != nullptr && "runtime method requirement must carry a function type");
        const std::string paramsName = uid + "_p_" + std::to_string(i);
        if (!fn->paramTypes.empty()) {
            rt += decl + "trust::TypeId " + paramsName + "[] = {";
            for (std::size_t p = 0; p < fn->paramTypes.size(); ++p) {
                if (p != 0) {
                    rt += ", ";
                }
                rt += runtimeTypeIdLiteral(runtimeId(fn->paramTypes[p]));
            }
            rt += "};\n";
        }
        methodInits.push_back(std::format("{{\"{}\", {}, {}, {}, {}, {}}}", req.name, req.isConst ? "true" : "false", req.isStatic ? "true" : "false",
                                          fn->paramTypes.empty() ? "nullptr" : paramsName, fn->paramTypes.size(),
                                          runtimeTypeIdLiteral(runtimeId(fn->returnType))));
    }
    const std::string methodsName = uid + "_m";
    const std::string basesName = uid + "_b";
    std::vector<std::string> baseInits;
    for (const BaseClass& base : reg.store().basesOf(rec_id)) {
        baseInits.push_back(runtimeTypeIdLiteral(runtimeId(base.type)));
    }
    const std::string methodsPtr = methodInits.empty() ? "nullptr" : methodsName;
    if (!methodInits.empty()) {
        rt += decl + "trust::RuntimeMethodInfo " + methodsName + "[] = {\n    " + joinCpp(methodInits, ",\n    ") + "\n};\n";
    }
    const std::string basesPtr = baseInits.empty() ? "nullptr" : basesName;
    if (!baseInits.empty()) {
        rt += decl + "trust::TypeId " + basesName + "[] = {" + joinCpp(baseInits, ", ") + "};\n";
    }
    std::string nameLiteral = "nullptr";
    if (emitName) {
        std::string runtimeName = reg.printer().typeNameOfQualified(rec_id);
        if (reg.store().isFilePrivate(rec_id)) {
            const ModuleIndex module = reg.store().moduleOf(rec_id);
            const ModuleResolver* resolver = m_ectx.m_services.moduleResolver();
            EXPECT(module.isValid() && resolver != nullptr && "file-private runtime type name requires module qualification");
            runtimeName = std::string(resolver->moduleLogicalName(module)) + "::" + runtimeName;
        }
        nameLiteral = "\"" + runtimeName + "\"";
    }
    rt += decl + "trust::RuntimeTypeInfo " + uid + "_i = {" + runtimeTypeIdLiteral(self) + ", " + nameLiteral + ", &typeid(" + rec_cpp + "), " + methodsPtr +
          ", " + std::to_string(methodInits.size()) + ", " + basesPtr + ", " + std::to_string(baseInits.size()) + "};\n";
    rt += decl + "trust::RuntimeTypeRegistration " + uid + "_r{&" + uid + "_i};\n";
    m_ectx.appendTo(output_idx, rt);
}

void DeclEmitter::emitAccessSection(std::string& buffer, MapperFile output_idx, Visibility level, Visibility& current) const {
    if (level == current) {
        return;
    }
    // Спецификатор печатается с НАЧАЛА строки: предыдущий член мог закрыться без '\n'.
    const std::string_view tailSoFar = buffer.empty() ? m_ectx.m_services.source().outputBody(output_idx) : std::string_view(buffer);
    if (!outputAtLineStart(tailSoFar)) {
        buffer += "\n";
    }
    buffer += "  ";
    buffer += visibilityKeyword(level);
    buffer += ":\n";
    current = level;
}

uint32_t DeclEmitter::declaredNameOffset(MapperFile output_idx, std::string_view buffer) const {
    // База — фактический конец вывода минус точка mapStart: буфер сливается порциями
    // (перед каждым методом), поэтому абсолютное смещение от начала `out` недостаточно.
    const auto& src = m_ectx.m_services.source();
    const uint32_t base = static_cast<uint32_t>(src.outputBody(output_idx).size()) - src.mapStackTop().outputBegin.offset();
    return base + static_cast<uint32_t>(buffer.size());
}

void DeclEmitter::flushOutput(MapperFile output_idx, std::string& buffer) const {
    if (!buffer.empty()) {
        m_ectx.appendTo(output_idx, buffer);
        buffer.clear();
    }
}

/// ЕДИНЫЙ генератор C++-класса: каркас, пролог, обход членов в ПОРЯДКЕ ОБЪЯВЛЕНИЯ и секции
/// доступа. Различия Record/обёртки/builtin-класса — в `CppClassSpec` (данные), не в коде.
void DeclEmitter::emitCppClass(const CppClassSpec& spec, MapperFile output_idx) {
    const CppClassFrame frame =
        cppClassFrame(spec.keyword, spec.templateHeader, spec.namespaces, spec.attributePrefix, spec.className, spec.bases, spec.isFinal);
    std::string out = frame.open;
    out += spec.preamble;
    // Старт — Public (C++-default `struct`; у обёртки пролог уже вывел `public:`).
    Visibility currentAccess = Visibility::Public;

    // Вложенные типы: ПОЛНЫЕ определения — В НАЧАЛЕ тела (hoist), чтобы поля/возвраты видели полный
    // тип независимо от порядка объявления члена (для поля forward-декларации НЕДОСТАТОЧНО — C++
    // требует полный тип). Само определение строит `buildNestedTypes`.
    for (const std::string& nestedBody : spec.nestedTypeBodies) {
        out += nestedBody;
    }

    for (const AstNodePtr& member : spec.members) {
        if (!member) {
            continue;
        }
        if (member->kind() == ParserToken::Kind::TypeDecl) {
            continue; // определение вложенного типа вынесено в начало тела (hoist) — см. выше
        }
        if (member->is<VarDecl>()) {
            const auto& vd = *member->as<VarDecl>();
            // Статический член: объявление `static <type> <name>;` в теле; определение — out-of-class
            // (`emitNativeStaticDataMembers`). Имя C++-символа — проекция владельца ([target.facts-owner]/[antipatterns.forbidden]).
            // `@[comptime@]`-статический член — КОМПИЛЯЦИОННАЯ КОНСТАНТА: `static constexpr` со
            // значением inline (C++17: out-of-class определения не требует).
            if (utils::isStaticName(vd.text())) {
                if (!vd.inferredType.isValid()) {
                    EXPECT(false && "static data member type must be materialized by semantic analysis ([backend.no-reanalysis])");
                    continue;
                }
                auto staticType = m_driver.m_names.emitTypeName(vd.inferredType);
                if (!staticType || staticType->empty()) {
                    continue; // диагностика выдана единым принтером типа
                }
                emitAccessSection(out, output_idx, vd.visibility, currentAccess);
                const std::string sname = utils::cppDeclName(utils::shortNameOf(utils::bareName(vd.text())));
                if (vd.has_attr(m_ectx.m_services.attrs(), attr::Comptime)) {
                    const std::string value = vd.m_initializer ? m_driver.renderExprToString(vd.m_initializer.get()) : std::string{};
                    out += "    static constexpr " + *staticType + " " + sname + " = " + value + ";\n";
                } else {
                    out += "    static " + *staticType + " " + sname + ";\n";
                }
                continue;
            }
            // Связь «член AST ↔ поле формы» — по КЛЮЧУ (`DeclId`), не по индексу ([fact.no-ordinal-coupling]).
            const CppClassSpec::CppFieldSpec* fs = nullptr;
            for (const CppClassSpec::CppFieldSpec& cand : spec.fields) {
                if (cand.declId == vd.declId()) {
                    fs = &cand;
                    break;
                }
            }
            EXPECT(fs != nullptr && "class: AST field has no matching form entry (DeclId link)");
            emitAccessSection(out, output_idx, vd.visibility, currentAccess);
            // Поля — `VarDecl`, поэтому их документация приходит тем же путём, что у переменных.
            if (m_ectx.m_behavioral.comments) {
                for (const std::string& line : documentationLines(vd.documentation, /*trailing=*/false)) {
                    out += "    " + line + "\n";
                }
            }
            const std::string& trustName = fs->trustName;
            const std::string cname = utils::cppDeclName(trustName);
            // ISO/GNU-атрибуты поля: префикс типа (deprecated/maybe_unused/no_unique_address/
            // aligned/packed) + gnu::unused после имени декларатора.
            const std::string fieldAttrs = cppFieldAttrPrefix(m_ectx.m_services.attrs(), vd);
            const std::string fieldTrailing = cppTrailingAttrSuffix(m_ectx.m_services.attrs(), vd);
            // `@[mutable@]` на ПОЛЕ → C++ `mutable` (запись из const-метода); поле без пометки не эмитится.
            out += "    " + fieldAttrs + (vd.has_attr(m_ectx.m_services.attrs(), attr::Mutable) ? "mutable " : "") + fs->cppType + " ";
            uint32_t nameOff = 0;
            if (m_ectx.m_services.source().mappingActive() && !vd.range().begin.isInvalid()) {
                nameOff = declaredNameOffset(output_idx, out);
            }
            // Struct (POD): поле БЕЗ инициализатора (NSDMI ломает тривиальность). Class/обёртка:
            // `:= <value>` → NSDMI `{<value>}` (тем же путём, что default-аргумент функции);
            // `:= _` → без инициализатора.
            std::string init = ";";
            if (!spec.podStruct && vd.initKind() == VarInitKind::Initialized && vd.m_initializer) {
                init = "{" + m_driver.renderExprToString(vd.m_initializer.get()) + "};";
            }
            out += cname + fieldTrailing + init;
            if (m_ectx.m_behavioral.comments) {
                const std::vector<std::string> trailing = documentationLines(vd.documentation, /*trailing=*/true);
                for (std::size_t i = 0; i < trailing.size(); ++i) {
                    out += (i == 0 ? " " : "\n    ") + trailing[i];
                }
            }
            out += "\n";
            if (nameOff != 0) {
                mapDeclaredName(output_idx, vd.range(), nameOff, trustName, cname);
            }
            continue;
        }
        if (!spec.emitMethods || !member->is<FuncDecl>()) {
            continue;
        }
        const auto& method = *member->as<FuncDecl>();
        if (method.isForwardCompletedByDefinition()) {
            continue; // forward-объявление завершено определением: эмитится только определение
        }
        // Член, объявленный `@[cpp_std("c++NN")@]` выше ЦЕЛЕВОГО стандарта, НЕ эмитится: его
        // C++-представление под этим стандартом неприменимо (напр. `std::basic_string::toUtf8()` → `std::u8string`
        // (`char8_t`, C++20) при `--cpp-standard=c++17`). Использование такого члена под низким
        // стандартом проверяется семантикой на использовании (`representation_checks`).
        if (const auto required = m_ectx.declaredCppStdOf(method); required.has_value() && !m_ectx.m_services.target().supportsCppStandard(required->min)) {
            continue;
        }
        // Прототип (тело даст out-of-line эмиссия) — в header-режиме публикуемого типа ИЛИ когда
        // владелец с вложенными типами выносит тела out-of-line; для членов, тело которых НЕЛЬЗЯ
        // вынести (шаблон/`@[comptime@]`), тело остаётся здесь.
        const bool outOfLineMethods = m_ectx.m_mode.forwardDeclOnly || spec.bodiesOutOfLine;
        if (outOfLineMethods && !methodBodyMustBeInHeader(method, spec.recordIsTemplate, m_ectx.m_services.attrs())) {
            emitAccessSection(out, output_idx, method.visibility, currentAccess);
            flushOutput(output_idx, out);
            m_driver.emitLeadingDocumentation(method, output_idx);
            // В header-режиме сигнатура печатается без тела; в single-file (`bodiesOutOfLine`) режим
            // устанавливаем локально — генератор сигнатуры не печатает тело только при forward.
            std::optional<PrototypeEmitGuard> protoGuard;
            if (!m_ectx.m_mode.forwardDeclOnly) {
                protoGuard.emplace(m_ectx);
                // Прототип в single-file: адресация trust-узла принадлежит out-of-line ТЕЛУ
                // (иначе повторный маппинг того же диапазона — ICE «already mapped»).
                m_ectx.m_services.source().suppressMapping();
            }
            generateFuncDeclToFile(method, output_idx, /*isMember=*/true,
                                   isCtorDtorMember(method, spec.ownerTrustName) ? std::string_view(spec.ownerTrustName) : std::string_view{});
            if (protoGuard) {
                m_ectx.m_services.source().resumeMapping();
            }
            m_driver.emitTrailingDocumentation(method, output_idx);
            ensureTrailingNewline(m_ectx, output_idx);
            continue;
        }
        if (m_ectx.m_mode.forwardDeclOnly && headerBodyUnpublishable(m_ectx, method, spec.ownerTrustName)) {
            continue;
        }
        std::optional<BodyEmitInHeaderGuard> bodyGuard;
        if (m_ectx.m_mode.forwardDeclOnly) {
            bodyGuard.emplace(m_ectx);
        }
        emitAccessSection(out, output_idx, method.visibility, currentAccess);
        flushOutput(output_idx, out);
        m_driver.emitLeadingDocumentation(method, output_idx);
        generateFuncDeclToFile(method, output_idx, /*isMember=*/true,
                               isCtorDtorMember(method, spec.ownerTrustName) ? std::string_view(spec.ownerTrustName) : std::string_view{});
        m_driver.emitTrailingDocumentation(method, output_idx);
        ensureTrailingNewline(m_ectx, output_idx);
    }
    flushOutput(output_idx, out);

    std::string tail = frame.close;
    tail += spec.trailer;
    if (m_ectx.m_services.source().mappingActive() && !spec.typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, spec.typeNameRange, frame.nameOffset, spec.ownerTrustName, spec.className);
    }
    m_ectx.appendTo(output_idx, tail);
}

/// ЕДИНЫЙ цикл out-of-line тел методов объявления, опубликованного заголовком (`.cppt`).
void DeclEmitter::emitOutOfLineMethods(const std::vector<AstNodePtr>& members, std::string_view ownerCpp, bool recordIsTemplate,
                                       const std::vector<std::string>& namespaces) {
    // Сначала отбираем члены с выносимым телом — чтобы не открывать пустые namespace-блоки,
    // когда тел нет (общий путь record и нативного интерфейса).
    std::vector<const FuncDecl*> withBody;
    for (const auto& member : members) {
        if (!member || !member->is<FuncDecl>()) {
            continue;
        }
        const auto& method = *member->as<FuncDecl>();
        if (method.isForwardCompletedByDefinition()) {
            continue; // forward-объявление поглощено определением
        }
        if (!method.hasBody() || method.aliasKind() != AliasKind::None || method.bindsNativeCpp()) {
            continue;
        }
        if (methodBodyMustBeInHeader(method, recordIsTemplate, m_ectx.m_services.attrs())) {
            continue; // определение живёт в заголовке
        }
        // Член с `@[cpp_std@]` выше целевого стандарта не эмитится (см. class-body цикл).
        if (const auto required = m_ectx.declaredCppStdOf(method); required.has_value() && !m_ectx.m_services.target().supportsCppStandard(required->min)) {
            continue;
        }
        withBody.push_back(&method);
    }
    if (withBody.empty()) {
        return;
    }
    for (const std::string& ns : namespaces) {
        m_ectx.append(cppNamespaceOpen(ns, /*inlineForm=*/true));
    }
    const MapperFile out = m_ectx.m_output.out;
    for (std::size_t i = 0; i < withBody.size(); ++i) {
        if (i > 0) {
            ensureTrailingNewline(m_ectx, out);
        }
        // Default-аргументы уже выведены в прототипе заголовка - повтор в определении запрещён C++.
        generateFuncDeclToFile(*withBody[i], out, /*isMember=*/true, ownerCpp, /*suppressDefaults=*/true, /*qualifyMember=*/true);
    }
    ensureTrailingNewline(m_ectx, out);
    for (std::size_t i = 0; i < namespaces.size(); ++i) {
        m_ectx.append(cppNamespaceClose(/*inlineForm=*/true));
    }
}

void DeclEmitter::emitNativeClassMemberImplementations(const ClassDecl& cls, TypeId clsId) {
    // Тела членов выносятся в исполняющий артефакт модуля (`.cppt`), не в заголовок.
    if (m_ectx.m_mode.forwardDeclOnly) {
        return;
    }
    // Член С ТЕЛОМ в `::-`-импорте нативного класса = OUT-OF-CLASS реализация члена ВНЕШНЕГО
    // C++-класса (member-level export). Владелец определения — C++-имя класса из целевого факта
    // (у шаблона — `cppTemplate`, не `cppName`). Нет выносимых тел — ничего не эмитится.
    const std::string_view declaredCpp =
        cls.m_templateParams.has_value() ? m_ectx.cppFactsView().templateCppNameOf(clsId) : m_ectx.m_services.declCppFacts().cppNameOf(cls.declId());
    const CppQualifiedParts parts = splitCppName(declaredCpp);
    const bool nativeIsTemplate = cls.m_templateParams.has_value() && !cls.m_templateParams->empty();
    emitOutOfLineMethods(cls.m_body, parts.name, nativeIsTemplate, parts.namespaces);
}

void DeclEmitter::emitNativeStaticDataMembers(const std::vector<AstNodePtr>& members, TypeId ownerTypeId,
                                              const std::optional<std::vector<AstNodePtr>>& templateParams, MapperFile output_idx) {
    auto owner = m_driver.m_names.emitTypeName(ownerTypeId);
    if (!owner || owner->empty()) {
        return; // диагностика уже выдана единым принтером типа
    }
    // Определение статического данного класса-ШАБЛОНА — само шаблон: нужен `template <...>`,
    // владелец с аргументами `Box<T>`, активные типовые параметры (иначе `:T` не отрендерится).
    const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
        return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
    };
    const CppTemplateParams tpl = cppTemplateParams(templateParams, valueTypeCpp);
    const bool isTemplate = !tpl.names.empty();
    std::string templateHeader;
    std::string ownerArgs;
    std::optional<ActiveTemplateParamsGuard> templateGuard;
    if (isTemplate) {
        templateHeader = tpl.header + templateRequiresClause(templateParams, MapperRange{}) + "\n";
        ownerArgs = "<";
        for (std::size_t i = 0; i < tpl.names.size(); ++i) {
            if (i != 0) {
                ownerArgs += ", ";
            }
            ownerArgs += tpl.names[i];
            if (i < tpl.packs.size() && tpl.packs[i]) {
                ownerArgs += "...";
            }
        }
        ownerArgs += ">";
        templateGuard.emplace(m_ectx, tpl.names);
    }
    const std::string ownerSpelling = isTemplate ? (*owner + ownerArgs) : *owner;
    std::string block;
    for (const auto& member : members) {
        if (!member || !member->is<VarDecl>()) {
            continue;
        }
        const auto& vd = *member->as<VarDecl>();
        // Только статический член (маркер `::` в раскрытом имени) с инициализатором и материализованным
        // типом. Имя C++-символа — проекция владельца; отдельного имени-атрибута нет ([target.facts-owner]/[antipatterns.forbidden]).
        if (!utils::isStaticName(vd.text())) {
            continue;
        }
        if (vd.has_attr(m_ectx.m_services.attrs(), attr::Comptime)) {
            continue; // `@[comptime@]` static — `static constexpr` со значением inline (out-of-class нет)
        }
        if (vd.initKind() != VarInitKind::Initialized || !vd.m_initializer) {
            continue; // объявление без определения (значение задаётся внешним заголовком)
        }
        EXPECT(vd.inferredType.isValid() && "static data member type must be materialized by semantic analysis ([backend.no-reanalysis])");
        auto typeName = m_driver.m_names.emitTypeName(vd.inferredType);
        if (!typeName || typeName->empty()) {
            continue; // диагностика выдана единым принтером типа
        }
        const std::string memberName = utils::cppDeclName(utils::shortNameOf(utils::bareName(vd.text())));
        const std::string init = m_driver.renderValueForTargetToString(vd.m_initializer.get(), vd.inferredType.getTypeId());
        // `@[export("...")@]` статического данного: символ публикуется под выбранным C/C++-именем
        // (владелец — `DeclCppFacts`, [fact.owner]) с дефолтной видимостью (выживает при `-fvisibility=hidden`),
        // как у экспортируемой свободной переменной; иначе — проекция владельца `<owner>::<member>`.
        const std::string_view declaredName = m_ectx.m_services.declCppFacts().cppNameOf(vd.declId());
        const bool exported = !declaredName.empty();
        const std::string symbol = exported ? std::string(declaredName) : (ownerSpelling + "::" + memberName);
        const std::string visPrefix = (exported && !vd.has_attr(m_ectx.m_services.attrs(), attr::Visibility)) ? cppDefaultVisibilityAttr() : std::string();
        if (isTemplate) {
            block += templateHeader; // каждое определение-шаблон несёт собственный заголовок
        }
        block += visPrefix + *typeName + " " + symbol + " = " + init + ";\n";
    }
    if (!block.empty()) {
        m_ectx.appendTo(output_idx, block);
        m_ectx.appendTo(output_idx, "\n");
    }
}

void DeclEmitter::emitNativeClassWrapper(const Binary& typeDecl, const ClassDecl& cls, MapperFile output_idx) {
    const std::string_view base = m_ectx.m_services.declCppFacts().cppNameOf(cls.declId());
    // Семантика отклоняет нативный класс без непустого C++-имени (semantic/decl/class_decl_analyzer.cpp):
    // нарушение контракта AST — ICE, а не тихий пропуск объявленного типа.
    EXPECT(!base.empty() && "native class must carry a non-empty C++ name (semantic contract)");
    const AttrPool& attrs = m_ectx.m_services.attrs();
    const std::string typeAttrs = cppTypeAttrPrefix(attrs, cls);
    // Атрибут, не имеющий C++-декларации (алиас внешнего типа/проекция), не может быть
    // эмитирован: это явная ошибка кодогена, а не тихий пропуск (AGENTS п.5).
    const auto reportUnemittedAttrs = [&]() {
        if (!typeAttrs.empty()) {
            FAULT("C++ attributes cannot be applied to native class '{}': no C++ declaration is generated for it", cls.text());
        }
    };
    // `reportUnemittedAttrs` — диагностика невозможности C++-атрибута без C++-декларации.
    TypeId clsId = INVALID_TYPE_ID;
    if (typeDecl.m_left && typeDecl.m_left->is<IdentName>()) {
        clsId = typeDecl.m_left->as<IdentName>()->resolvedTypeId;
    }
    EXPECT(clsId != INVALID_TYPE_ID && "native class type must be resolved by semantic analysis");
    // Default-аксессоры членов native-интерфейса: свободные inline-функции (в чужой C++-класс
    // нельзя добавить static-член). Единый кодоген default-аксессора, имя — `defaultAccessorName`.
    bool hasNativeMemberDefaults = false;
    for (const auto& member : cls.m_body) {
        if (!member || !member->is<FuncDecl>()) {
            continue;
        }
        for (const Parameter* p : ast::parameterSlotsOf(*member->as<FuncDecl>())) {
            if (p != nullptr && p->m_value != nullptr) {
                hasNativeMemberDefaults = true;
                break;
            }
        }
        if (hasNativeMemberDefaults) {
            break;
        }
    }
    if (hasNativeMemberDefaults) {
        CppTemplateParams classTpl = cppTemplateParams(cls.m_templateParams);
        std::unique_ptr<ActiveTemplateParamsGuard> classGuard;
        if (!classTpl.names.empty()) {
            classGuard = std::make_unique<ActiveTemplateParamsGuard>(m_ectx, classTpl.names);
        }
        for (const auto& member : cls.m_body) {
            if (!member || !member->is<FuncDecl>()) {
                continue;
            }
            const auto& fn = static_cast<const FuncDecl&>(*member);
            const std::vector<const Parameter*> slotParams = ast::parameterSlotsOf(fn);
            std::unordered_map<const Parameter*, std::size_t> rawIndexByParam;
            if (fn.m_params) {
                for (std::size_t ri = 0; ri < fn.m_params->size(); ++ri) {
                    const AstNodeBase* raw = (*fn.m_params)[ri].get();
                    if (raw != nullptr && raw->is<Parameter>()) {
                        rawIndexByParam.emplace(raw->as<Parameter>(), ri);
                    }
                }
            }
            for (std::size_t si = 0; si < slotParams.size(); ++si) {
                const Parameter* param = slotParams[si];
                if (param == nullptr || param->m_value == nullptr) {
                    continue;
                }
                std::string retType;
                const std::size_t rawIdx = rawIndexByParam.contains(param) ? rawIndexByParam.at(param) : 0;
                if (!resolveParamCppType(fn, *param, rawIdx, retType)) {
                    continue;
                }
                std::string params;
                bool first = true;
                for (const std::uint32_t dep : param->defaultParamRefs) {
                    if (dep >= slotParams.size()) {
                        continue;
                    }
                    const Parameter* depParam = slotParams[dep];
                    std::string depType;
                    const std::size_t depRaw = rawIndexByParam.contains(depParam) ? rawIndexByParam.at(depParam) : 0;
                    if (!resolveParamCppType(fn, *depParam, depRaw, depType)) {
                        return;
                    }
                    if (!first) {
                        params += ", ";
                    }
                    first = false;
                    params += depType + " " + utils::cppDeclName(requiredText(*depParam));
                }
                const std::string header = (!params.empty() && !classTpl.header.empty()) ? classTpl.header + " " : std::string();
                m_ectx.appendTo(output_idx, header + "inline " + retType + " " + defaultAccessorName(fn.declId(), static_cast<std::uint32_t>(si)) + "(" +
                                                params + ") { return " + m_driver.renderExprToString(param->m_value.get()) + "; }\n");
            }
        }
    }
    const bool builtinImpl = m_ectx.m_services.readTypes().store().isBuiltinType(clsId);
    // Реализация builtin, описывающая СВОЙ класс (базисы в синтаксисе либо метод с телом) —
    // генерируется; реализация только из нативных привязок — проекция на внешний C++-тип.
    const bool generatedBuiltin = builtinImpl && analysis::builtinImplGeneratesCppClass(cls, attrs);

    CppQualifiedParts classCpp;
    std::vector<CppBase> baseCppList;
    if (generatedBuiltin) {
        // C++-имя реализации (`std::basic_string`) задаёт namespace и локальное имя класса; базисы —
        // синтаксис объявления (`Name = %cpp, %std::string {...}`): нативный (`%name`) или обычный
        // тип-класс (резолвится семантикой).
        classCpp = splitCppName(base);
        EXPECT(!classCpp.name.empty() && "generated builtin class: native C++ name must have a local name");
        // Нативные базисы — готовые C++-имена (в порядке объявления), затем обычные типы-классы.
        for (const NativeBase& nativeBase : cls.m_nativeBaseCppNames) {
            baseCppList.push_back(CppBase{nativeBase.cppName, nativeBase.access});
        }
        for (const auto& baseNode : cls.m_baseTypes) {
            if (!baseNode.type) {
                continue;
            }
            const TypeId baseId = baseNode.type->is<IdentName>() ? baseNode.type->as<IdentName>()->resolvedTypeId : INVALID_TYPE_ID;
            if (baseId == INVALID_TYPE_ID) {
                // Диагностику базы уже выдала семантика; класс не эмитится (без тихой подмены).
                FAULT("base type of class '{}' is not resolved by semantic analysis", cls.text());
                return;
            }
            auto baseName = m_driver.m_names.resolveCppTypeId(baseId);
            baseCppList.push_back(CppBase{std::move(baseName.first), baseNode.access, /*omitAccessKeyword=*/false, baseNode.isVirtual});
        }
    } else {
        if (builtinImpl) {
            reportUnemittedAttrs();
            return; // C++-тип/заголовок приходят извне (`@[include@]`), дублировать класс нельзя
        }
        // Совпадение с нативным C++-именем — чистый алиас (решение семантики, не пересчёт).
        // У НАТИВНОГО ШАБЛОНА C++-имя хранится в факте `cppTemplate` (не `cppName`), у класса — в `cppName`.
        const std::string_view declaredCpp =
            cls.m_templateParams.has_value() ? m_ectx.cppFactsView().templateCppNameOf(clsId) : m_ectx.cppFactsView().declaredCppName(clsId);
        if (base == declaredCpp) {
            reportUnemittedAttrs();
            // Член С ТЕЛОМ (`::-`-импорт, member-level export): OUT-OF-CLASS определение нашего члена
            // внешнего C++-класса — здесь (`.cppt`).
            emitNativeClassMemberImplementations(cls, clsId);
            // Статические данные нативного класса-алиаса: заголовок владельца только объявляет
            // член — определение эмитится здесь (проекция владельца, без отдельного имени-символа).
            emitNativeStaticDataMembers(cls.m_body, clsId, cls.m_templateParams, output_idx);
            return; // алиас на существующий C++-класс: определение — в C++-заголовке
        }
        classCpp.name = utils::cppDeclName(cls.text());
        // Прозрачная обёртка нативного типа: базис `%Native` — IDENTITY-mapping (не пользовательская
        // база); доступ — общий дефолт public (иначе унаследованные члены стали бы приватными и
        // обёртка потеряла бы смысл). Явный вариант нужен только при БАЗИСАХ в синтаксисе
        // (см. generatedBuiltin выше).
        baseCppList.push_back(CppBase{std::string(base), Visibility::Public});
    }
    // Инклуд/линковка объявления реализации — до определения класса. recordUsedType отмечает тип
    // (его include — заголовок модуля-владельца; собственный отфильтрован collector'ом).
    m_driver.m_includes.collectInclude(cls);
    m_driver.m_includes.collectLinkLib(cls);
    m_driver.m_includes.recordUsedType(clsId);

    // Типовые параметры (`<T1,T2>` / packs): заголовок `template <typename T1, typename T2>`,
    // единый helper (общий с функциями и record-классами).
    const CppTemplateParams tpl = cppTemplateParams(cls.m_templateParams);
    const std::vector<std::string>& paramNames = tpl.names;
    const bool recordIsTemplate = !paramNames.empty();
    // База-обёртка с типовыми аргументами (`trust::IteratorCore<T, ...>`): только у обёртки нативного типа —
    // у генерируемого класса базисы заданы синтаксисом (нативным C++-именем или типом).
    if (!generatedBuiltin && !paramNames.empty() && !baseCppList.empty()) {
        std::string withArgs = baseCppList.front().name + "<";
        for (std::size_t i = 0; i < paramNames.size(); ++i) {
            if (i != 0) {
                withArgs += ", ";
            }
            withArgs += paramNames[i];
            if (tpl.packs[i]) {
                withArgs += "...";
            }
        }
        withArgs += ">";
        baseCppList.front().name = std::move(withArgs);
    }

    // Активные типовые параметры — на время эмиссии членов (RAII: снимаются на любом выходе).
    std::optional<ActiveTemplateParamsGuard> templateGuard;
    if (recordIsTemplate) {
        templateGuard.emplace(m_ectx, paramNames);
    }

    // Каркас + члены — ЕДИНЫЙ генератор (`emitCppClass`): шапка шаблона, namespace-сегменты
    // C++-имени, `class Name : public Base {`; пролог (`public:` + using/ctor) — данные спеки.
    std::string tplHeader = recordIsTemplate ? tpl.header + templateRequiresClause(cls.m_templateParams, cls.range()) + "\n" : std::string();
    std::string preamble = "  public:\n";
    for (const CppBase& cppBase : baseCppList) {
        // Наследование конструкторов базиса (`using Base::Base;`): локальное имя — БЕЗ типовых
        // аргументов (`using B<T>::B<T>;` невалиден C++).
        std::string ctorName = splitCppName(cppBase.name).name;
        if (const std::size_t lt = ctorName.find('<'); lt != std::string::npos) {
            ctorName.erase(lt);
        }
        preamble += "    using " + cppBase.name + "::" + ctorName + ";\n";
    }
    if (!baseCppList.empty()) {
        const std::string& primaryBase = baseCppList.front().name;
        // Конвертирующий конструктор из ПЕРВОГО базиса: код, возвращающий базовый C++-тип,
        // должен неявно давать обёртку. Ограничение `U == Base` не перехватывает посторонние
        // типы и не инстанцируется для некопируемых баз (AsyncPool). Форма ЗАВИСИТ от целевого
        // стандарта: C++20+ — `requires`-конструкция; ниже — SFINAE (C++11) через `enable_if`.
        const bool cpp20 = m_ectx.m_services.target().supportsCppStandard(CppStandard::Cpp20);
        if (cpp20) {
            preamble += "    template <typename U>\n";
            preamble += "    requires std::is_same_v<std::remove_cvref_t<U>, " + primaryBase + ">\n";
        } else {
            preamble += "    template <typename U, typename = typename std::enable_if<std::is_same<typename std::remove_cv<typename "
                        "std::remove_reference<U>::type>::type, " +
                        primaryBase + ">::value>::type>\n";
        }
        preamble += "    " + classCpp.name + "(U&& b) : " + primaryBase + "(std::forward<U>(b)) { }\n";
        m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
        m_driver.m_includes.recordRequiredInclude("#include <utility>");
    }

    // Объявление класса — объявление типа: диапазон охватывает весь класс (hover/definition);
    // в forward-режиме заголовка маппинг подавлен самим маппером.
    std::unique_ptr<MapperScope> scope;
    if (!typeDecl.range().begin.isInvalid()) {
        scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), typeDecl.range(), output_idx);
    }
    CppClassSpec spec;
    spec.keyword = "class";
    spec.templateHeader = tplHeader;
    spec.attributePrefix = typeAttrs;
    spec.namespaces = classCpp.namespaces;
    spec.className = classCpp.name;
    spec.bases = std::move(baseCppList);
    spec.preamble = std::move(preamble);
    spec.isFinal = cls.has_attr(attrs, attr::Final);
    // Члены эмитятся ТОЛЬКО у сгенерированного класса реализации builtin: обёртка нативного типа
    // (`::= %Native`) интерфейсом не владеет (её члены объявлены внешним C++-заголовком).
    spec.emitMethods = generatedBuiltin;
    spec.recordIsTemplate = recordIsTemplate;
    spec.ownerTrustName = cls.text();
    if (generatedBuiltin) {
        spec.members = cls.m_body;
        // Генерируемый builtin-класс не объявляет собственных полей: его состояние — из нативных
        // базисов. Поле VarDecl здесь нарушает контракт семантики — внутренняя ошибка с явным
        // сообщением (типы полей `emitCppClass` берёт из реестра, у обёртки их нет).
        for (const AstNodePtr& member : cls.m_body) {
            if (member && member->is<VarDecl>()) {
                FAULT("generated builtin class '{}' declares field '{}': fields of a builtin "
                      "implementation are not supported (state comes from its native bases)",
                      cls.text(), member->as<VarDecl>()->text());
            }
        }
    }
    if (typeDecl.m_left) {
        spec.typeNameRange = typeDecl.m_left->range();
    }
    emitCppClass(spec, output_idx);
}

void DeclEmitter::emitPublishedRecordMembers(const Binary& typeDecl) {
    // Заголовок модуля опубликовал только ПРОТОТИПЫ членов (forward-режим), поэтому тела,
    // которые нельзя выразить в заголовке, определяются здесь - в исполняющем артефакте модуля
    // (`.cppt`). Шаблонные и `@[comptime@]` тела остаются inline в заголовке и сюда не попадают.
    if (m_ectx.m_mode.forwardDeclOnly || !typeDecl.m_right) {
        return;
    }
    const bool record = typeDecl.m_right->is<RecordDecl>();
    const bool nativeClass = typeDecl.m_right->is<ClassDecl>();
    if (!record && !nativeClass) {
        return;
    }
    TypeId recId = INVALID_TYPE_ID;
    if (record) {
        // Единственный владелец типа записи — само объявление (`RecordDecl::resolvedTypeId`); у
        // СПЕЦИАЛИЗАЦИИ имя слева указывает на первичный шаблон, поэтому LHS непригоден.
        recId = static_cast<const RecordDecl&>(*typeDecl.m_right).resolvedTypeId;
    } else if (typeDecl.m_left && typeDecl.m_left->is<IdentName>()) {
        recId = typeDecl.m_left->as<IdentName>()->resolvedTypeId;
    }
    std::string owner;
    std::vector<std::string> ownerNamespaces;
    bool recordIsTemplate = false;
    const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
        return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
    };
    const std::vector<AstNodePtr>* members = nullptr;
    const std::optional<std::vector<AstNodePtr>>* templateParams = nullptr;
    if (record) {
        const auto& rec = static_cast<const RecordDecl&>(*typeDecl.m_right);
        if (!rec.hasBody()) {
            return;
        }
        // Шаблонность record — из объявления (AST), как в emitRecordDecl: реестр не второй источник.
        recordIsTemplate = !cppTemplateParams(rec.m_templateParams, valueTypeCpp).names.empty();
        owner = utils::cppDeclName(rec.text());
        if (recId != INVALID_TYPE_ID) {
            if (std::optional<std::string> cppName = m_driver.m_names.emitTypeName(recId); cppName && !cppName->empty()) {
                owner = *cppName;
            }
        }
        members = &(*rec.body());
        templateParams = &rec.m_templateParams;
    } else {
        const auto& cls = static_cast<const ClassDecl&>(*typeDecl.m_right);
        // Out-of-line тела есть только у СГЕНЕРИРОВАННОГО класса реализации builtin.
        const bool generated = recId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isBuiltinType(recId) &&
                               analysis::builtinImplGeneratesCppClass(cls, m_ectx.m_services.attrs());
        if (!generated) {
            // Нативный интерфейс (не генерируемый builtin): тела методов-интерфейса живут в
            // заголовке владельца (forward), НО член С ТЕЛОМ (`::-`-импорт, member-level export)
            // определяет НАШУ реализацию внешнего члена — эмитится OUT-OF-CLASS (`.cppt`).
            // Статические данные — тоже здесь (`.cppt`).
            emitNativeClassMemberImplementations(cls, recId);
            emitNativeStaticDataMembers(cls.m_body, recId, cls.m_templateParams, m_ectx.m_output.out);
            return;
        }
        // Шаблонность класса — тот же критерий, что у record (непустые типовые имена).
        recordIsTemplate = !cppTemplateParams(cls.m_templateParams, valueTypeCpp).names.empty();
        const std::string_view native = m_ectx.m_services.declCppFacts().cppNameOf(cls.declId());
        const CppQualifiedParts parts = splitCppName(native);
        owner = parts.name;
        ownerNamespaces = parts.namespaces;
        members = &cls.m_body;
        templateParams = &cls.m_templateParams;
    }
    // Владелец печатается КОРОТКО: определение эмитится в той же лексической области, что и
    // объявление типа (та же область имён) — квалификация добавила бы дубль.
    emitOutOfLineMethods(*members, owner, recordIsTemplate, ownerNamespaces);
    if (record) {
        // Вложенные типы публикуются заголовком внутри владельца; их out-of-line методы
        // определяются здесь с полной квалификацией `Owner::Inner::method`.
        auto emitNestedMembers = [&](auto&& self, const std::vector<AstNodePtr>& nestedMembers, std::string_view ownerCpp) -> void {
            for (const AstNodePtr& member : nestedMembers) {
                if (!member || member->kind() != ParserToken::Kind::TypeDecl) {
                    continue;
                }
                const auto& nestedDecl = static_cast<const Binary&>(*member);
                if (!nestedDecl.m_right || !nestedDecl.m_right->is<RecordDecl>()) {
                    continue;
                }
                const auto& nrec = static_cast<const RecordDecl&>(*nestedDecl.m_right);
                if (!nrec.hasBody()) {
                    continue;
                }
                std::string nestedOwner = std::string(ownerCpp) + "::" + utils::cppDeclName(nrec.text());
                if (nrec.resolvedTypeId != INVALID_TYPE_ID) {
                    if (std::optional<std::string> name = m_driver.m_names.emitTypeName(nrec.resolvedTypeId); name && !name->empty()) {
                        nestedOwner = *name;
                    }
                }
                emitOutOfLineMethods(*nrec.body(), nestedOwner, /*recordIsTemplate=*/false, {});
                self(self, *nrec.body(), nestedOwner);
            }
        };
        emitNestedMembers(emitNestedMembers, *members, owner);
    }
    // Статические данные record/class: определение (инициализатор) — здесь (`.cppt`). Для шаблона
    // определение — само шаблон (template-заголовок + владелец с аргументами). Только ПОЛЬЗОВАТЕЛЬСКИЙ
    // record: у generated-builtin (строка) статические данные — члены нативного базиса (не эмитим здесь;
    // их `emitTypeName` на этой фазе недоступен).
    if (record && recId != INVALID_TYPE_ID && templateParams != nullptr) {
        emitNativeStaticDataMembers(*members, recId, *templateParams, m_ectx.m_output.out);
    }
}

void DeclEmitter::mapDeclaredName(MapperFile output_idx, MapperRange trustRange, uint32_t prefixLen, std::string_view name, std::string_view cppName) {
    // Подавленный маппинг (генерация заголовка модуля): mapStart не пушил стек, маппить нечего.
    if (m_ectx.m_services.source().mappingSuppressed()) {
        return;
    }
    // Невалидный trust-range (напр. промежуточный токен раскрытого макроса) или пустой стек
    // маппинга (mapStart не выполнен для невалидного range) - имя НЕ регистрируем. Валидность
    // проверяется ДО обращения к мапперу, сам маппер остаётся строгим (EXPECT/FAULT).
    if (!m_ectx.m_services.source().mappingActive() || trustRange.isInvalid()) {
        return;
    }
    // Оффсет всегда от mapStackTop().outputBegin (инклуды outputPrepend сдвигают начало
    // вывода - нельзя предполагать, что вывод начинается с offset 1). См. memory (transpiler).
    const auto stackEntry = m_ectx.m_services.source().mapStackTop();
    const uint32_t nameOffset = stackEntry.outputBegin.offset() + prefixLen;
    MapperLocation nameBegin = m_ectx.m_services.source().makeLoc(output_idx, nameOffset);
    MapperLocation nameEnd = m_ectx.m_services.source().makeLoc(output_idx, nameOffset + static_cast<uint32_t>(cppName.length()));
    MapperRange cppNameRange(nameBegin, nameEnd);
    m_ectx.m_services.source().addNameMapping(trustRange, cppNameRange, name, cppName);
}

} // namespace trust
