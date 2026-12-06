#include "transpiler/emit/emit_ctx.hpp"

#include "ast/declaration_ids.hpp"
#include "attrs/attr_args.hpp"
#include "attrs/attr_builtin.hpp"
#include "diag/base_diags.hpp"

#include "diag/diag.hpp"
#include "types/type_system.hpp"
#include "types/names.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include "target/target.hpp"
#include "target/cpp_include.hpp"
#include "transpiler/emit/diag.hpp"
#include "location/module_name.hpp"
#include "module_api/module_resolver.hpp"

#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace trust {

namespace {

/// Единая эмиссия диагностики «целевой стандарт ниже требуемого» (единый текст, R31).
void reportCppStandardTooLow(const RunServices& services, MapperRange range, std::string_view what, CppStandard required) {
    services.report(range, trust::transpiler::DiagId::CppStandardTooLow, "{} requires {} or newer, but the target C++ standard is {} (--cpp-standard)", what,
                    cppStandardSpelling(required), services.target().targetInfo().cpp_standard);
}

} // namespace

void CppEmitContext::requireCppFeature(CppFeature feature, MapperRange range, std::string_view what) const {
    requireCppStandard(cppFeatureMinStandard(feature), range, what);
}

void CppEmitContext::requireCppStandard(CppStandard required, MapperRange range, std::string_view what) const {
    if (!m_services.target().supportsCppStandard(required)) {
        reportCppStandardTooLow(m_services, range, what, required);
    }
}

void CppEmitContext::gateStdAttrs(const AstNodeAttr& node, MapperRange range) const {
    const AttrPool& pool = m_services.attrs();
    if (node.has_attr(pool, attr::NoDiscard)) {
        requireCppFeature(CppFeature::StdAttrNodiscard, range, "[[nodiscard]]");
    }
    if (node.has_attr(pool, attr::Deprecated)) {
        requireCppFeature(CppFeature::StdAttrDeprecated, range, "[[deprecated]]");
    }
    if (node.has_attr(pool, attr::MaybeUnused)) {
        requireCppFeature(CppFeature::StdAttrMaybeUnused, range, "[[maybe_unused]]");
    }
    if (node.has_attr(pool, attr::NoUniqueAddress)) {
        requireCppFeature(CppFeature::NoUniqueAddress, range, "[[no_unique_address]]");
    }
}

std::optional<CppEmitContext::CppStdRequirement> CppEmitContext::declaredCppStdOf(const AstNodeAttr& node) const {
    const AttrPool& pool = m_services.attrs();
    const std::vector<std::string>* cppStdArgs = nullptr;
    if (const std::optional<AttrId> id = pool.lookup(attr::CppStd); id.has_value() && node.has_attr(*id)) {
        cppStdArgs = node.attr_args(*id);
    }
    const std::vector<std::string>* includeArgs = nullptr;
    if (const std::optional<AttrId> id = pool.lookup(attr::Include); id.has_value() && node.has_attr(*id)) {
        includeArgs = node.attr_args(*id);
    }
    // ЭФФЕКТИВНОЕ окно: явный `@[cpp_std]` перебивает; иначе — окно из `@[include("hdr","c++NN")]`.
    const CppStdWindow window = effectiveDeclStdWindow(cppStdArgs, includeArgs);
    if (!window.min.has_value()) {
        return std::nullopt;
    }
    return CppStdRequirement{*window.min, window.removed};
}

void CppEmitContext::requireDeclaredCppStandard(const AstNodeAttr& node, MapperRange range, std::string_view what) const {
    const std::optional<CppStdRequirement> required = declaredCppStdOf(node);
    if (!required.has_value()) {
        return;
    }
    if (!m_services.target().supportsCppStandard(required->min)) {
        reportCppStandardTooLow(m_services, range, what, required->min);
        return;
    }
    if (required->removed.has_value()) {
        const std::optional<CppStandard> have = m_services.target().cppStandardLevel();
        if (have.has_value() && cppStandardAtLeast(*have, *required->removed)) {
            m_services.report(range, trust::transpiler::DiagId::CppStandardTooLow,
                              "{} is deprecated or removed in {} and later, but the target C++ standard is {} (--cpp-standard)", what,
                              cppStandardSpelling(*required->removed), m_services.target().targetInfo().cpp_standard);
        }
    }
}

void CppEmitContext::requireDeclaredTypeCppStandard(TypeId typeId, MapperRange range, std::string_view what) const {
    // Проверка `@[cpp_std]` типа — ТОЛЬКО при факте ИСПОЛЬЗОВАНИЯ (R37). Интерфейсный проход
    // (`interfaceEmit`, эмиссия заголовка модуля) — «публикация/загрузка/ре-экспорт», а НЕ
    // использование потребителем: иначе голый `\std();` отвергал бы программу под низким стандартом
    // из-за ре-экспорта c++20-типов (напр. Iterator/AsyncTask). Проверка НЕ снимается
    // `BodyEmitInHeaderGuard` (в отличие от `forwardDeclOnly`), т.к. тело в заголовке — тоже интерфейс.
    if (m_mode.interfaceEmit) {
        return;
    }
    const CppTypeFacts* facts = cppFactsView().effective(typeId);
    if (facts == nullptr) {
        return;
    }
    if (facts->minCppStandard.has_value() && !m_services.target().supportsCppStandard(*facts->minCppStandard)) {
        reportCppStandardTooLow(m_services, range, what, *facts->minCppStandard);
        return;
    }
    if (facts->removedCppStandard.has_value()) {
        const std::optional<CppStandard> have = m_services.target().cppStandardLevel();
        if (have.has_value() && cppStandardAtLeast(*have, *facts->removedCppStandard)) {
            m_services.report(range, trust::transpiler::DiagId::CppStandardTooLow,
                              "{} is deprecated or removed in {} and later, but the target C++ standard is {} (--cpp-standard)", what,
                              cppStandardSpelling(*facts->removedCppStandard), m_services.target().targetInfo().cpp_standard);
        }
    }
}

TypeCppFactsView CppEmitContext::cppFactsView() const {
    return TypeCppFactsView(m_services.readTypes(), m_services.target().typeCppFacts(), m_services.moduleResolver());
}

namespace {

/// `DeclId` объявления-носителя нативной C++-привязки (`nullptr`/не-объявление → INVALID):
/// привязка есть только у функций и переменных (как в `DeclCppFacts`); иначе — пусто.
[[nodiscard]] DeclId nativeBindingDeclIdOf(const AstNodeBase* node) noexcept {
    if (node != nullptr) {
        if (node->is<FuncDecl>()) {
            return node->as<FuncDecl>()->declId();
        }
        if (node->is<VarDecl>()) {
            return node->as<VarDecl>()->declId();
        }
    }
    return DeclId{};
}

} // namespace

std::string_view CppEmitContext::nativeCppNameOf(const AstNodeBase* decl) const noexcept {
    return m_services.declCppFacts().cppNameOf(nativeBindingDeclIdOf(decl));
}

ResultGuard::ResultGuard(CppEmitContext& ectx, std::string name, std::string cpp)
: m_ectx(ectx)
, m_savedName(std::move(ectx.m_result.name))
, m_savedCpp(std::move(ectx.m_result.cpp)) {
    ectx.m_result.name = std::move(name);
    ectx.m_result.cpp = std::move(cpp);
}

ResultGuard::~ResultGuard() {
    m_ectx.m_result.name = std::move(m_savedName);
    m_ectx.m_result.cpp = std::move(m_savedCpp);
}

ActiveTemplateParamsGuard::ActiveTemplateParamsGuard(CppEmitContext& ectx, std::vector<std::string> names)
: m_ectx(ectx)
, m_saved(std::move(ectx.m_activeTemplateParams)) {
    m_ectx.m_activeTemplateParams = std::move(names);
}

ActiveTemplateParamsGuard::~ActiveTemplateParamsGuard() {
    m_ectx.m_activeTemplateParams = std::move(m_saved);
}

ScopeIntegrationGuard::ScopeIntegrationGuard(CppEmitContext& ectx, const ScopeBlock& scope)
: m_ectx(ectx)
, m_includeMark(ectx.m_accumulators.scopeIncludes.size())
, m_linkMark(ectx.m_accumulators.scopeLinkLibs.size()) {
    // Только namespace-область (`ns:: { ... }`); label/код-блок атрибуты интеграции не несут
    // (семантика уже отвергла бы их).
    if (!scope.isNamespaceScope()) {
        return;
    }
    const AttrPool& pool = ectx.m_services.attrs();
    if (const auto includeId = pool.lookup(attr::Include); includeId.has_value() && scope.has_attr(*includeId)) {
        if (const std::vector<std::string>* args = scope.attr_args(*includeId)) {
            const std::optional<CppStandard> target = ectx.m_services.target().cppStandardLevel();
            for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
                if (cppIncludeActiveAt(entry, target)) {
                    ectx.m_accumulators.scopeIncludes.push_back(includeDirective(entry.header));
                }
            }
        }
    }
    if (const auto linkId = pool.lookup(attr::Link); linkId.has_value() && scope.has_attr(*linkId)) {
        if (const std::vector<std::string>* args = scope.attr_args(*linkId); args != nullptr && !args->empty() && !args->at(0).empty()) {
            ectx.m_accumulators.scopeLinkLibs.push_back(args->at(0));
        }
    }
}

ScopeIntegrationGuard::~ScopeIntegrationGuard() {
    m_ectx.m_accumulators.scopeIncludes.resize(m_includeMark);
    m_ectx.m_accumulators.scopeLinkLibs.resize(m_linkMark);
}

CppEmitContext::CppEmitContext(CodegenServices services, analysis::BehavioralModes behavioral, const representation::RepresentationTable* representations)
: m_services(std::move(services))
, m_representations(representations)
, m_behavioral(std::move(behavioral)) {
}

std::string CppEmitContext::cppName(std::string_view trustName, CppEntityKind kind) const {
    if (kind == CppEntityKind::kOperator) {
        // Идентичность оператора — системное имя (языковая модель), C++-написание — контракт цели (R37).
        const std::string_view symbol = op::symbolOfFunction(trustName);
        EXPECT(!symbol.empty() && "cppName: operator kind requires a registered system operator name");
        return operatorCppName(symbol, {});
    }
    return trust::cppName(trustName, kind);
}

bool DeclFacts::isPublishedByHeader(const AstNodeBase* node) const {
    if (node == nullptr || publishedByHeader.empty()) {
        return false;
    }
    const DeclId id = declarationIdOf(*node);
    EXPECT(id.isValid() && "published-header check requires declaration identity (R23)");
    return publishedByHeader.count(id) != 0;
}

bool DeclFacts::isDeclaredByHeader(const AstNodeBase* node) const {
    if (node == nullptr || declaredByHeader.empty()) {
        return false;
    }
    const DeclId id = declarationIdOf(*node);
    return id.isValid() && declaredByHeader.count(id) != 0;
}

namespace {

/// Единое правило текстового поиска: индекс по тексту → `DeclId` → значение таблицы.
/// Отсутствие и неоднозначность различаются (диагностику формирует вызывающий: у него свой
/// текст сообщения и своя позиция).
template <typename Table>
TextLookup lookupByText(const std::unordered_map<std::string, TextDeclarationIndex>& index, const Table& table, std::string_view text) {
    TextLookup result;
    const auto entry = index.find(std::string(text));
    if (entry == index.end()) {
        return result;
    }
    if (entry->second.ambiguous) {
        result.status = TextLookup::Status::Ambiguous;
        return result;
    }
    const auto value = table.find(entry->second.decl);
    EXPECT(value != table.end() && "text index and declaration table are written together");
    result.status = TextLookup::Status::Found;
    result.value = &value->second;
    return result;
}

} // namespace

void DeclFacts::registerStackCheck(const AstNodeBase& decl, StackCheckGuard guard) {
    const DeclId id = declarationIdOf(decl);
    if (!id.isValid()) {
        // Синтетический узел (lowering/анализатор/тест) id не несёт — факт неадресуем и не хранится.
        // Для объявления РЕАЛЬНОГО модуля отсутствие id — дефект назначения идентичности (R23).
        EXPECT(!decl.module.isValid() && "module declaration must carry DeclId (R23)");
        return;
    }
    stackCheck[id] = guard;
}

void DeclFacts::registerFunctionName(const AstNodeBase& decl, std::string cppName, std::string_view trustText) {
    const DeclId id = declarationIdOf(decl);
    if (!id.isValid()) {
        EXPECT(!decl.module.isValid() && "module declaration must carry DeclId (R23)");
        return;
    }
    functionNames[id] = std::move(cppName);
    userNamesByText[std::string(trustText)].add(id);
}

const StackCheckGuard* DeclFacts::findStackCheck(DeclId decl) const noexcept {
    const auto it = stackCheck.find(decl);
    return it == stackCheck.end() ? nullptr : &it->second;
}

TextLookup DeclFacts::lookupFunctionCppNameByText(std::string_view text) const {
    return lookupByText(userNamesByText, functionNames, text);
}

std::string CppEmitContext::operatorCppName(std::string_view symbol, std::string_view trustNamespacePath) const {
    EXPECT(op::isImplementedOperator(symbol) && "operatorCppName: unknown operator symbol");
    const std::string cppOp = m_services.target().cppOperatorName(symbol);
    std::string out;
    if (!trustNamespacePath.empty()) {
        out += utils::cppNamespacePath(trustNamespacePath);
        out += "::";
    }
    out += cppOp;
    return out;
}

std::string CppEmitContext::operatorImplName(std::string_view functionName) const {
    return m_services.target().cppOperatorImplName(functionName);
}

std::string_view CppEmitContext::operatorCppGlyph(std::string_view symbol) const {
    return m_services.target().cppOperatorGlyph(symbol);
}

std::string OutputState::qualifiedCppName(std::string_view name) const {
    if (namespaceStack.empty()) {
        return std::string(name);
    }
    std::string q;
    for (const auto& ns : namespaceStack) {
        EXPECT(!ns.empty() && "namespaceStack segment must be a non-empty encoded C++ namespace path");
        q += ns;
        q += "::";
    }
    q += name;
    return q;
}

std::string CppEmitContext::internalNameSuffix(ModuleIndex module) const {
    if (!module.isValid()) {
        return {};
    }
    const ModuleResolver* resolver = m_services.moduleResolver();
    EXPECT(resolver != nullptr && "internal name mangling requires the module resolver");
    const std::string enc = encodeModuleNameForIdent(resolver->moduleLogicalName(module));
    EXPECT(!enc.empty() && "internal name mangling requires an encoded module name");
    // Коллизионно-безопасный разделитель `$` (не встречается ни в имени, ни в `<enc>`); позиция
    // суффикса не конфликтует с `$`-префиксом локальных. Два `$` — file-private (`__::`).
    return "$$" + enc;
}

std::string CppEmitContext::internalProtectedNameSuffix(ModuleIndex module) const {
    if (!module.isValid()) {
        return {};
    }
    const ModuleResolver* resolver = m_services.moduleResolver();
    EXPECT(resolver != nullptr && "internal name mangling requires the module resolver");
    const std::string enc = encodeModuleNameForIdent(resolver->moduleLogicalName(module));
    EXPECT(!enc.empty() && "internal name mangling requires an encoded module name");
    // Один `$` — protected (`_::`); два `$$` — file-private (`__::`).
    return "$" + enc;
}

std::vector<std::string> CppEmitContext::resolveStackCheckAddresses(const std::vector<std::string>& names) {
    std::vector<std::string> out;
    for (const auto& nm : names) {
        // Имя функции — ДАННЫЕ ДЛЯ ЛИНКЕРА (R53): определение может находиться в ДРУГОЙ единице
        // трансляции, поэтому строка печатается ДОСЛОВНО и не перекодируется/не манглируется.
        // Резолв здесь — только ранняя диагностика (не найдено/неоднозначно => warning), эмиссия
        // от него не зависит. Проверяется ФОРМА (квалифицированный идентификатор-путь): валидатор
        // опции — владелец этого решения, здесь — защита инварианта в точке записи.
        EXPECT(utils::isCppQualifiedName(nm) && "stack-check function name must be a C++ qualified identifier path");
        const TextLookup found = m_declFacts.lookupFunctionCppNameByText(nm);
        switch (found.status) {
        case TextLookup::Status::Found:
            out.push_back("reinterpret_cast<void*>(&" + *found.value + ")");
            break;
        case TextLookup::Status::Ambiguous:
            m_services.report(MapperRange(), diag::DiagId::StackCheckFnSymbol,
                              "ambiguous function '{}' in stack-check functions list; assuming an external linker symbol", nm);
            out.push_back("reinterpret_cast<void*>(&" + nm + ")");
            break;
        case TextLookup::Status::NotFound:
            m_services.report(MapperRange(), diag::DiagId::StackCheckFnSymbol,
                              "function '{}' in stack-check functions list is not declared in this translation unit; assuming an external linker symbol", nm);
            out.push_back("reinterpret_cast<void*>(&" + nm + ")");
            break;
        }
    }
    return out;
}

std::optional<StackCheckGuard> stackCheckGuardOf(const FuncDecl& func, const AttrPool& attrs) {
    const auto sc = attrs.lookup(attr::StackCheck);
    if (!sc.has_value() || !func.has_attr(*sc)) {
        return std::nullopt;
    }
    StackCheckGuard g;
    const auto* args = func.attr_args(*sc);
    if (args == nullptr || args->empty()) {
        return g; // `@[stack_check@]` без аргумента: size==0 → check_stack_limit()
    }
    // Семантика гарантирует РОВНО один аргумент из одних цифр (semantic/decl/func_signature_check.cpp),
    // но НЕ ограничивает величину: число, не помещающееся в long, НАСЫЩАЕТСЯ явно (check_overflow(N)
    // на реальном стеке всё равно бросает). «Магического» размера по умолчанию нет.
    unsigned long long value = 0;
    for (const char c : args->at(0)) {
        value = value * 10ULL + static_cast<unsigned long long>(c - '0');
        if (value > static_cast<unsigned long long>(std::numeric_limits<long>::max())) {
            value = static_cast<unsigned long long>(std::numeric_limits<long>::max());
            break;
        }
    }
    g.size = static_cast<long>(value);
    return g;
}

} // namespace trust
