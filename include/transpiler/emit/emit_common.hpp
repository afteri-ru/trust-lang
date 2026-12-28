#pragma once

// Общие низкоуровневые помощники кодогенерации, разделяемые эмиттерами и драйвером
// CppTranspiler: RAII-обёртка пары mapStart/mapStop, сборка операторов тела из узла-тела,
// форматирование скалярных значений членов Enum/Variant. Вынесены сюда, чтобы эмиттеры
// компилировались независимо (по одному TU на компонент).

#include "types/type_read.hpp"
#include "transpiler/emit/cpp_names.hpp"
#include "types/registry/type_predicates.hpp"
#include "transpiler/type/cpp_type_renderer.hpp"
#include "transpiler/type/type_cpp_facts_view.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/token.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "sourcemap/mapper.hpp"
#include "location/location.hpp"
#include "transpiler/emit/expr_emit_util.hpp"
#include "types/call.hpp"
#include "types/visibility.hpp"
#include "types/type/scope_role.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "target/cpp_name_parts.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// C++-литерал рантайм-идентификатора типа (`trust::TypeId::fromRaw(...)`) — единый формат для
/// кодогена дескрипторов (`type_decl_emit`) и runtime-проверок (`type_check_emit`).
[[nodiscard]] inline std::string runtimeTypeIdLiteral(TypeId id) {
    return std::format("trust::TypeId::fromRaw(0x{:016x}ULL)", id.raw());
}

/// Цель — инстанциация builtin `Optional<T>` (для `_` в позиции значения → `std::nullopt`).
/// Единственное правило «optional-цель» для кодогена (stmt: сброс `x = _`; expr: пустой аргумент).
[[nodiscard]] inline bool isOptionalCppTarget(const TypeReadModel& types, TypeId id) {
    return isOptionalInstanceType(id, types);
}

/// Встроенный маркер `optional` из реестра типов (обязан быть зарегистрирован).
[[nodiscard]] inline TypeId optionalBuiltinType(const TypeReadModel& types) {
    const std::optional<TypeId> optId = types.findType(type::Optional);
    EXPECT(optId.has_value() && "optional: builtin Optional type must be registered");
    return *optId;
}

/// C++-имя шаблона встроенного optional по выбранному в `.src` представлению
/// (`std::optional` при C++17+, `trust::Optional` в C++11/14-fallback).
[[nodiscard]] inline std::string optionalTemplateCpp(const TypeReadModel& types, const TypeCppFactsView& facts) {
    const std::string_view tpl = facts.nativeTemplateCppName(optionalBuiltinType(types));
    EXPECT(!tpl.empty() && "optional: C++ template name must be seeded");
    return std::string(tpl);
}

/// C++-тип `optional`-инстанса по выбранному представлению (без хардкода `std::optional`).
[[nodiscard]] inline std::string optionalTypeCpp(const TypeReadModel& types, const TypeCppFactsView& facts, std::string_view inner) {
    return optionalTemplateCpp(types, facts) + "<" + std::string(inner) + ">";
}

/// C++-литерал пустого optional (`_`): `std::nullopt` у std-представления, `trust::nullopt` у fallback.
[[nodiscard]] inline std::string optionalNulloptCpp(const TypeReadModel& types, const TypeCppFactsView& facts) {
    return optionalTemplateCpp(types, facts) == "std::optional" ? std::string("std::nullopt") : std::string("trust::nullopt");
}

/// RAII-обёртка пары mapStart/mapStop: mapStart в конструкторе, mapStop в деструкторе.
/// Гарантирует закрытие маппинга даже при раннем выходе (return/EXPECT). Некопируем.
/// Range для mapStop всегда совпадает с range, переданным в mapStart.
/// При невалидном range (isInvalid, напр. промежуточный токен раскрытого макроса) маппинг НЕ
/// создаётся: mapStart/mapStop не вызываются, валидность проверяется ДО обращения к мапперу
/// (маппер строгий). Проверка - isInvalid() (как в mapStart), а не isValid() (границы файла):
/// диапазон с offset за концом файла допустим (test-codegen строит такие вручную).
class MapperScope {
  public:
    MapperScope(SourceMapWriter& mapper, MapperRange range, MapperFile out, bool recordRange = true)
    : m_mapper(mapper)
    , m_range(range) {
        if (!m_range.isInvalid()) {
            m_mapper.mapStart(range, out, recordRange);
        }
    }
    ~MapperScope() {
        if (!m_range.isInvalid()) {
            m_mapper.mapStop(m_range);
        }
    }
    MapperScope(const MapperScope&) = delete;
    MapperScope& operator=(const MapperScope&) = delete;

  private:
    SourceMapWriter& m_mapper;
    MapperRange m_range;
};

/// Собрать операторы тела и диапазон блока из узла-тела
/// (ScopeBlock/Sequence → m_body + range блока; одиночный statement → сам узел).
inline void collectBodyStatements(const AstNodePtr& bodyNode, std::vector<AstNodePtr>& out, MapperRange& blockRange) {
    out.clear();
    blockRange = {};
    if (!bodyNode) {
        return;
    }
    // Блочный узел (ScopeBlock/sequence/ModuleNode) → его m_body + range; иначе - одиночный statement.
    // as_sequence() (virtual) устраняет kind/static_cast; Attr исключён через is_block_kind.
    if (is_block_kind(bodyNode->kind())) {
        out = bodyNode->as_sequence()->m_body;
        blockRange = bodyNode->range();
    } else {
        out.push_back(bodyNode);
        blockRange = bodyNode->range();
    }
}

/// True, если текущая позиция вывода — начало строки: вывод пуст, заканчивается '\n', или всё после
/// последнего '\n' — только пробелы/табуляции (отступ). Используется перед эмиссией документирующих
/// комментариев: не добавляет лишний перевод строки, если предыдущий statement уже позиционировал строку
/// (в т.ч. через отступ indentPrefix), и добавляет его, если комментарий «прилип» к хвосту строки.
inline bool outputAtLineStart(std::string_view body) noexcept {
    if (body.empty() || body.back() == '\n') {
        return true;
    }
    const size_t nl = body.rfind('\n');
    const std::string_view after = (nl == std::string_view::npos) ? body : body.substr(nl + 1);
    for (const char c : after) {
        if (c != ' ' && c != '\t') {
            return false;
        }
    }
    return true;
}

/// Проверяет, завершается ли тело функции явным return (для инжекта `return 0;` в entry-функцию).
inline bool bodyEndsWithReturn(const std::vector<AstNodePtr>& body) {
    return !body.empty() && body.back() && body.back()->kind() == ParserToken::Kind::ReturnStmt;
}

/// C++-литерал значения члена по типу: `std::string` "x" → "x", `std::wstring` 'x' → L"x", Rational num\den →
/// <C++-имя Rational>("num\den") (обратная косая экранируется; имя учитывает провайдера),
/// числовые/прочие как есть. Единый источник форматирования значений членов Enum/Variant
/// (строковое тело экранируется тем же helper'ом, что и литералы выражений).
inline std::string memberValueCpp(const TypeReadModel& reg, const TypeCppFactsView& facts, TypeId mt, std::string raw) {
    const TypeId mc = reg.store().desugaredTypeId(mt);
    const TypeId sc = reg.store().desugaredTypeId(reg.getType(type::String));
    const TypeId sw = reg.store().desugaredTypeId(reg.getType(type::WString));
    const TypeId rat = reg.store().desugaredTypeId(reg.getType(type::Rational));
    if (mc == sc) {
        return "\"" + escapeCppStringBody(raw) + "\"";
    }
    if (mc == sw) {
        return "L\"" + escapeCppStringBody(raw) + "\"";
    }
    if (mc == rat) {
        std::string esc;
        esc.reserve(raw.size() * 2);
        for (const char c : raw) {
            if (c == '\\') {
                esc += "\\\\";
            } else {
                esc += c;
            }
        }
        auto cpp = CppTypeRenderer(reg, facts).render(mc);
        if (!cpp) {
            FAULT("memberValueCpp: no C++ name for the member type: {}", cpp.error());
        }
        return *cpp + "(\"" + esc + "\")";
    }
    // Числовые значения: срезаем разделители разрядов '_' (целевой C++ не принимает `10_000`).
    return stripDigitSeparators(raw);
}

/// Текст C++-проверки POD для Struct-типа. ЕДИНЫЙ источник: объявление Struct и инстанциация
/// Struct-шаблона печатают одну и ту же формулировку (диагностика C++ одинакова).
inline std::string podAssertText(std::string_view cppName, std::string_view trustName) {
    const std::string cpp(cppName);
    return "static_assert(std::is_trivial_v<" + cpp + "> && std::is_standard_layout_v<" + cpp + ">, \"trust: Struct '" + std::string(trustName) +
           "' must be POD\");";
}

/// Элемент литерала словаря/коллекции (имя/метка, узел значения, тип из семантики, диапазон).
/// Единый источник чтения элементов `m_body` (ElementMember) для кодогенерации словарей/диапазонов и
/// членов Enum/Variant (диапазон нужен name-маппингу членов).
struct DictElement {
    std::string name;         ///< имя/метка элемента ("" - позиционный)
    const AstNodeBase* value; ///< узел значения (nullptr - пустой элемент)
    QualType resultType;      ///< тип значения (из семантики; identity + квалификаторы)
    MapperRange range;        ///< исходный диапазон элемента (ElementMember)
    const AstNodeAttr* attr;  ///< атрибуты элемента-ElementMember (nullptr - нет)
};

/// Режим именования/значения элемента `m_body`:
/// - `kRaw` — имя = текст ElementMember, значение = `m_value` (обычный словарь/коллекция);
/// - `kSumMember` — имя члена сумы через `enumVariantMemberName`, значение БЕЗНАРНОГО члена
///   (`HIGH`) обнуляется (там Ident — это имя, а не значение).
enum class DictElementNaming { kRaw, kSumMember };

/// Собирает элементы литерала (`DictLiteralNode::m_body`) в единый список DictElement. Пропускает
/// не-ElementMember элементы. ЕДИНЫЙ сборщик для эмиттеров выражений (dict/typed construction), диапазонов и
/// объявлений Enum/Variant (различие — `DictElementNaming`, а не второй копией цикла).
inline std::vector<DictElement> dictElements(const DictLiteralNode& n, DictElementNaming naming = DictElementNaming::kRaw) {
    const bool sumMember = naming == DictElementNaming::kSumMember;
    std::vector<DictElement> out;
    out.reserve(n.m_body.size());
    for (const auto& el : n.m_body) {
        if (!el || !el->is<ElementMember>()) {
            continue;
        }
        const auto& a = static_cast<const ElementMember&>(*el);
        if (sumMember) {
            const bool bareMember = isBareEnumVariantMember(a);
            out.push_back(DictElement{enumVariantMemberName(a), bareMember ? nullptr : a.m_value.get(), a.resultType, a.range(), a.as_attr()});
        } else {
            out.push_back(DictElement{std::string(a.text()), a.m_value.get(), a.resultType, a.range(), a.as_attr()});
        }
    }
    return out;
}

/// Элемент литерала по ИМЕНИ члена — связь «член формы (реестр) ↔ элемент AST» по ключу, а не по
/// индексу двух контейнеров ([fact.no-ordinal-coupling]: ordinal coupling запрещён). nullptr — элемента с таким именем
/// в литерале нет (нарушение инварианта вызывающим; вызывающий обязан дать EXPECT/FAULT).
inline const DictElement* dictElementByName(const std::vector<DictElement>& elements, std::string_view name) {
    for (const DictElement& element : elements) {
        if (element.name == name) {
            return &element;
        }
    }
    return nullptr;
}

/// Элементы AST-литерала Enum/Variant в порядке ЧЛЕНОВ РЕЕСТРА, найденные по ИМЕНИ ([fact.no-ordinal-coupling]).
/// Единая сверка «реестр ↔ AST»: число и имена обязаны совпасть (иначе EXPECT). Возвращает
/// СОБСТВЕННЫЙ вектор (копии): вызывающий держит его живым, указатели на элементы остаются валидны.
inline std::vector<DictElement> enumVariantRegistryOrder(const DictLiteralNode& dict, const std::vector<std::string>& memberNames) {
    const std::vector<DictElement> elements = dictElements(dict, DictElementNaming::kSumMember);
    EXPECT(elements.size() == memberNames.size() && "enum/variant declaration: AST member list and registry member list must agree");
    std::vector<DictElement> ordered;
    ordered.reserve(memberNames.size());
    for (const std::string& name : memberNames) {
        const DictElement* element = dictElementByName(elements, name);
        EXPECT(element != nullptr && "enum/variant declaration: AST and registry members must agree by name");
        ordered.push_back(*element);
    }
    return ordered;
}

/// Документирующие комментарии: маркер хвостового дока (`///<`, `##<`, `/**<`) — часть текста
/// владельца (`AstNodeBase::documentation`); отдельного поля «вид дока» нет ([fact.owner]/[antipatterns.forbidden]).
[[nodiscard]] inline bool isTrailingDocLine(std::string_view line) noexcept {
    return line.starts_with("///<") || line.starts_with("##<") || line.starts_with("/**<") || line.starts_with("/*!<");
}

/// C++-валидная форма строки дока: `##` → `///` (`#` в C++ — препроцессор).
[[nodiscard]] inline std::string cppDocLine(std::string_view line) {
    if (line.starts_with("##")) {
        return "///" + std::string(line.substr(2));
    }
    return std::string(line);
}

/// Строки документации одной группы в порядке исходника: `trailing` — хвостовые (`///<`), иначе
/// ведущие. Пустые строки не включаются. Проекция считается из текста владельца при каждом запросе.
[[nodiscard]] inline std::vector<std::string> documentationLines(std::string_view documentation, bool trailing) {
    std::vector<std::string> lines;
    std::size_t pos = 0;
    bool inTrailingBlock = false;
    while (!documentation.empty() && pos <= documentation.size()) {
        const std::size_t nl = documentation.find('\n', pos);
        const std::string_view line = (nl == std::string_view::npos) ? documentation.substr(pos) : documentation.substr(pos, nl - pos);
        const bool trailingBlockStart = line.starts_with("/**<") || line.starts_with("/*!<");
        const bool lineIsTrailing = inTrailingBlock || trailingBlockStart || isTrailingDocLine(line);
        if (!line.empty() && lineIsTrailing == trailing) {
            lines.push_back(cppDocLine(line));
        }
        if (trailingBlockStart && line.find("*/") == std::string_view::npos) {
            inTrailingBlock = true;
        } else if (inTrailingBlock && line.find("*/") != std::string_view::npos) {
            inTrailingBlock = false;
        }
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
    return lines;
}

/// C++-имя, разложенное на namespace-сегменты и собственное имя сущности.
/// ЕДИНАЯ точка разбора `ns::sub::name` — `target/cpp_name_parts.hpp` (общая с семантикой).
/// Плоские C++-namespace-сегменты уже открытых областей: `OutputState::namespaceStack` хранит готовые
/// пути (целевой кодек `target/cpp_name_codec.hpp`), в т.ч. многосегментные (`a::b`), поэтому каждый путь разбивается
/// на сегменты. Порядок — от внешней области к внутренней.
[[nodiscard]] inline std::vector<std::string> openNamespaceSegments(const std::vector<std::string>& namespaceStack) {
    std::vector<std::string> segments;
    for (const std::string& path : namespaceStack) {
        const CppQualifiedParts parts = splitCppName(path);
        segments.insert(segments.end(), parts.namespaces.begin(), parts.namespaces.end());
        // `splitCppName` отдаёт последний сегмент в `name` (путь-область без хвостового имени) —
        // для namespace-пути он тоже сегмент namespace.
        if (!parts.name.empty()) {
            segments.push_back(parts.name);
        }
    }
    return segments;
}

/// Строковая форма namespace-пути из сегментов (`a` + `b` → `a::b`) — для диагностик.
/// Открытие C++-namespace-сегмента. `inlineForm` — определение продолжается на той же строке
/// (`namespace ns { `, напр. определение функции/метода), иначе сегмент открывается со своей
/// строки (`namespace ns {\n`, напр. класс/переменная). ЕДИНАЯ точка форматирования.
[[nodiscard]] inline std::string cppNamespaceOpen(std::string_view ns, bool inlineForm) {
    return inlineForm ? ("namespace " + std::string(ns) + " { ") : ("namespace " + std::string(ns) + " {\n");
}

/// Закрытие C++-namespace-сегмента — обратная пара к cppNamespaceOpen.
[[nodiscard]] inline std::string cppNamespaceClose(bool inlineForm) {
    return inlineForm ? std::string(" }") : std::string("}\n");
}

// ---- Стандартные C++-атрибуты объявлений ------------------------------------------------
// Один владелец C++-спеллинга стандартных/GNU-атрибутов: все эмиттеры собирают префикс/суффикс
// через эти функции. ISO-атрибуты печатаются как [[...]], GNU-набор — как [[gnu::...]].
// Причина/строка-аргумент экранируются единым utils::escapeCppString.
struct CppAttrSource {
    const AttrPool* pool = nullptr;
    const AstNodeAttr* first = nullptr;
    const AstNodeAttr* second = nullptr;

    [[nodiscard]] bool has(std::string_view name) const {
        if (pool == nullptr) {
            return false;
        }
        for (const AstNodeAttr* node : {first, second}) {
            if (node != nullptr && node->has_attr(*pool, name)) {
                return true;
            }
        }
        return false;
    }

    /// Первый непустой аргумент атрибута (nullptr — атрибута/аргумента нет).
    [[nodiscard]] const std::string* arg(std::string_view name) const {
        if (pool == nullptr) {
            return nullptr;
        }
        for (const AstNodeAttr* node : {first, second}) {
            if (node == nullptr) {
                continue;
            }
            if (const std::string* value = firstAttrArg(*pool, *node, name)) {
                return value;
            }
        }
        return nullptr;
    }
};

inline std::string cppQuoted(std::string_view value) {
    return "\"" + utils::escapeCppString(value) + "\"";
}

/// [[name]] / [[name("reason")]]; reason — необязательный первый аргумент.
inline std::string cppStdAttr(const CppAttrSource& src, std::string_view name, std::string_view cpp) {
    if (!src.has(name)) {
        return {};
    }
    std::string out = "[[";
    out += cpp;
    if (const std::string* reason = src.arg(name)) {
        out += "(";
        out += cppQuoted(*reason);
        out += ")";
    }
    out += "]] ";
    return out;
}

/// [[gnu::name]]; аргументов нет.
inline std::string cppGnuAttr(const CppAttrSource& src, std::string_view name, std::string_view cpp) {
    if (!src.has(name)) {
        return {};
    }
    std::string out = "[[gnu::";
    out += cpp;
    out += "]] ";
    return out;
}

/// [[gnu::visibility("default")]]. Принудительная default-видимость экспортируемого символа:
/// при глобальном `-fvisibility=hidden` `@[export@]` обязан публиковать символ (эмитится
/// кодогеном, если явный `@[visibility@]` не задан). См. `@[export@]` в decl_func/decl_var.
[[nodiscard]] inline std::string cppDefaultVisibilityAttr() {
    return "[[gnu::visibility(\"default\")]] ";
}

/// [[gnu::name("arg")]]; строковый аргумент обязателен (семантика проверила наличие).
inline std::string cppGnuAttrString(const CppAttrSource& src, std::string_view name, std::string_view cpp) {
    if (!src.has(name)) {
        return {};
    }
    const std::string* value = src.arg(name);
    EXPECT(value != nullptr && !value->empty() && "string-argument GNU attribute must be validated by semantic analysis");
    std::string out = "[[gnu::";
    out += cpp;
    out += "(";
    out += cppQuoted(*value);
    out += ")]] ";
    return out;
}

/// [[gnu::aligned(N)]]; числовой аргумент эмитится как есть (семантика проверила значение).
inline std::string cppGnuAttrAligned(const CppAttrSource& src) {
    if (!src.has(attr::Aligned)) {
        return {};
    }
    const std::string* value = src.arg(attr::Aligned);
    EXPECT(value != nullptr && !value->empty() && "aligned attribute argument must be validated by semantic analysis");
    return "[[gnu::aligned(" + *value + ")]] ";
}

/// Функциональные атрибуты: ISO (nodiscard/deprecated/maybe_unused/noreturn) + GNU (always_inline,
/// noinline, flatten, used, unused, visibility, section, hot, cold). Порядок стабилен.
/// `[[noreturn]]` — тоже стандартный атрибут объявления: печатается здесь, а не в decl-specifiers,
/// иначе комбинация с `virtual` даёт `virtual [[noreturn]]` (невалидный C++).
[[nodiscard]] inline std::string cppFuncAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    std::string out;
    out += cppStdAttr(src, attr::NoDiscard, "nodiscard");
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppGnuAttr(src, attr::AlwaysInline, "always_inline");
    out += cppGnuAttr(src, attr::NoInline, "noinline");
    out += cppGnuAttr(src, attr::Flatten, "flatten");
    out += cppGnuAttr(src, attr::Used, "used");
    out += cppGnuAttr(src, attr::Unused, "unused");
    out += cppGnuAttrString(src, attr::Visibility, "visibility");
    out += cppGnuAttrString(src, attr::Section, "section");
    out += cppGnuAttr(src, attr::Hot, "hot");
    out += cppGnuAttr(src, attr::Cold, "cold");
    out += cppStdAttr(src, attr::NoReturn, "noreturn");
    return out;
}

/// Атрибуты объявления типа (record/enum/variant/класс). Эмитятся ПОСЛЕ ключевого слова
/// (`struct [[...]] Name`): clang отвергает стандартные атрибуты перед `struct`.
[[nodiscard]] inline std::string cppTypeAttrPrefix(const AttrPool& pool, const AstNodeAttr& node, const AstNodeAttr* secondary = nullptr) {
    const CppAttrSource src{&pool, &node, secondary};
    std::string out;
    out += cppStdAttr(src, attr::NoDiscard, "nodiscard");
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppGnuAttrString(src, attr::Visibility, "visibility");
    out += cppGnuAttrAligned(src);
    out += cppGnuAttr(src, attr::Packed, "packed");
    return out;
}

/// Атрибуты объявления переменной (не поля): префикс перед C++-типом.
[[nodiscard]] inline std::string cppVarAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    std::string out;
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppGnuAttrString(src, attr::Visibility, "visibility");
    out += cppGnuAttrAligned(src);
    out += cppGnuAttr(src, attr::Used, "used");
    out += cppGnuAttr(src, attr::Unused, "unused");
    out += cppGnuAttrString(src, attr::Section, "section");
    return out;
}

/// Атрибуты нестатического поля: префикс перед типом (no_unique_address/aligned/packed/
/// deprecated/maybe_unused). gnu::unused для поля печатается ПОСЛЕ имени (см. суффикс).
[[nodiscard]] inline std::string cppFieldAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    std::string out;
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppStdAttr(src, attr::NoUniqueAddress, "no_unique_address");
    out += cppGnuAttrAligned(src);
    out += cppGnuAttr(src, attr::Packed, "packed");
    return out;
}

/// Атрибуты параметра: префикс типа (maybe_unused); gnu::unused — суффикс после имени.
[[nodiscard]] inline std::string cppParamAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    return cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
}

/// Суффикс после имени декларатора: `[[gnu::unused]]` (clang требует позицию после декларатора
/// для полей/параметров). Пустая строка — атрибута нет.
[[nodiscard]] inline std::string cppTrailingAttrSuffix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    if (!src.has(attr::Unused)) {
        return {};
    }
    return " [[gnu::unused]]";
}

/// Атрибуты члена `:Enum`/`:Variant` (static const член генерируемого struct): префикс перед
/// `static const`. `gnu::used` сюда НЕ входит — он допустим только на определяющей декларации
/// (out-of-class definition), см. cppMemberDefinitionAttrPrefix.
[[nodiscard]] inline std::string cppMemberAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    std::string out;
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppGnuAttr(src, attr::Unused, "unused");
    out += cppGnuAttrString(src, attr::Visibility, "visibility");
    out += cppGnuAttrAligned(src);
    out += cppGnuAttrString(src, attr::Section, "section");
    return out;
}

/// Атрибуты перечислителя CPlain-`:Enum` (позиция ПОСЛЕ имени): только применимые к C++
/// enumerator (deprecated/maybe_unused/unused/visibility/aligned); `section`/`used` — свойства
/// переменной и на перечислителе невыразимы (семантика диагностирует `-Wenum-member-attr`).
[[nodiscard]] inline std::string cppEnumMemberAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    std::string out;
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    out += cppGnuAttr(src, attr::Unused, "unused");
    out += cppGnuAttrString(src, attr::Visibility, "visibility");
    out += cppGnuAttrAligned(src);
    return out;
}

/// Атрибут, который C++ принимает только на ОПРЕДЕЛЕНИИ static-члена (`[[gnu::used]]`):
/// на не-определяющей декларации clang игнорирует его (warning-as-error).
[[nodiscard]] inline std::string cppMemberDefinitionAttrPrefix(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    return cppGnuAttr(src, attr::Used, "used");
}

/// Ветвь `if`: `if (cond) [[likely]] {` / `[[unlikely]]` (взаимоисключение проверяет семантика).
[[nodiscard]] inline std::string cppIfBranchAttr(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    if (src.has(attr::Likely) && src.has(attr::Unlikely)) {
        EXPECT(false && "likely and unlikely are mutually exclusive (semantic analysis must reject this)");
    }
    if (src.has(attr::Likely)) {
        return " [[likely]]";
    }
    if (src.has(attr::Unlikely)) {
        return " [[unlikely]]";
    }
    return {};
}

/// Ветвь `if`: `if constexpr (cond)` — присутствие `@[comptime@]` помечает compile-time ветвь
/// (невыбранная ветвь отбрасывается до типовой проверки и кодогена, как в C++ `if constexpr`).
[[nodiscard]] inline std::string cppIfConstexpr(const AttrPool& pool, const AstNodeAttr& node) {
    const CppAttrSource src{&pool, &node};
    if (src.has(attr::Comptime)) {
        return "constexpr ";
    }
    return {};
}

/// Атрибуты номинального тип-алиаса (`::=`, эмитится как `using`): deprecated/maybe_unused.
/// Размещение — после имени алиаса, перед `=`.
[[nodiscard]] inline std::string cppTypeAliasAttrPrefix(const AttrPool& pool, const AstNodeAttr& node, const AstNodeAttr* secondary = nullptr) {
    const CppAttrSource src{&pool, &node, secondary};
    std::string out;
    out += cppStdAttr(src, attr::Deprecated, "deprecated");
    out += cppStdAttr(src, attr::MaybeUnused, "maybe_unused");
    return out;
}
/// База C++-класса для `cppClassFrame`: C++-имя + вариант наследования (порядок = порядок баз).
struct CppBase {
    std::string name;
    Visibility access{Visibility::Public};
    /// true — имя базиса печатается БЕЗ спецификатора доступа (рантайм-базис `trust::Enum<...>`:
    /// наследование всегда публичное, `public` избыточен).
    bool omitAccessKeyword = false;
    /// true — виртуальное наследование C++ (`@[virtual@]` перед базой): печатается `virtual public Base`.
    bool isVirtual = false;
};

/// Каркас C++-класса — ЕДИНЫЙ для пользовательского Record и обёртки/generated builtin-класса:
///   open  = [template<...>\n][namespace ns {\n]*<keyword> Name[ : <access> B, ...] {\n
///   close = `};\n` + `}\n` на каждый namespace-сегмент
/// `nameOffset` — смещение локального C++-имени класса внутри `open` (для source-map).
struct CppClassFrame {
    std::string open;
    std::string close;
    uint32_t nameOffset = 0;
};

[[nodiscard]] inline CppClassFrame cppClassFrame(std::string_view keyword, std::string_view templateHeader, const std::vector<std::string>& namespaces,
                                                 std::string_view attributes, std::string_view className, const std::vector<CppBase>& bases,
                                                 bool isFinal = false) {
    CppClassFrame frame;
    for (const std::string& ns : namespaces) {
        frame.open += "namespace " + ns + " {\n";
    }
    // Шаблонная шапка — ВНУТРИ namespace: `template<...>` перед `namespace` относился бы к
    // несуществующему классу в глобальной области (невалидный C++).
    frame.open += templateHeader;
    frame.open += std::string(keyword) + " ";
    // Стандартные clang-совместимые атрибуты типа стоят ПОСЛЕ ключевого слова:
    // `struct [[nodiscard]] Name`. Атрибуты включают завершающий пробел (см. cppTypeAttrPrefix).
    frame.open += attributes;
    frame.nameOffset = static_cast<uint32_t>(frame.open.size());
    frame.open += className;
    if (isFinal) {
        frame.open += " final";
    }
    if (!bases.empty()) {
        frame.open += " : ";
        for (std::size_t i = 0; i < bases.size(); ++i) {
            if (i != 0) {
                frame.open += ", ";
            }
            if (bases[i].isVirtual && !bases[i].omitAccessKeyword) {
                frame.open += "virtual ";
            }
            if (!bases[i].omitAccessKeyword) {
                frame.open += visibilityKeyword(bases[i].access);
                frame.open += " ";
            }
            frame.open += bases[i].name;
        }
    }
    frame.open += " {\n";
    frame.close = "};\n";
    for (std::size_t i = 0; i < namespaces.size(); ++i) {
        frame.close += cppNamespaceClose(/*inlineForm=*/false);
    }
    return frame;
}

/// Тип-владелец статического члена нативного класса (`m_nativeOwner` объявления-цели);
/// INVALID_TYPE_ID — ссылка не является таким членом.
inline TypeId nativeStaticOwner(const IdentName& ident) {
    const AstNodeBase* decl = ident.resolvedDecl;
    if (decl == nullptr || !(decl->is<VarDecl>() || decl->is<FuncDecl>())) {
        return INVALID_TYPE_ID;
    }
    // Статическим членом может быть только объявление (Decl-наследник).
    return static_cast<const Decl*>(decl)->m_nativeOwner;
}

/// Вид сущности в C++-пространстве имён (влияет на форму имени, не на namespace-квалификацию).
enum class CppEntityKind : uint8_t {
    kType,     ///< тип: `ns::Point`
    kFunction, ///< функция: `ns::f`
    kValue,    ///< переменная/статический член: `ns::x`
    kField,    ///< поле/член экземпляра: `field` (без namespace)
    kOperator, ///< оператор: `operator<sym>`
    kEntry,    ///< entry-функция модуля: сырое имя
};

/// ЕДИНАЯ точка вычисления C++-имени (кодоген + экспорт модуля + forward-decl):
/// `ns::f` → `ns::f`, `ns::Class::field` → `ns::Class::field`, `::f` → `f`.
/// Нативные имена - C++-символ как есть (снимается только `%`). `nameToCpp` получает
/// только ОДИН сегмент: квалифицированное имя разбирается здесь (иначе `ns::x` был бы экранирован).
/// Модуль в имя НЕ входит: изоляция одноимённых экспортов разных модулей - ответственность
/// программиста через области имён `ns:: { ... }` (ABI полностью совместим с C++).
inline std::string cppName(const TypeReadModel& reg, std::string_view trustName, CppEntityKind kind) {
    // C++-написание оператора — целевой кодек контракта цели ([target.facts-owner]): здесь только не-операторы.
    EXPECT(kind != CppEntityKind::kOperator && "cppName: operator spelling belongs to the target contract (CppEmitContext::cppName)");
    if (kind == CppEntityKind::kEntry) {
        return std::string(trustName);
    }
    // Dot-сигил экземплярного члена (`.name`) — маркер ОБЪЯВЛЕНИЯ, в C++-имя не входит (C++-идентификатор
    // не начинается с '.'): единый срез здесь покрывает и член класса, и поле.
    const std::string_view bare = utils::stripMemberDotSigil(trustName);
    if (kind == CppEntityKind::kField) {
        return utils::cppIdent(bare);
    }
    return qualifiedCppName(reg, bare);
}

/// ЕДИНЫЙ кодек C++-имени аксессора default-аргумента: детерминирован от `(DeclId, slot)`.
/// Аксессор определяется в области объявления (`inline` для свободной функции, `static` для метода),
/// поэтому у клиента он вызывается как `<scope>::<accessorName>()`. Имя содержит `ownerHash/ordinal`,
/// т.е. уникально между модулями и перегрузками одного имени.
[[nodiscard]] inline std::string defaultAccessorName(DeclId decl, std::uint32_t slot) {
    EXPECT(decl.isValid() && "default accessor requires a declaration identity");
    return "trust_default_" + std::to_string(decl.ownerHash()) + "_" + std::to_string(decl.ordinal()) + "_" + std::to_string(slot);
}

/// Тип вложен в тело класса/record-владельца (последний сегмент namespacePath — TypeScope).
[[nodiscard]] inline bool isNestedTypeInOwner(const TypeReadModel& reg, TypeId id) noexcept {
    const auto& roles = reg.store().scopeRoles(reg.store().desugaredTypeId(id));
    return !roles.empty() && roles.back() == TypeScopeRole::kTypeScope;
}

/// Имя синтетического helper-метода перечисления (`count`/`fromName`/`fromValue`).
[[nodiscard]] inline bool isEnumHelperMethodName(std::string_view name) noexcept {
    return name == enum_helper::Count || name == enum_helper::FromName || name == enum_helper::FromValue;
}

/// C++-имя helper-функции C-представления перечисления (`count`/`fromName`/`fromValue`):
/// верхний уровень — свободная функция в области имени enum (`<EnumCpp>$::<helper>`), вложенный —
/// статический член класса-владельца (`<OwnerCpp>::<EnumShort>_<helper>`).
[[nodiscard]] inline std::string cEnumHelperCpp(const std::string& enumCpp, bool nested, std::string_view helperName) {
    if (!nested) {
        return enumCpp + "$::" + std::string(helperName);
    }
    const std::size_t sep = enumCpp.rfind("::");
    EXPECT(sep != std::string::npos && "nested enum C++ name must be qualified");
    const std::string owner = enumCpp.substr(0, sep);
    const std::string shortName = enumCpp.substr(sep + 2);
    return owner + "::" + shortName + "_" + std::string(helperName);
}

} // namespace trust
