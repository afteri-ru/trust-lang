#include "transpiler/emit/decl_emit.hpp"
#include "transpiler/emit/decl_emit_common.hpp"
#include "analysis/builtin_class.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/enum_variant_decl.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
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
#include <vector>

namespace trust {

namespace {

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

/// Out-of-class определение члена Enum/Variant: `const <memberCpp> <ownerCpp>::<cppName>{<payload>};`.
/// Имя — тем же кодеком `cppDeclName`, что и объявление (`emitStaticConstMember`). `payload` —
/// значение (Enum — `value, ordinal`; Variant — значение либо ordinal). Локально (`type_decl_emit`
/// в allowlist C++-домена: сборка `Owner::name` — C++-имя, не trust-имя).
void appendStaticConstDefinition(std::string& out, std::string_view definitionAttr, std::string_view memberCpp, std::string_view ownerCpp,
                                 std::string_view trustName, std::string_view payload) {
    out += std::string(definitionAttr) + "const " + std::string(memberCpp) + " " + std::string(ownerCpp) + "::" + utils::cppDeclName(trustName) + "{" +
           std::string(payload) + "};\n";
}

/// Имя helper-функции печати enum — ЕДИНАЯ точка (prologue и определение не строят его порознь).
std::string enumNameHelperName(std::string_view plainCpp) {
    return "trustEnumNameOf_" + std::string(plainCpp);
}

/// Общий prologue печати значения (enum/Variant): forward-объявление типа, объявление helper-функции
/// имени (в namespace типа) и `std::formatter`-специализация в ГЛОБАЛЬНОЙ области. Тело `format`
/// обращается только к helper (тип в этой точке ещё неполный), поэтому специализацию можно объявить
/// до определения типа. Определение helper эмитится ПОСЛЕ типа.
std::string printPrologue(std::string_view qualifiedCpp, std::string_view plainCpp, std::string_view helperName) {
    const std::string q(qualifiedCpp);
    const std::string p(plainCpp);
    const std::string helper(helperName);
    const std::size_t sep = q.rfind("::");
    const std::string ns = sep == std::string::npos ? std::string() : q.substr(0, sep);
    const std::string helperQualified = ns.empty() ? ("::" + helper) : (ns + "::" + helper);
    std::string t;
    if (!ns.empty()) {
        t += "namespace " + ns + " {\n";
    }
    t += "struct " + p + ";\n";
    t += "std::string_view " + helper + "(const " + p + "& v);\n";
    if (!ns.empty()) {
        t += "} // namespace " + ns + "\n";
    }
    t += "namespace std {\n";
    t += "template <typename CharT>\n";
    t += "struct formatter<" + q + ", CharT> {\n";
    t += "    template <class PC>\n";
    t += "    constexpr auto parse(PC& ctx) {\n";
    t += "        return ctx.begin();\n";
    t += "    }\n";
    t += "    template <class FC>\n";
    t += "    auto format(const " + q + "& v, FC& ctx) const {\n";
    t += "        return std::format_to(ctx.out(), \"{}\", " + helperQualified + "(v));\n";
    t += "    }\n";
    t += "};\n";
    t += "} // namespace std\n";
    return t;
}

/// Prologue печати enum (helper-имя — `enumNameHelperName`).
std::string enumPrintPrologue(std::string_view qualifiedCpp, std::string_view plainCpp) {
    return printPrologue(qualifiedCpp, plainCpp, enumNameHelperName(plainCpp));
}

/// Определение helper-функции имени enum (в namespace типа, ПОСЛЕ определения типа): имя члена —
/// по ИНДЕКСУ члена `v.ordinal` в таблице `kMembers` (граница `N` известна из типа, поиск и ветка
/// «нет совпадения» не нужны; §4 — статическая граница вместо рантайм-проверки). Индекс корректен и
/// при равных значениях членов (имя — по идентичности члена, а не по первому совпадению значения).
std::string enumPrintHelperDefinition(std::string_view plainCpp) {
    const std::string p(plainCpp);
    const std::string helper = enumNameHelperName(p);
    std::string t;
    t += "std::string_view " + helper + "(const " + p + "& v) {\n";
    t += "    return " + p + "::kMembers[v.ordinal].name;\n";
    t += "}\n";
    return t;
}

/// Имя helper-функции печати значения-варианта — ЕДИНАЯ точка (prologue и определение не строят его порознь).
std::string variantNameHelperName(std::string_view plainCpp) {
    return "trustVariantNameOf_" + std::string(plainCpp);
}

/// Определение helper-функции активной альтернативы variant-значения (эмитится ПОСЛЕ типа): имя члена
/// берётся по ИНДЕКСУ активной альтернативы `v.value.index()` из таблицы `kMemberNames[N]`.
std::string variantPrintHelperDefinition(std::string_view plainCpp) {
    const std::string p(plainCpp);
    std::string t;
    t += "std::string_view " + variantNameHelperName(p) + "(const " + p + "& v) {\n";
    t += "    return " + p + "::kMemberNames[v.value.index()];\n";
    t += "}\n";
    return t;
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
        m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "type declaration must have a name on the left");
        return;
    }

    // Имя типа-алиаса: манглинг trust-имени в C++-идентификатор (MyInt → c_MyInt).
    std::string type_name = utils::cppDeclName(requiredText(*left));
    // Атрибуты объявления типа (ISO/GNU). Для record они уже скопированы на RecordDecl;
    // для enum/variant/номинального алиаса носитель — имя слева (+ Binary).
    const AstNodeAttr* leftAttr = left->as_attr();
    EXPECT(leftAttr != nullptr && "type declaration name must carry attributes");
    const std::string typeAttrs = cppTypeAttrPrefix(m_ectx.m_services.attrs(), *leftAttr, binary_node.as_attr());

    auto* right = binary_node.m_right.get();
    // Enum/Variant-объявление: `(...):Enum`/`(...):Variant` (постфикс) - правая часть DictLiteral
    // с аннотацией типа «Enum»/«Variant». Форму различает единый предикат `enumVariantDeclKindOf`
    // (R2); префикс `:Enum(...)`/`:Variant(...)` — type-call, не объявление.
    if (right && right->kind() == ParserToken::Kind::DictLiteral) {
        const auto& dl = static_cast<const DictLiteralNode&>(*right);
        switch (enumVariantDeclKindOf(dl)) {
        case EnumVariantDeclKind::Enum: {
            // Тип объявления материализован семантикой на имени (`IdentName::resolvedTypeId`) —
            // кодоген не резолвит имя типа в реестре.
            const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
            if (typeId == INVALID_TYPE_ID) {
                m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "enum type '{}' is not resolved by semantic analysis",
                                         requiredText(*left));
                return;
            }
            // Отображение объявления (trust-range → cpp): MapperScope охватывает struct +
            // out-of-class определения; маппинг имени типа выполняет emitEnumStruct.
            std::unique_ptr<MapperScope> scope;
            if (!binary_node.range().begin.isInvalid()) {
                scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), binary_node.range(), output_idx);
            }
            emitEnumStruct(requiredText(*left), dl, typeId, output_idx, left->range(), typeAttrs);
            return;
        }
        case EnumVariantDeclKind::CEnum: {
            const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
            if (typeId == INVALID_TYPE_ID) {
                m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "C enum type '{}' is not resolved by semantic analysis",
                                         requiredText(*left));
                return;
            }
            std::unique_ptr<MapperScope> scope;
            if (!binary_node.range().begin.isInvalid()) {
                scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), binary_node.range(), output_idx);
            }
            emitCEnum(requiredText(*left), dl, typeId, output_idx, left->range(), typeAttrs);
            return;
        }
        case EnumVariantDeclKind::Variant: {
            const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
            if (typeId == INVALID_TYPE_ID) {
                m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "variant type '{}' is not resolved by semantic analysis",
                                         requiredText(*left));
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
        const TypeId typeId = left->as<IdentName>()->resolvedTypeId;
        if (typeId == INVALID_TYPE_ID) {
            m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "record type '{}' is not resolved by semantic analysis",
                                     requiredText(*left));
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
        m_ectx.m_services.report(binary_node.range(), trust::transpiler::DiagId::Codegen, "unsupported type alias definition");
        return;
    }

    // `:A ::- T;` - ВТОРОЕ имя существующего типа: нового C++-типа нет (проекция printType
    // всегда даёт имя цели), поэтому `using c_A` не эмитится. Признак синонима - LHS и RHS
    // разрешились в ОДИН TypeId; у `::=` LHS - новый номинальный тип и отличается от цели.
    {
        const TypeId alias_id = static_cast<const IdentName&>(*left).resolvedTypeId;
        const TypeId target_id = static_cast<const IdentName&>(*right).resolvedTypeId;
        if (alias_id != INVALID_TYPE_ID && alias_id == target_id) {
            return;
        }
    }

    // Resolve base type (canonical chain + cpp name + инклуды через emitTypeName).
    // Правая часть всегда тип (семантика '::=' отклоняет переменную справа), поэтому fallback
    // на переменную не нужен: при невозможности вывода базы - явная ошибка.
    std::string base_cpp;
    if (right->kind() == ParserToken::Kind::TypeName) {
        // Полный тип-узел (в т.ч. нативный шаблон `:vector<Int32>` и размерности `[...]`):
        // emitTypeNameForNode рендерит материализованный `resolvedTypeId` (инстанциация/размерности).
        const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(right);
        if (!resolved) {
            return; // имени нет: диагностику уже выдал TypeNameResolver (без дубля)
        }
        base_cpp = *resolved;
    } else if (right->kind() == ParserToken::Kind::Ident) {
        // База-алиас обозначает тип: факт материализован семантикой на имени.
        const TypeId baseId = right->as<IdentName>()->resolvedTypeId;
        if (baseId != INVALID_TYPE_ID) {
            if (auto n = m_driver.m_names.emitTypeName(baseId)) {
                base_cpp = std::move(*n);
            }
        }
    }
    if (base_cpp.empty()) {
        m_ectx.m_services.report(right->range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type '{}'", requiredText(*right));
        return;
    }
    // База обёртки — базовый тип после раскрытия цепочки номинальных алиасов (иначе `Big ::= MyInt`
    // дал бы вложенный Nominal и две пользовательские конверсии). На record/native-классе — стоп.
    {
        const TypeStore& store = m_ectx.m_services.readTypes().store();
        const TypeId directBase = static_cast<const IdentName&>(*right).resolvedTypeId;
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
    }

    MapperScope scope(m_ectx.m_services.source(), binary_node.range(), output_idx);
    // `::=` — номинал: отдельный C++-тип `trust::Nominal<Tag, Base>` (`Tag` — маркер номинала),
    // иначе две перегрузки, различающиеся лишь номиналом, дали бы одну C++-сигнатуру.
    m_driver.m_includes.recordRequiredInclude("@trust/nominal.hpp");
    const std::string using_prefix = "using ";
    const std::string aliasAttrs = cppTypeAliasAttrPrefix(m_ectx.m_services.attrs(), *leftAttr, binary_node.as_attr());
    std::string cpp_line = using_prefix + type_name + " " + aliasAttrs + "= trust::Nominal<struct " + type_name + "_tag, " + base_cpp + ">;";
    m_ectx.appendTo(output_idx, cpp_line);

    // Add name mapping for the type name (hover links): name starts right after the "using " prefix.
    // trust-имя в маппинге - исходное (requiredText(*left)), cpp-имя - манглированное (type_name).
    mapDeclaredName(output_idx, left->range(), static_cast<uint32_t>(using_prefix.length()), requiredText(*left), type_name);
}

// Эмиссия enum-типа: `struct c_Color : trust::Enum<ValueCpp, N> { using ...; static const члены; };`
// + out-of-class `const c_Color c_Color::c_MEMBER{value, ordinal};`. Generic-логика (значение/
// ординал, конструкторы, операторы сравнения по ординалу, count()) - в рантайм-шаблоне trust::Enum;
// кодогенерация эмитит только данные члена. Члены - static const (out-of-class), т.к.
// static constexpr собственного типа невозможен (неполный тип в точке объявления).
void DeclEmitter::emitEnumStruct(std::string_view enum_trust, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx, MapperRange typeNameRange,
                                 std::string_view attributePrefix) {
    // Значения членов читаются из EnumTypeData (вычислены семантикой с автоинкрементом);
    // AST-словарь dict нужен только для диапазона диагностики.
    // Объявление эмитится в trust-namespace — имя модуля в C++-символ не входит.
    const std::string enum_cpp = utils::cppDeclName(enum_trust);
    const auto* ed = m_ectx.m_services.readTypes().store().getTypeDataAs<EnumTypeData>(enum_id);
    if (!ed) {
        m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "enum '{}' has no member data", enum_trust);
        return;
    }

    auto vn = m_driver.m_names.emitTypeName(ed->valueType);
    if (!vn) {
        m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for enum '{}' value type", enum_trust);
        return;
    }
    std::string valueCpp = std::move(*vn);
    const size_t N = ed->members.size();

    // Рантайм-шаблон trust::Enum: заголовок из trust-runtime (механизм «@»-заголовков).
    m_driver.m_includes.recordRequiredInclude("@trust/enum.hpp");

    const std::string base = "trust::Enum<" + valueCpp + ", " + std::to_string(N) + ", " + enum_cpp + ">";
    // Единый список членов из AST (диапазоны/значения) + инвариант соответствия реестру:
    // значения членов ВЫЧИСЛЕНЫ семантикой (автоинкремент) и живут в реестре; AST несёт spelling.
    std::vector<std::string> memberNames;
    memberNames.reserve(N);
    for (const EnumMemberData& member : ed->members) {
        memberNames.push_back(member.name);
    }
    // Член формы ↔ элемент AST — по ИМЕНИ (R14); одна запись на члена.
    const std::vector<DictElement> elements = enumVariantRegistryOrder(dict, memberNames);
    struct MemberEmit {
        const EnumMemberData* member;
        const DictElement* element;
    };
    std::vector<MemberEmit> members;
    members.reserve(N);
    for (std::size_t i = 0; i < N; ++i) {
        members.push_back(MemberEmit{&ed->members[i], &elements[i]});
    }
    // Каркас — единый `cppClassFrame`; базис trust::Enum печатается без спецификатора доступа.
    const CppClassFrame frame = cppClassFrame("struct", "", {}, attributePrefix, enum_cpp, {CppBase{base, Visibility::Public, /*omitAccessKeyword=*/true}});
    std::string out = frame.open;
    out += "    using " + base + "::Enum;\n";
    // Декларации членов + name-маппинг (hover) — единый helper с Variant.
    for (const MemberEmit& m : members) {
        emitStaticConstMember(out, output_idx, enum_cpp, m.member->name, *m.element);
    }
    // Таблица имя↔значение (для fromName/fromValue в trust::Enum); порядок = объявление (ordinal).
    // `static inline const` (C++17 inline-переменная): позволяет in-class инициализацию и для
    // НЕ-литеральных типов значений (Rational), инициализируемых в рантайме; fromName/fromValue
    // (не constexpr) читают её во время выполнения. Для литеральных типов тоже корректно.
    out += "    static inline const trust::EnumMember<" + valueCpp + "> kMembers[" + std::to_string(N) + "] = {";
    // Значения членов Enum — из реестра (memberValueCpp по типу значения); разбор значения-узла
    // (литеральность/безнарный член/диагностика «не реализовано») — единый helper с Variant.
    std::string defs;
    for (size_t idx = 0; idx < members.size(); ++idx) {
        const EnumMemberData& member = *members[idx].member;
        const AstNodeBase* valNode = nullptr;
        if (!resolveEnumVariantMemberValue(m_ectx, *members[idx].element, "enum", enum_trust, valNode)) {
            return;
        }
        const std::string val_str = memberValueCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), ed->valueType, member.value);
        if (idx) {
            out += ", ";
        }
        out += "{" + val_str + ", \"" + member.name + "\"}";
        const std::string defAttr =
            members[idx].element->attr != nullptr ? cppMemberDefinitionAttrPrefix(m_ectx.m_services.attrs(), *members[idx].element->attr) : std::string();
        appendStaticConstDefinition(defs, defAttr, enum_cpp, enum_cpp, member.name, val_str + ", " + std::to_string(idx));
    }
    out += "};\n";
    out += frame.close;
    out += defs;
    // Печать значения enum формат-строкой (`@print("{}", c)`): forward-объявление + объявление helper +
    // специализация `std::formatter` — в prepend-буфере (объявление до первого использования);
    // определение helper — сразу после типа, в его namespace (тип здесь уже полный).
    m_driver.m_includes.recordRequiredInclude("#include <format>");
    m_ectx.m_services.source().outputPrepend(output_idx, enumPrintPrologue(m_ectx.m_output.qualifiedCppName(enum_cpp), enum_cpp));
    out += enumPrintHelperDefinition(enum_cpp);
    // Маппинг имени типа: оффсет из каркаса (сразу после "struct ").
    if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, typeNameRange, frame.nameOffset, enum_trust, enum_cpp);
    }
    m_ectx.appendTo(output_idx, out);
}

// Эмиссия C-ABI-перечисления: `enum <tag> : <integralUnderlying> { MEMBER = value, ... };`.
// Значения членов вычислены семантикой (автоинкремент); имена членов — точные (C-идентичность).
// Фиксированный underlying = valueType обеспечивает детерминированный размер (R48).
void DeclEmitter::emitCEnum(std::string_view enum_trust, const DictLiteralNode& dict, TypeId enum_id, MapperFile output_idx, MapperRange typeNameRange,
                            std::string_view attributePrefix) {
    (void)attributePrefix; // C-enum не несёт C++-атрибутов объявления
    const auto* ed = m_ectx.m_services.readTypes().store().getTypeDataAs<EnumTypeData>(enum_id);
    if (!ed) {
        m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "C enum '{}' has no member data", enum_trust);
        return;
    }
    auto vn = m_driver.m_names.emitTypeName(ed->valueType);
    if (!vn) {
        m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for C enum '{}' value type", enum_trust);
        return;
    }
    const std::string underlying = std::move(*vn);
    const std::string enum_cpp = ed->cppName.empty() ? utils::cppDeclName(enum_trust) : ed->cppName;
    std::string out = "enum " + enum_cpp + " : " + underlying + " {";
    for (std::size_t i = 0; i < ed->members.size(); ++i) {
        if (i) {
            out += ", ";
        }
        out += ed->members[i].name + " = " + ed->members[i].value;
    }
    out += "};\n";
    if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, typeNameRange, static_cast<std::uint32_t>(std::string_view("enum ").size()), enum_trust, enum_cpp);
    }
    m_ectx.appendTo(output_idx, out);
}

// Эмиссия Variant-типа (значение-обёртка): `struct c_V : trust::Variant<c_V, Alts...> { ... }`.
// Член-альтернатива → своя альтернатива (payload-тип; bare → unit `trust::None`); член-константа остаётся
// константой уровня типа И даёт альтернативу своего типа (count сохраняется).
void DeclEmitter::emitVariantStruct(std::string_view variant_trust, const DictLiteralNode& dict, TypeId variant_id, MapperFile output_idx,
                                    MapperRange typeNameRange, std::string_view attributePrefix) {
    const std::string vcpp = utils::cppDeclName(variant_trust);
    const auto* vd = m_ectx.m_services.readTypes().store().getTypeDataAs<VariantTypeData>(variant_id);
    if (!vd) {
        m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "variant '{}' has no member data", variant_trust);
        return;
    }

    m_driver.m_includes.recordRequiredInclude("@trust/variant.hpp");

    // Один именованный контейнер записей (R14): член формы (реестр) + его C++-тип АЛЬТЕРНАТИВЫ +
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
            // рантайм-заголовок (`@trust/tuple.hpp`/`@trust/variant.hpp` и т.п.).
            auto cpp = m_driver.m_names.emitTypeName(member.type);
            if (!cpp) {
                m_ectx.m_services.report(dict.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for variant '{}' member '{}'",
                                         variant_trust, member.name);
                return;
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
    const CppClassFrame frame = cppClassFrame("struct", "", {}, attributePrefix, vcpp, {CppBase{baseCls, Visibility::Public, /*omitAccessKeyword=*/true}});
    std::string out = frame.open;
    out += "    using Base = " + baseCls + ";\n";
    out += "    using Variant = Base::Storage;\n";
    // Константы-члены уровня типа (альтернативы значения константами НЕ являются) — единый helper с Enum.
    for (const MemberEmit& m : members) {
        if (!m.member->alternative) {
            emitStaticConstMember(out, output_idx, m.cppType, m.member->name, *m.element);
        }
    }
    out += "    static constexpr int count() { return static_cast<int>(std::variant_size_v<Variant>); }\n";
    // Таблица имён альтернатив (для печати значения: имя по индексу активной альтернативы).
    out += "    static inline const char* const kMemberNames[" + std::to_string(members.size()) + "] = {";
    for (size_t i = 0; i < members.size(); ++i) {
        if (i) {
            out += ", ";
        }
        out += "\"" + members[i].member->name + "\"";
    }
    out += "};\n";
    out += frame.close;
    // Печать значения-варианта формат-строкой: prologue (formatter + forward) — в prepend (объявление
    // до первого использования); определение helper — сразу после типа (тип уже полный).
    m_driver.m_includes.recordRequiredInclude("#include <format>");
    m_ectx.m_services.source().outputPrepend(output_idx, printPrologue(m_ectx.m_output.qualifiedCppName(vcpp), vcpp, variantNameHelperName(vcpp)));
    out += variantPrintHelperDefinition(vcpp);

    // out-of-class определения — ТОЛЬКО для констант-членов: значение из РЕЕСТРА (единственный владелец,
    // R1); AST-элемент нужен лишь для attr/range и диагностики «нелитеральное значение не реализовано».
    // Формат — единый memberValueCpp.
    for (size_t i = 0; i < members.size(); ++i) {
        if (members[i].member->alternative) {
            continue;
        }
        // Единый разбор значения члена с common-helper'ом Enum (диагностика «не реализовано»).
        const AstNodeBase* valNode = nullptr;
        if (!resolveEnumVariantMemberValue(m_ectx, *members[i].element, "variant", variant_trust, valNode)) {
            return;
        }
        const std::string& rawValue = members[i].member->value;
        std::string val_str =
            rawValue.empty() ? std::to_string(i) : memberValueCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView(), members[i].member->type, rawValue);
        appendStaticConstDefinition(
            out, members[i].element->attr != nullptr ? cppMemberDefinitionAttrPrefix(m_ectx.m_services.attrs(), *members[i].element->attr) : std::string(),
            members[i].cppType, vcpp, members[i].member->name, val_str);
    }
    // Маппинг имени типа: оффсет из каркаса (сразу после "struct ").
    if (m_ectx.m_services.source().mappingActive() && !typeNameRange.begin.isInvalid()) {
        mapDeclaredName(output_idx, typeNameRange, frame.nameOffset, variant_trust, vcpp);
    }
    m_ectx.appendTo(output_idx, out);
}

// Декларация `static const <memberCpp> c_NAME;` члена Enum/Variant + name-маппинг (тип/имя — из
// реестра, диапазон — из AST-элемента того же порядка).
void DeclEmitter::emitStaticConstMember(std::string& out, MapperFile output_idx, std::string_view memberCpp, std::string_view trustName,
                                        const DictElement& element) {
    const std::string cname = utils::cppDeclName(trustName);
    // Атрибуты члена (deprecated/maybe_unused/unused/visibility/aligned/section) — перед
    // `static const` (валидная позиция C++-атрибутов для static data member).
    const std::string memberAttrs = element.attr != nullptr ? cppMemberAttrPrefix(m_ectx.m_services.attrs(), *element.attr) : std::string();
    out += "    " + memberAttrs + "static const ";
    out += memberCpp;
    out += " ";
    const auto nameOff = static_cast<uint32_t>(out.size());
    out += cname;
    out += ";\n";
    if (m_ectx.m_services.source().mappingActive() && !element.range.begin.isInvalid()) {
        mapDeclaredName(output_idx, element.range, nameOff, trustName, cname);
    }
}

// Эмиссия пользовательского Record-типа (Struct/Class): единый `struct Name [: public Base...] {
// поля; методы };`. Struct (Group::kStructs) дополнительно получает static_assert POD; Class
// (Group::kClassDefs) - нет (виртуальные/наследование допустимы). Все члены публичные.
void DeclEmitter::emitRecordDecl(const RecordDecl& rec, TypeId rec_id, MapperFile output_idx, MapperRange typeNameRange) {
    const std::string rec_cpp = utils::cppDeclName(rec.text());

    // Пользовательский шаблон-класс (`<T> :Box ::= :Class{...}`): заголовок
    // `template <typename T, ...>` и активные имена параметров на время эмиссии членов
    // (аннотации `: T` рендерятся как `T`; см. TypeNameResolver::emitTypeNameForNode).
    // Источник параметров — объявление (единый helper с функциями и обёртками нативных классов);
    // реестр хранит те же имена, поэтому `:T` и шапка совпадают.
    const CppTemplateParams tpl = cppTemplateParams(rec.m_templateParams);
    const std::vector<std::string>& paramNames = tpl.names;
    const std::string tplRequires = templateRequiresClause(rec.m_templateParams);
    const std::string tplHeader = tpl.header.empty() ? std::string() : tpl.header + tplRequires + "\n";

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
        m_ectx.m_services.report(rec.range(), trust::transpiler::DiagId::Codegen, "record '{}' has no member data", rec.text());
        return;
    }
    const bool isPod = m_ectx.m_services.readTypes().store().isStructType(rec_id);
    const bool recordIsTemplate = !paramNames.empty();

    // C++-имена типов полей (инклуды записывает emitTypeName). Тип поля - QualType:
    // квалификатор `const` объявленного поля уже сохранён семантикой. Ключ записи — `DeclId`
    // объявления поля (связь с членом AST по ключу, не по индексу; R14).
    std::vector<CppClassSpec::CppFieldSpec> fieldSpecs;
    fieldSpecs.reserve(fields->size());
    for (const auto& f : *fields) {
        auto tn = m_driver.m_names.emitTypeName(f.type);
        if (!tn) {
            m_ectx.m_services.report(rec.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ type for field '{}' of record '{}'", f.name,
                                     rec.text());
            return;
        }
        fieldSpecs.push_back(CppClassSpec::CppFieldSpec{f.declId, std::move(*tn), f.name});
    }
    // Базовые классы: C++-имена + вариант наследования (абстрактные маркеры `:Struct`/`:Class`
    // семантика в baseClasses не кладёт). Дефолт record-типа (C++ `struct`) — public.
    std::vector<CppBase> baseCpp;
    for (const BaseClass& b : m_ectx.m_services.readTypes().store().basesOf(rec_id)) {
        auto bn = m_driver.m_names.resolveCppTypeId(b.type);
        if (!bn) {
            m_ectx.m_services.report(rec.range(), trust::transpiler::DiagId::Codegen, "unable to generate C++ base type for record '{}'", rec.text());
            return;
        }
        baseCpp.push_back(CppBase{std::move(bn->first), b.access});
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
    spec.ownerTrustName = rec.text();
    spec.members = *rec.body();
    spec.fields = std::move(fieldSpecs);
    spec.podStruct = isPod;
    // POD-проверка - только для КОНКРЕТНЫХ Struct (не для шаблона: static_assert над шаблоном
    // невыразим/зависит от T). Для Struct-шаблонов assert эмитится на инстанциациях.
    if (isPod && paramNames.empty()) {
        m_driver.m_includes.recordRequiredInclude("#include <type_traits>");
        spec.trailer = podAssertText(rec_cpp, rec.text()) + "\n";
    }
    spec.typeNameRange = typeNameRange;
    emitCppClass(spec, output_idx);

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
    if (recordIsTemplate || !capabilityEnabled || !implementationNeeded) {
        return;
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
    const CppClassFrame frame = cppClassFrame(spec.keyword, spec.templateHeader, spec.namespaces, spec.attributePrefix, spec.className, spec.bases);
    std::string out = frame.open;
    out += spec.preamble;
    // Старт — Public (C++-default `struct`; у обёртки пролог уже вывел `public:`).
    Visibility currentAccess = Visibility::Public;

    for (const AstNodePtr& member : spec.members) {
        if (!member) {
            continue;
        }
        if (member->is<VarDecl>()) {
            const auto& vd = *member->as<VarDecl>();
            // Статический член: объявление `static <type> <name>;` в теле; определение — out-of-class
            // (`emitNativeStaticDataMembers`). Имя C++-символа — проекция владельца (R37/R53).
            if (std::string_view(vd.text()).find("::") != std::string_view::npos) {
                if (!vd.inferredType.isValid()) {
                    EXPECT(false && "static data member type must be materialized by semantic analysis (R39)");
                    continue;
                }
                auto staticType = m_driver.m_names.emitTypeName(vd.inferredType);
                if (!staticType || staticType->empty()) {
                    continue; // диагностика выдана единым принтером типа
                }
                emitAccessSection(out, output_idx, vd.visibility, currentAccess);
                out += "    static " + *staticType + " " + utils::cppDeclName(utils::shortNameOf(utils::bareName(vd.text()))) + ";\n";
                continue;
            }
            // Связь «член AST ↔ поле формы» — по КЛЮЧУ (`DeclId`), не по индексу (R14).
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
            out += "    " + fieldAttrs + fs->cppType + " ";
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
        // Заголовочный режим: тело остаётся здесь только если его нельзя вынести out-of-line
        // (член шаблона/шаблонный метод/`@[comptime]`); иначе — прототип (тело даст `.cppt`).
        if (m_ectx.m_mode.forwardDeclOnly && !methodBodyMustBeInHeader(method, spec.recordIsTemplate, m_ectx.m_services.attrs())) {
            emitAccessSection(out, output_idx, method.visibility, currentAccess);
            flushOutput(output_idx, out);
            m_driver.emitLeadingDocumentation(method, output_idx);
            generateFuncDeclToFile(method, output_idx, /*isMember=*/true,
                                   isCtorDtorMember(method, spec.ownerTrustName) ? std::string_view(spec.ownerTrustName) : std::string_view{});
            m_driver.emitTrailingDocumentation(method, output_idx);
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
    for (const std::string& ns : namespaces) {
        m_ectx.append(cppNamespaceOpen(ns, /*inlineForm=*/true));
    }
    bool emitted = false;
    for (const auto& member : members) {
        if (!member || !member->is<FuncDecl>()) {
            continue;
        }
        const auto& method = *member->as<FuncDecl>();
        if (!method.hasBody() || method.aliasKind() != AliasKind::None || method.bindsNativeCpp()) {
            continue;
        }
        if (methodBodyMustBeInHeader(method, recordIsTemplate, m_ectx.m_services.attrs())) {
            continue; // определение живёт в заголовке
        }
        // Default-аргументы уже выведены в прототипе заголовка - повтор в определении запрещён C++.
        generateFuncDeclToFile(method, m_ectx.m_output.out, /*isMember=*/true, ownerCpp, /*suppressDefaults=*/true);
        emitted = true;
    }
    if (emitted) {
        m_ectx.append("\n");
    }
    for (std::size_t i = 0; i < namespaces.size(); ++i) {
        m_ectx.append(cppNamespaceClose(/*inlineForm=*/true));
    }
}

void DeclEmitter::emitNativeStaticDataMembers(const std::vector<AstNodePtr>& members, TypeId ownerTypeId,
                                              const std::optional<std::vector<AstNodePtr>>& templateParams, MapperFile output_idx) {
    auto owner = m_driver.m_names.emitTypeName(ownerTypeId);
    if (!owner || owner->empty()) {
        return; // диагностика уже выдана единым принтером типа
    }
    // Определение статического данного класса-ШАБЛОНА — само шаблон: нужен `template <...>`,
    // владелец с аргументами `Box<T>`, активные типовые параметры (иначе `:T` не отрендерится).
    const CppTemplateParams tpl = cppTemplateParams(templateParams);
    const bool isTemplate = !tpl.names.empty();
    std::string templateHeader;
    std::string ownerArgs;
    std::optional<ActiveTemplateParamsGuard> templateGuard;
    if (isTemplate) {
        templateHeader = tpl.header + templateRequiresClause(templateParams) + "\n";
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
        // типом. Имя C++-символа — проекция владельца; отдельного имени-атрибута нет (R37/R53).
        if (std::string_view(vd.text()).find("::") == std::string_view::npos) {
            continue;
        }
        if (vd.initKind() != VarInitKind::Initialized || !vd.m_initializer) {
            continue; // объявление без определения (значение задаётся внешним заголовком)
        }
        EXPECT(vd.inferredType.isValid() && "static data member type must be materialized by semantic analysis (R39)");
        auto typeName = m_driver.m_names.emitTypeName(vd.inferredType);
        if (!typeName || typeName->empty()) {
            continue; // диагностика выдана единым принтером типа
        }
        const std::string memberName = utils::cppDeclName(utils::shortNameOf(utils::bareName(vd.text())));
        const std::string init = m_driver.renderExprToString(vd.m_initializer.get());
        if (isTemplate) {
            block += templateHeader; // каждое определение-шаблон несёт собственный заголовок
        }
        block += *typeName + " " + ownerSpelling + "::" + memberName + " = " + init + ";\n";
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
            m_ectx.m_services.report(cls.range(), trust::transpiler::DiagId::Codegen,
                                     "C++ attributes cannot be applied to native class '{}': no C++ declaration is generated for it", cls.text());
        }
    };
    // `std::vector`/`std::array` унифицируются с `:Array` — остаются проекцией, не обёрткой.
    if (m_ectx.m_services.target().isArrayUnifiedTemplate(base)) {
        reportUnemittedAttrs();
        return;
    }
    TypeId clsId = INVALID_TYPE_ID;
    if (typeDecl.m_left && typeDecl.m_left->is<IdentName>()) {
        clsId = typeDecl.m_left->as<IdentName>()->resolvedTypeId;
    }
    EXPECT(clsId != INVALID_TYPE_ID && "native class type must be resolved by semantic analysis");
    const bool builtinImpl = m_ectx.m_services.readTypes().store().isBuiltinType(clsId);
    // Реализация builtin, описывающая СВОЙ класс (базисы в синтаксисе либо метод с телом) —
    // генерируется; реализация только из нативных привязок — проекция на внешний C++-тип.
    const bool generatedBuiltin = builtinImpl && analysis::builtinImplGeneratesCppClass(cls, attrs);

    CppQualifiedParts classCpp;
    std::vector<CppBase> baseCppList;
    if (generatedBuiltin) {
        // C++-имя реализации (`trust::Str`) задаёт namespace и локальное имя класса; базисы —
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
                m_ectx.m_services.report(baseNode.type->range(), trust::transpiler::DiagId::Codegen,
                                         "base type of class '{}' is not resolved by semantic analysis", cls.text());
                return;
            }
            auto baseName = m_driver.m_names.resolveCppTypeId(baseId);
            if (!baseName.has_value()) {
                return; // диагностика выдана единым резолвером типов
            }
            baseCppList.push_back(CppBase{std::move(baseName->first), baseNode.access});
        }
    } else {
        if (builtinImpl) {
            reportUnemittedAttrs();
            return; // C++-тип/заголовок приходят извне (`@[include]`), дублировать класс нельзя
        }
        // Совпадение с нативным C++-именем — чистый алиас (решение семантики, не пересчёт).
        // У НАТИВНОГО ШАБЛОНА C++-имя хранится в факте `cppTemplate` (не `cppName`), у класса — в `cppName`.
        const std::string_view declaredCpp =
            cls.m_templateParams.has_value() ? m_ectx.cppFactsView().templateCppNameOf(clsId) : m_ectx.cppFactsView().declaredCppName(clsId);
        if (base == declaredCpp) {
            reportUnemittedAttrs();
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
    // База-обёртка с типовыми аргументами (`trust::Iterator<T>`): только у обёртки нативного типа —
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
    std::string tplHeader = recordIsTemplate ? tpl.header + templateRequiresClause(cls.m_templateParams) + "\n" : std::string();
    // Единый TrustLang-шаблон строк `<Elem> Str` транслируется в C++-шаблон с ДВУМЯ параметрами:
    // элемент + код семейства. Второй параметр — целевая деталь представления (различает StrWChar
    // и StrTChar при одинаковом C++-элементе); в языковой модели он производный.
    if (recordIsTemplate && generatedBuiltin && clsId == m_ectx.m_services.readTypes().store().builtinIdByName(type::Str)) {
        const std::size_t lastGt = tplHeader.rfind('>');
        if (lastGt != std::string::npos) {
            tplHeader.insert(lastGt, ", std::uint8_t Family");
        }
    }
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
        // должен неявно давать обёртку. Constraint `U == Base` не перехватывает посторонние типы
        // и не инстанцируется для некопируемых баз (AsyncPool).
        preamble += "    template <typename U>\n";
        preamble += "    requires std::is_same_v<std::remove_cvref_t<U>, " + primaryBase + ">\n";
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
    // (`.cppt`). Шаблонные и `@[comptime]` тела остаются inline в заголовке и сюда не попадают.
    if (m_ectx.m_mode.forwardDeclOnly || !typeDecl.m_right) {
        return;
    }
    const bool record = typeDecl.m_right->is<RecordDecl>();
    const bool nativeClass = typeDecl.m_right->is<ClassDecl>();
    if (!record && !nativeClass) {
        return;
    }
    TypeId recId = INVALID_TYPE_ID;
    if (typeDecl.m_left && typeDecl.m_left->is<IdentName>()) {
        recId = typeDecl.m_left->as<IdentName>()->resolvedTypeId;
    }
    std::string owner;
    std::vector<std::string> ownerNamespaces;
    bool recordIsTemplate = false;
    const std::vector<AstNodePtr>* members = nullptr;
    const std::optional<std::vector<AstNodePtr>>* templateParams = nullptr;
    if (record) {
        const auto& rec = static_cast<const RecordDecl&>(*typeDecl.m_right);
        if (!rec.hasBody()) {
            return;
        }
        // Шаблонность record — из объявления (AST), как в emitRecordDecl: реестр не второй источник.
        recordIsTemplate = !cppTemplateParams(rec.m_templateParams).names.empty();
        owner = utils::cppDeclName(rec.text());
        members = &(*rec.body());
        templateParams = &rec.m_templateParams;
    } else {
        const auto& cls = static_cast<const ClassDecl&>(*typeDecl.m_right);
        // Out-of-line тела есть только у СГЕНЕРИРОВАННОГО класса реализации builtin.
        const bool generated = recId != INVALID_TYPE_ID && m_ectx.m_services.readTypes().store().isBuiltinType(recId) &&
                               analysis::builtinImplGeneratesCppClass(cls, m_ectx.m_services.attrs());
        if (!generated) {
            // Нативный интерфейс (не генерируемый builtin): тела методов живут в заголовке владельца,
            // но определения статических данных — здесь (`.cppt`).
            emitNativeStaticDataMembers(cls.m_body, recId, cls.m_templateParams, m_ectx.m_output.out);
            return;
        }
        // Шаблонность класса — тот же критерий, что у record (непустые типовые имена).
        recordIsTemplate = !cppTemplateParams(cls.m_templateParams).names.empty();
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
    // Статические данные record/class: определение (инициализатор) — здесь (`.cppt`). Для шаблона
    // определение — само шаблон (template-заголовок + владелец с аргументами). Только ПОЛЬЗОВАТЕЛЬСКИЙ
    // record: у generated-builtin (`Str`) статические данные — члены нативного базиса (не эмитим здесь;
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
