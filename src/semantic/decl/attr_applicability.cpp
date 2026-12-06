#include "semantic/diag.hpp"

#include "semantic/decl/attr_applicability.hpp"

#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "attrs/attr_pool.hpp"
#include "ast/enum_variant_decl.hpp"
#include "ast/token_base.hpp"
#include "diag/diag.hpp"
#include "session/context.hpp"
#include "target/cpp_standard.hpp"
#include "target/cpp_include.hpp"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace trust {
namespace semantic {

namespace {

constexpr std::uint32_t bit(AttrCarrier carrier) noexcept {
    return 1u << static_cast<unsigned>(carrier);
}

using Bits = std::uint32_t;

enum class ArgKind : std::uint8_t { None, Visibility, Alignment, Section, CppStandard };

struct Rule {
    std::string_view m_name;
    Bits m_carriers;
    ArgKind m_arg = ArgKind::None;
};

constexpr Bits kFunc = bit(AttrCarrier::Function) | bit(AttrCarrier::Method);
constexpr Bits kVar = bit(AttrCarrier::Variable) | bit(AttrCarrier::StaticMember);
constexpr Bits kLocalVar = bit(AttrCarrier::LocalVariable);
constexpr Bits kField = bit(AttrCarrier::Field);
constexpr Bits kType = bit(AttrCarrier::Type);
constexpr Bits kAlias = bit(AttrCarrier::TypeAlias);
constexpr Bits kParam = bit(AttrCarrier::Parameter);
constexpr Bits kMember = bit(AttrCarrier::EnumMember);

/// Максимальное выравнивание `@[aligned(N)]`: 2^28 — предел объектного файла g++ из целевой
/// матрицы (clang допускает 2^32); большее значение даёт невалидный целевой C++.
constexpr std::uint64_t kMaxAlignment = std::uint64_t{1} << 28;

constexpr Rule kRules[] = {
    // ISO C++ standard attributes.
    {attr::NoDiscard, kFunc | kType, ArgKind::None},
    {attr::Deprecated, kFunc | kVar | kLocalVar | kField | kType | kAlias | kMember, ArgKind::None},
    {attr::MaybeUnused, kFunc | kVar | kLocalVar | kField | kParam | kType | kAlias | kMember, ArgKind::None},
    {attr::NoUniqueAddress, kField, ArgKind::None},
    {attr::Likely, bit(AttrCarrier::IfStatement), ArgKind::None},
    {attr::Unlikely, bit(AttrCarrier::IfStatement), ArgKind::None},
    // GNU vendor attributes.
    {attr::Inline, kFunc, ArgKind::None},
    {attr::AlwaysInline, kFunc, ArgKind::None},
    {attr::NoInline, kFunc, ArgKind::None},
    {attr::Flatten, kFunc, ArgKind::None},
    // Горячесть пути читает cost-model `Optimize`, поэтому применима только к объявлению функции.
    {attr::Hot, kFunc, ArgKind::None},
    {attr::Cold, kFunc, ArgKind::None},
    // `used` требует non-local storage и выражается только у функции/модульной переменной/члена
    // enum-variant; на static-члене пользовательского класса объявление не эмитится (`used` игнорируется clang).
    {attr::Used, kFunc | bit(AttrCarrier::Variable) | kMember, ArgKind::None},
    {attr::Unused, kFunc | kVar | kLocalVar | kField | kParam | kMember, ArgKind::None},
    {attr::Visibility, kFunc | bit(AttrCarrier::Variable) | kType | kMember, ArgKind::Visibility},
    {attr::Aligned, bit(AttrCarrier::Variable) | kLocalVar | kField | kType | kMember, ArgKind::Alignment},
    {attr::Packed, kField | kType, ArgKind::None},
    {attr::Section, kFunc | bit(AttrCarrier::Variable) | kMember, ArgKind::Section},
    // Языковые атрибуты с C++-проявлением: применимость — здесь (единый владелец «атрибут ×
    // носитель»); проверки тела/аргументов остаются в своих проходах (function_attrs и др.).
    // `const` на type-использовании ЗНАЧИМ: `x : @[const] Int32` → const-переменная.
    // На ТИПЕ ВОЗВРАТА `^`/`@[const]` задаёт const-возврат (`@[reftype("ptr")@] Char^` → `const char*`).
    {attr::Const,
     kVar | kLocalVar | kField | kParam | bit(AttrCarrier::Method) | bit(AttrCarrier::TypeUsage) | bit(AttrCarrier::NativeMember) |
         bit(AttrCarrier::ReturnType),
     ArgKind::None},
    // `@[mutable]` — только на ПОЛЕ (→ C++ `mutable`, запись разрешена из const-метода).
    // Отдельной отметки для методов нет: метод — const при `^`/`@[const]`, иначе мутирующий.
    {attr::Mutable, kField, ArgKind::None},
    {attr::ThreadLocal, kVar | kLocalVar, ArgKind::None},
    // comptime — ось времени вычисления: функции (→ consteval), переменные уровня модуля
    // (→ constexpr при const, иначе constinit) и СТАТИЧЕСКИЕ члены класса (→ static constexpr —
    // компиляционная константа типа). На НЕстатическом поле — ошибка (константа обязана быть
    // static-членом; носитель StaticMember входит в kVar). На локальной переменной — ошибка.
    {attr::Comptime, kFunc | kVar | bit(AttrCarrier::IfStatement), ArgKind::None},
    // `@[virtual]` — маркер виртуального метода / виртуальной базы. На члене `::-`-импорта нативного
    // класса это ОПИСАНИЕ существующего C++-контракта (заголовок владеет объявлением; кодоген ничего
    // не эмитит), поэтому носитель NativeMember допустим: `@[override]` в trust-наследнике проверяется
    // против такого члена, vtable остаётся C++.
    {attr::Virtual, bit(AttrCarrier::Method) | bit(AttrCarrier::BaseClass) | bit(AttrCarrier::NativeMember), ArgKind::None},
    {attr::Override, bit(AttrCarrier::Method), ArgKind::None},
    // `@[inbounds]` - атрибут ОПЕРАТОРА индексации (`obj @[inbounds] [i]`), а не объявления:
    // carriers=0 => применение к любому объявлению/типу диагностируется как неприменимое.
    {attr::Inbounds, 0u, ArgKind::None},
    // `@[export]` — выбрать C/C++-символ можно только у СВОБОДНОЙ сущности (функция/модульная
    // переменная): C++-имя члена класса структурно (`<owner>::<member>`, проекция владельца, R37/R53)
    // и атрибутом не выбирается. NativeImport включён намеренно: конфликт «имя задано дважды»
    // (атрибут + RHS-цель `:= %cpp`) уже диагностирует конвертер (`AstNativeNameIs`), матрица его
    // не дублирует. Аргумент-имя валидирует конвертер (требуется непустое C/C++-имя).
    {attr::Export, bit(AttrCarrier::Function) | bit(AttrCarrier::Variable) | bit(AttrCarrier::StaticMember) | bit(AttrCarrier::NativeImport), ArgKind::None},
    // `@[cpp_std("c++NN")]` — декларативное требование минимального стандарта целевого C++ для
    // использования объявления (функция/метод/тип/модульная переменная/нативный импорт/алиас/
    // член нативного класса — `::-`); аргумент — уровень из `target/cpp_standard.hpp`.
    // Проверку при использовании выполняет кодоген/semantic (R37) — значит применимо и к члену
    // нативного класса (носитель `NativeMember`), несмотря на отсутствие отдельной C++-декларации.
    {attr::CppStd,
     kFunc | kType | kAlias | bit(AttrCarrier::TypeSynonym) | bit(AttrCarrier::Variable) | bit(AttrCarrier::NativeImport) | bit(AttrCarrier::NativeMember),
     ArgKind::CppStandard},
};

/// Применим ли атрибут к носителю по таблице (используется для разрешения конфликтов).
bool carrierAllowed(std::string_view name, AttrCarrier carrier) noexcept {
    const Bits allowed = bit(carrier);
    for (const Rule& rule : kRules) {
        if (rule.m_name == name) {
            return (rule.m_carriers & allowed) != 0;
        }
    }
    return false;
}

const AstNodeAttr* firstCarrierWith(const AttrPool& pool, const AstNodeBase* const* carriers, std::size_t count, std::string_view name) noexcept {
    for (std::size_t i = 0; i < count; ++i) {
        const AstNodeBase* node = carriers[i];
        if (node == nullptr) {
            continue;
        }
        const AstNodeAttr* attr_node = node->as_attr();
        if (attr_node == nullptr) {
            continue;
        }
        auto attr_id = pool.lookup(name);
        if (attr_id.has_value() && attr_node->has_attr(*attr_id)) {
            return attr_node;
        }
    }
    return nullptr;
}

bool parsePositivePowerOfTwo(std::string_view text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t parsed = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (ec != std::errc{} || end != text.data() + text.size() || parsed == 0) {
        return false;
    }
    if ((parsed & (parsed - 1)) != 0) {
        return false;
    }
    value = parsed;
    return true;
}

bool validVisibility(std::string_view value) {
    return value == "default" || value == "hidden" || value == "protected" || value == "internal";
}

void checkArgument(Context& ctx, const Rule& rule, const AstNodeAttr& node) {
    if (rule.m_arg == ArgKind::None) {
        return;
    }
    const std::string* arg = firstAttrArg(ctx.attrs(), node, rule.m_name);
    const auto kReportMissing = [&](std::string_view what) {
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeRequires, node.range(), rule.m_name, what);
    };
    switch (rule.m_arg) {
    case ArgKind::Section:
        if (arg == nullptr || arg->empty()) {
            kReportMissing("non-empty string argument");
        }
        break;
    case ArgKind::Visibility:
        if (arg == nullptr || arg->empty()) {
            kReportMissing("visibility argument ('default'|'hidden'|'protected'|'internal')");
        } else if (!validVisibility(*arg)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeArgument, node.range(), rule.m_name, *arg);
        }
        break;
    case ArgKind::Alignment: {
        if (arg == nullptr || arg->empty()) {
            kReportMissing("positive power-of-two byte count");
            break;
        }
        std::uint64_t value = 0;
        if (!parsePositivePowerOfTwo(*arg, value)) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeRequiresPositive, node.range(), rule.m_name, *arg);
        } else if (value > kMaxAlignment) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttribute, node.range(), rule.m_name, *arg, kMaxAlignment);
        }
        break;
    }
    case ArgKind::CppStandard: {
        const std::optional<AttrId> id = ctx.attrs().lookup(rule.m_name);
        const std::vector<std::string>* args = id.has_value() ? node.attr_args(*id) : nullptr;
        if (args == nullptr || args->empty() || args->at(0).empty()) {
            const std::string expected = "C++ standard argument (" + cppStandardSpellingList() + ")";
            kReportMissing(expected);
            break;
        }
        for (const std::string& value : *args) {
            if (!value.empty() && !parseCppStandard(value).has_value()) {
                ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeArgument, node.range(), rule.m_name, value);
                break;
            }
        }
        break;
    }
    case ArgKind::None:
        break;
    }
}

void reportConflict(Context& ctx, const AstNodeAttr& node, std::string_view first, std::string_view second) {
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributes, node.range(), first, second);
}

} // namespace

const char* attrCarrierName(AttrCarrier carrier) noexcept {
    switch (carrier) {
    case AttrCarrier::Variable:
        return "a variable declaration";
    case AttrCarrier::LocalVariable:
        return "a local variable";
    case AttrCarrier::Field:
        return "a non-static data member";
    case AttrCarrier::StaticMember:
        return "a static data member";
    case AttrCarrier::Parameter:
        return "a function parameter";
    case AttrCarrier::ReturnType:
        return "a function return type";
    case AttrCarrier::Function:
        return "a function declaration";
    case AttrCarrier::Method:
        return "a method declaration";
    case AttrCarrier::BaseClass:
        return "a base class in an inheritance list";
    case AttrCarrier::FunctionAlias:
        return "an alias declaration (no C++ declaration is generated)";
    case AttrCarrier::NativeImport:
        return "a native import (its C++ declaration comes from a header)";
    case AttrCarrier::Type:
        return "a type declaration";
    case AttrCarrier::TypeAlias:
        return "a type alias declaration";
    case AttrCarrier::TypeSynonym:
        return "a type synonym with no C++ declaration";
    case AttrCarrier::TypeUsage:
        return "a type usage (attributes apply to declarations, not type references)";
    case AttrCarrier::NativeMember:
        return "a native-class interface member (no C++ declaration is emitted)";
    case AttrCarrier::EnumMember:
        return "an enum/variant member";
    case AttrCarrier::DestructureNonDeclarationTarget:
        return "a destructuring target that declares no variable ('_', assignment or rest-mutation target)";
    case AttrCarrier::LiteralElement:
        return "a dictionary/array literal element (attributes apply to declarations)";
    case AttrCarrier::LambdaCapture:
        return "a lambda capture (captures are not declarations that accept attributes)";
    case AttrCarrier::IfStatement:
        return "an if statement";
    case AttrCarrier::Statement:
        return "a statement other than an if";
    }
    return "this declaration";
}

std::optional<std::string_view> functionalAttributeOf(const AttrPool& pool, const AstNodeBase& node) {
    const auto* attrNode = node.as_attr();
    if (attrNode == nullptr) {
        return std::nullopt;
    }
    static constexpr std::string_view kFunctionalAttrs[] = {attr::FuncConst, attr::FuncPure, attr::NoExcept, attr::NoReturn, attr::WillReturn};
    for (const std::string_view name : kFunctionalAttrs) {
        if (const auto id = pool.lookup(name); id.has_value() && attrNode->has_attr(*id)) {
            return name;
        }
    }
    return std::nullopt;
}

void checkFunctionalAttributeCarrier(Context& ctx, const AstNodeBase& node) {
    const std::optional<std::string_view> name = functionalAttributeOf(ctx.attrs(), node);
    if (!name.has_value()) {
        return;
    }
    // Носитель может быть лямбдой/переменной/параметром/типом/захватом: все они не являются
    // именованной функцией и не имеют C++-носителя для функционального атрибута.
    ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeApplies, node.range(), *name);
}

void checkAttrApplicability(Context& ctx, std::initializer_list<const AstNodeBase*> carriers, AttrCarrier carrier) {
    const AttrPool& pool = ctx.attrs();
    std::vector<const AstNodeBase*> nodes;
    nodes.reserve(carriers.size());
    for (const AstNodeBase* node : carriers) {
        if (node != nullptr) {
            nodes.push_back(node);
        }
    }
    if (nodes.empty()) {
        return;
    }
    bool any_attrs = false;
    for (const AstNodeBase* node : nodes) {
        const AstNodeAttr* attr_node = node->as_attr();
        if (attr_node != nullptr && !attr_node->attrs().empty()) {
            any_attrs = true;
            break;
        }
    }
    if (!any_attrs) {
        return;
    }
    const Bits kAllowedForCarrier = bit(carrier);
    // Атрибуты одной позиции могут лежать на нескольких узлах-носителях; проверка и
    // диагностика — ОДИН раз на атрибут (первый носитель).
    for (const Rule& rule : kRules) {
        const AstNodeAttr* carrier_node = firstCarrierWith(pool, nodes.data(), nodes.size(), rule.m_name);
        if (carrier_node == nullptr) {
            continue;
        }
        // `@[export]` на CEnum-объявлении задаёт C-тег типа (не символ) — допустимо (контракт export для CEnum).
        if (rule.m_name == attr::Export && carrier == AttrCarrier::Type) {
            bool isCEnum = false;
            for (const AstNodeBase* node : nodes) {
                if (node != nullptr && node->kind() == ParserToken::Kind::DictLiteral) {
                    if (enumVariantDeclKindOf(static_cast<const DictLiteralNode&>(*node)) == EnumVariantDeclKind::CEnum) {
                        isCEnum = true;
                        break;
                    }
                }
            }
            if (isCEnum) {
                continue;
            }
        }
        // Синтетический узел (`$^`-capture и подобные) не является пользовательским объявлением:
        // перенесённый на него `Const` — внутренний маркер, а не атрибут исходного текста.
        if (carrier == AttrCarrier::LiteralElement && rule.m_name == attr::Const && carrier_node->range().isInvalid()) {
            continue;
        }
        if ((rule.m_carriers & kAllowedForCarrier) == 0) {
            ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDoes, carrier_node->range(), rule.m_name, attrCarrierName(carrier));
            continue;
        }
        checkArgument(ctx, rule, *carrier_node);
    }

    // Взаимоисключающие пары — только когда обе стороны применимы к носителю: иначе уже выдана
    // диагностика неприменимости и конфликт был бы дублем.
    const auto kConflict = [&](std::string_view first, std::string_view second) {
        if (!carrierAllowed(first, carrier) || !carrierAllowed(second, carrier)) {
            return;
        }
        const AstNodeAttr* any = firstCarrierWith(pool, nodes.data(), nodes.size(), first);
        if (any != nullptr && firstCarrierWith(pool, nodes.data(), nodes.size(), second) != nullptr) {
            reportConflict(ctx, *any, first, second);
        }
    };
    kConflict(attr::Likely, attr::Unlikely);
    kConflict(attr::AlwaysInline, attr::NoInline);
    kConflict(attr::Inline, attr::NoInline);
    kConflict(attr::Packed, attr::Aligned);
    kConflict(attr::Hot, attr::Cold);

    // `@[include]` не входит в kRules (интеграция, вне матрицы), но его АРГУМЕНТ валидируется здесь:
    // единая точка для ВСЕХ носителей (функция/переменная/нативный класс/область имён). Открытый
    // разделитель без закрывающего (`<vector`, `"foo`) - ошибка ввода, а не «голое имя».
    if (const std::optional<AttrId> includeId = pool.lookup(attr::Include); includeId.has_value()) {
        for (const AstNodeBase* node : nodes) {
            const AstNodeAttr* attr_node = node != nullptr ? node->as_attr() : nullptr;
            if (attr_node == nullptr || !attr_node->has_attr(*includeId)) {
                continue;
            }
            const std::vector<std::string>* args = attr_node->attr_args(*includeId);
            if (args == nullptr) {
                continue;
            }
            for (const std::string& header : *args) {
                if (includeArgumentIsMalformed(header)) {
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticInclude, node->range(), header);
                } else if (looksLikeCppStandard(header) && !parseCppStandard(header).has_value()) {
                    // Спецификатор окна стандарта с НЕизвестным написанием (`c++99`) — ошибка, а не
                    // молчаливое имя заголовка (`#include "c++99"`).
                    ctx.diag().reportError(trust::semantic::ErrorId::SemanticInclude, node->range(), header);
                }
            }
        }
    }
}

bool isScopeLevelAttribute(std::string_view name) noexcept {
    // Атрибуты уровня ОБЛАСТИ (применяются ко всем её объявлениям): C++-интеграция (include/link)
    // и требование стандарта (cpp_std — распространяется на объявления области, локальный приоритет).
    return name == attr::Include || name == attr::Link || name == attr::CppStd;
}

void checkScopeAttributes(Context& ctx, const AstNodeBase& scopeNode, bool namespaceScope) {
    const AstNodeAttr* node = scopeNode.as_attr();
    if (node == nullptr || node->attrs().empty()) {
        return;
    }
    const AttrPool& pool = ctx.attrs();
    for (const AttrId id : node->attrs()) {
        const std::string_view name = pool.get_name(id);
        if (namespaceScope && isScopeLevelAttribute(name)) {
            continue;
        }
        // Атрибуты уровня области — include/link/cpp_std; всё прочее описывает конкретное
        // объявление. На не-namespace блоке (label `ns { ... }`) запрещены и они.
        const char* carrier = namespaceScope ? "a namespace scope (only @[include], @[link] and @[cpp_std] apply there)"
                                             : "a non-namespace block scope (place @[include]/@[link]/@[cpp_std] before a namespace block 'ns:: { ... }')";
        ctx.diag().reportError(trust::semantic::ErrorId::SemanticAttributeDoes, scopeNode.range(), name, carrier);
    }
}

} // namespace semantic
} // namespace trust