#include "transpiler/transpiler.hpp"
#include "module_api/module_resolver.hpp"
#include "diag/flag_values.hpp"
#include "location/module_name.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "ast/declaration_ids.hpp"
#include "ast/decl_name.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/value_state.hpp"
#include "ast/value_slots.hpp"
#include "ast/token_base.hpp"
#include "ast/token_type.hpp"
#include "attrs/attr_args.hpp"
#include "target/cpp_include.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/type_subtype.hpp"
#include "types/type/ref_conversion.hpp"
#include "types/type/ref_modifiers.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "types/tensor_source.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/partial_switch.hpp"
#include "utils/utils.hpp"
#include "utils/strings.hpp"
#include "trust/version.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <memory>
#include <set>
#include <string_view>
#include <vector>

namespace trust {

// Полнота контракта exhaustive consumer (ast/kind_dispatch.hpp): новый kind в PARSER_TOKEN_KINDS
// без обработчика в CppTranspiler не компилируется.
static_assert(hasAllKindHandlers<CppTranspiler>(), "CppTranspiler must implement visit_<Kind> for every AST kind");

// Регистрирует на static-init feature-флаги, которыми владеет компонент transpiler
// (Comments/Assert/Backtrace), включая их дефолты (включены). ParseError - базовая
// диагностика, регистрируется в diag/applyRegisteredDiagnostics.
namespace {
/// C++-имя носителя контракта представления универсального значения (`include/runtime/trust/any.hpp`). Оно не
/// зависит от загруженного языкового провайдера `:Any`: этим именем называется носитель в
/// рантайм-типах (элемент `trust::Dict`), поэтому берётся не из реестра языковых типов.
constexpr std::string_view kAnyRuntimeCppName = "trust::Any";

struct TranspilerDiagnosticsRegistrar {
    TranspilerDiagnosticsRegistrar() {
        registerDiagnostics([](Options& opts) {
            // Авто-регистрация severity-диагностик кодогенерации (TRANSPILER_DIAG_LIST).
            TRANSPILER_DIAG_LIST(TRANSPILER_DG_ADD_OPT)
            // Авто-регистрация флагов-диагностик (`opts.addFlag(...)` + значение по умолчанию,
            // если задано): Assert и Backtrace управляются через -W/-Wno-.
            TRANSPILER_W_FLAG_LIST(TRANSPILER_FL_ADD_OPT)
            // Comments — ПОВЕДЕНЧЕСКИЙ флаг компилятора (НЕ диагностика): управляется через
            // -fcomments/-fno-comments, а не -Wcomments/-Wno-comments (addFlagNonw → w_diagnostic=false).
            opts.addFlagNonw(trust::transpiler::FlagKind::Comments);
            opts.setFlagValidator(trust::transpiler::FlagKind::Comments, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            // Overflow-check - ПОВЕДЕНЧЕСКИЙ флаг (НЕ диагностика): детекция знакового
            // целочисленного переполнения в арифметике (+,-,* и +=,-=,*=) с runtime-std::overflow_error.
            // Управляется через -foverflow-check/-fno-overflow-check (addFlagNonw → w_diagnostic=false).
            opts.addFlagNonw(trust::transpiler::FlagKind::OverflowCheck);
            opts.setFlagValidator(trust::transpiler::FlagKind::OverflowCheck, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            // Macro-isolation - ПОВЕДЕНЧЕСКИЙ флаг (НЕ диагностика): изоляция генерируемого C++ от
            // C/C++-макросов `@[include]`-заголовков; -fmacro-isolation/-fno-macro-isolation.
            opts.addFlagNonw(trust::transpiler::FlagKind::MacroIsolation);
            opts.setFlagValidator(trust::transpiler::FlagKind::MacroIsolation, [](std::string_view v) { return parseBoolFlagValue(v).has_value(); });
            // Проверки `assert`/`verify` включены по умолчанию (безопасность по умолчанию);
            // отключаются через `-Wno-assert`.
            opts.setEnabled(transpiler::FlagKind::Assert, true);
            // Стек вызовов при провале assert/verify печатается ПО УМОЛЧАНИЮ; отключение - -Wno-backtrace.
            opts.setEnabled(transpiler::FlagKind::Backtrace, true);
            // Комментарии в C++-выводе выводятся по умолчанию; подавление - через -fno-comments
            // (флаг «comments» выключен = подавлять). См. TRANSPILER_FLAG_LIST(Comments).
            opts.setEnabled(transpiler::FlagKind::Comments, true);
            // Контроль целочисленного переполнения включён по умолчанию (безопасность по умолчанию);
            // отключается через -fno-overflow-check.
            opts.setEnabled(transpiler::FlagKind::OverflowCheck, true);
            // Изоляция от C/C++-макросов включена по умолчанию; отключается через -fno-macro-isolation.
            opts.setEnabled(transpiler::FlagKind::MacroIsolation, true);
        });
    }
};
const TranspilerDiagnosticsRegistrar kTranspilerDiagnostics;
} // namespace

analysis::BehavioralModes codegenModes(analysis::BehavioralModes modes, const Options& opts) {
    modes.overflowCheck = opts.isEnabled(transpiler::FlagKind::OverflowCheck);
    modes.comments = opts.isEnabled(transpiler::FlagKind::Comments);
    modes.backtrace = opts.isEnabled(transpiler::FlagKind::Backtrace);
    modes.macroIsolation = opts.isEnabled(transpiler::FlagKind::MacroIsolation);
    return modes;
}

CppTranspiler::CppTranspiler(CodegenServices services, analysis::BehavioralModes behavioral, const representation::RepresentationTable* representations)
: m_ectx(std::move(services), std::move(behavioral), representations)
, m_includes(m_ectx)
, m_names(m_ectx, m_includes)
, m_decl(m_ectx, *this)
, m_stmt(m_ectx, *this)
, m_expr(m_ectx, *this)
, m_contract(m_ectx, *this) {
}

bool CppTranspiler::isSuppressedDoc(ParserToken::Kind k) const {
    // Флаг «comments» включён = комментарии ВЫВОДЯТСЯ; подавление - флаг выключен (-fno-comments).
    return k == ParserToken::Kind::Document && !m_ectx.m_behavioral.comments;
}

// Документация печатается двумя группами по маркеру текста: ведущие строки перед узлом, хвостовые
// (`///<`) — после узла, на его строке, если эмиттер её не закрыл ([fact.owner]: владелец текста — `documentation`).
void CppTranspiler::emitLeadingDocumentation(const AstNodeBase& node, MapperFile output_idx) {
    if (node.documentation.empty() || !m_ectx.m_behavioral.comments) {
        return;
    }
    const std::vector<std::string> lines = documentationLines(node.documentation, /*trailing=*/false);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i == 0 && !outputAtLineStart(m_ectx.m_services.source().outputBody(output_idx))) {
            m_ectx.appendTo(output_idx, "\n");
        }
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
        m_ectx.appendTo(output_idx, lines[i]);
        m_ectx.appendTo(output_idx, "\n");
    }
}

void CppTranspiler::emitTrailingDocumentation(const AstNodeBase& node, MapperFile output_idx) {
    if (node.documentation.empty() || !m_ectx.m_behavioral.comments) {
        return;
    }
    const std::vector<std::string> lines = documentationLines(node.documentation, /*trailing=*/true);
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string_view body = m_ectx.m_services.source().outputBody(output_idx);
        const bool onStatementLine = !body.empty() && body.back() != '\n';
        if (i == 0 && onStatementLine) {
            m_ectx.appendTo(output_idx, " " + lines[i]);
            continue;
        }
        if (onStatementLine) {
            m_ectx.appendTo(output_idx, "\n");
        }
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix() + lines[i]);
    }
}

namespace {

/// Scoped-изоляция идентификаторов TrustLang от C/C++-макросов внешних `@[include]`-заголовков.
/// `open` — push_macro/#undef (сохраняет и скрывает макрос на время сгенерированного кода),
/// `restore` — pop_macro (возвращает исходное макроокружение C++: в конце `.hppt` и в конце `.cppt`,
/// а вокруг `{% ... %}` — точечно, см. `emitEmbedText`).
struct MacroGuard {
    std::vector<std::string> names;
    std::string open;
    std::string restore;
    MapperRange includeRange;
};

/// Компиляторы, поддерживающие `#pragma push_macro`/`pop_macro` (расширение GCC/Clang/MSVC).
/// На неизвестном компиляторе блок не эмитится вовсе: иначе `#undef` выполнился бы без
/// восстановления макроса в конце TU (порча макроокружения).
constexpr const char* kMacroGuardCompilerGuard = "#if defined(__clang__) || defined(__GNUC__) || defined(_MSC_VER)\n";

std::string macroGuardPop(const std::vector<std::string>& names) {
    std::string out = "\n";
    out += kMacroGuardCompilerGuard;
    for (const std::string& name : names) {
        out += "#pragma pop_macro(\"" + name + "\")\n";
    }
    out += "#endif\n";
    return out;
}

std::string macroGuardPushUndef(const std::vector<std::string>& names) {
    std::string out = "\n";
    out += kMacroGuardCompilerGuard;
    for (const std::string& name : names) {
        out += "#pragma push_macro(\"" + name + "\")\n#undef " + name + "\n";
    }
    out += "#endif\n";
    return out;
}

/// Идентификаторные токены текста (через `::`, с ведущими сигилами `$`/`%`/`:`; DSL-макросы `@...`
/// пропускаются), кроме C++-ключевых слов и `main`. Используется для сбора защищаемых имён и
/// пересечения с `{% ... %}`.
void collectGuardNames(std::string_view text, std::set<std::string>& names) {
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t sep = text.find("::", start);
        const std::string_view segment = text.substr(start, sep == std::string_view::npos ? std::string_view::npos : sep - start);
        std::size_t i = 0;
        if (!segment.empty() && segment.front() == '@') {
            if (sep == std::string_view::npos) {
                break;
            }
            start = sep + 2;
            continue;
        }
        while (i < segment.size() && (segment[i] == '$' || segment[i] == '%' || segment[i] == ':')) {
            ++i;
        }
        std::size_t j = i;
        while (j < segment.size() && (std::isalnum(static_cast<unsigned char>(segment[j])) != 0 || segment[j] == '_')) {
            ++j;
        }
        if (j > i && std::isalpha(static_cast<unsigned char>(segment[i])) != 0) {
            std::string name(segment.substr(i, j - i));
            if (!utils::isCppKeywordIdent(name) && name != "main") {
                names.insert(std::move(name));
            }
        }
        if (sep == std::string_view::npos) {
            break;
        }
        start = sep + 2;
    }
}

/// `declaredNameOf`/`isDeclarationNodeKind` — единый аксессор имени (`ast/decl_name.hpp`).

bool isNativeImportDecl(const AstNodeBase& node) {
    if (node.kind() == ParserToken::Kind::FuncDecl) {
        return static_cast<const FuncDecl&>(node).isNativeImport();
    }
    if (node.kind() == ParserToken::Kind::VarDecl) {
        return static_cast<const VarDecl&>(node).isNativeImport();
    }
    return false;
}

/// Guard строится ТОЛЬКО при наличии внешнего (не compiler-provided `@trust/`/`@stdlib/`) `@[include]`:
/// без пользовательских заголовков макросов, способных перекрыть trust-имена, нет.
MacroGuard buildMacroGuard(const HirModule& hir, const AttrPool& attrs, const ModuleResolver* resolver, const TypeReadModel& readTypes) {
    MacroGuard guard;
    bool hasExternalInclude = false;
    const std::optional<AttrId> includeId = attrs.lookup(attr::Include);
    const auto isStdlibNode = [&](const AstNodeBase& node, ModuleIndex inherited) {
        const ModuleIndex module = node.module.isValid() ? node.module : inherited;
        return resolver != nullptr && module.isValid() && resolver->isStdlibModule(module);
    };
    const auto findInclude = [&](const auto& self, const AstNodeBase& node, ModuleIndex inherited) -> void {
        const ModuleIndex module = node.module.isValid() ? node.module : inherited;
        if (!hasExternalInclude && includeId.has_value() && !isStdlibNode(node, inherited)) {
            if (const AstNodeAttr* attrNode = node.as_attr(); attrNode != nullptr && attrNode->has_attr(*includeId)) {
                if (const std::vector<std::string>* args = attrNode->attr_args(*includeId)) {
                    for (const CppIncludeEntry& entry : parseIncludeEntries(*args)) {
                        if (!entry.header.empty() && entry.header.front() != '@') {
                            hasExternalInclude = true;
                            guard.includeRange = node.range();
                            break;
                        }
                    }
                }
            }
        }
        for (const auto& child : node.children()) {
            if (child) {
                self(self, *child, module);
            }
        }
    };
    for (const auto& node : hir.nodes()) {
        if (node) {
            findInclude(findInclude, *node, ModuleIndex::invalid());
        }
    }
    if (!hasExternalInclude) {
        return guard;
    }
    std::set<std::string> names;
    std::function<void(const AstNodePtr&)> walk = [&](const AstNodePtr& node) {
        if (!node) {
            return;
        }
        if (node->kind() == ParserToken::Kind::EmbedExpr) {
            return; // сырой C++: макросы пользователя сохраняются (см. emitEmbedText)
        }
        // Нативный ИМПОРТ (`name := %cpp ...`, член `::-`/`::=`-интерфейса): trust-имя в C++ не
        // эмитится (кодоген печатает целевое C++-имя), поэтому имя и сигнатура не входят в guard.
        if (isNativeImportDecl(*node)) {
            return;
        }
        // Guard покрывает ВСЕ эмитируемые trust-идентификаторы: top-level объявления, поля/методы,
        // enum-члены, локальные переменные и параметры (одноимённые макросы из `@[include]` не должны
        // раскрываться в сгенерированном C++). Ссылка на нативный импорт имя не эмитит (внешний ABI).
        if (node->kind() == ParserToken::Kind::Ident) {
            const AstNodeBase* target = node->as<IdentName>() != nullptr ? node->as<IdentName>()->resolvedDecl : nullptr;
            if (target != nullptr && isNativeImportDecl(*target)) {
                return;
            }
        }
        const bool collectDecl = isDeclarationNodeKind(node->kind());
        bool collectText = true;
        if (node->kind() == ParserToken::Kind::TypeName) {
            const auto* typeName = node->as<IdentName>();
            if (typeName != nullptr && typeName->resolvedTypeId != INVALID_TYPE_ID) {
                const TypeId canonical = readTypes.store().desugaredTypeId(typeName->resolvedTypeId);
                // Имя типа-модульной сущности эмитируется в C++ (в отличие от builtin-написания `Int32`).
                collectText = readTypes.store().moduleOf(canonical).isValid();
            } else {
                collectText = node->module.isValid();
            }
        }
        if (collectDecl) {
            collectGuardNames(declaredNameOf(*node), names);
        }
        if (collectText) {
            if (const HasText* text = node->as_text()) {
                collectGuardNames(text->text(), names);
            }
        }
        for (const auto& child : node->children()) {
            if (child) {
                walk(child);
            }
        }
    };
    for (const auto& node : hir.nodes()) {
        walk(node);
    }
    guard.names.assign(names.begin(), names.end());
    guard.open = macroGuardPushUndef(guard.names);
    guard.restore = macroGuardPop(guard.names);
    return guard;
}

} // namespace

void CppTranspiler::configureModuleUnit(std::string include, const std::vector<const AstNodeBase*>& published, const std::set<DeclId>& declaredByHeader,
                                        bool prependSelfInclude) {
    // ownHeaderInclude нужен всегда: тип из ЭТОГО модуля не должен включать собственный пакетный
    // заголовок (self-include бессмыслен). `selfHeaderInclude` ставится ВСЕГДА (сигнал [artifacts.source-map]:
    // диапазоны объявлений принадлежат заголовку ⇒ `recordRange=false`); препенд — по флагу.
    m_ectx.m_output.ownHeaderInclude = "#include \"" + include + "\"";
    m_ectx.m_output.selfHeaderInclude = std::move(include);
    m_ectx.m_output.prependSelfInclude = prependSelfInclude;
    m_ectx.m_declFacts.declaredByHeader = declaredByHeader;
    m_ectx.m_declFacts.publishedByHeader.clear();
    for (const AstNodeBase* node : published) {
        if (node == nullptr) {
            continue;
        }
        const DeclId id = declarationIdOf(*node);
        EXPECT(id.isValid() && "published declaration must carry DeclId ([identity.declaration-determinism])");
        m_ectx.m_declFacts.publishedByHeader.insert(id);
    }
}

void CppTranspiler::generateToFile(const HirModule& hir, MapperFile output_idx) {
    EXPECT(!m_hasEmitted && "CppTranspiler emits exactly one unit; construct a new instance for another artifact");
    m_hasEmitted = true;
    m_runtimeMetadataNeed = runtimeMetadataNeedOf(hir.nodes());
    MacroGuard guard;
    if (m_ectx.m_behavioral.macroIsolation) {
        guard = buildMacroGuard(hir, m_ectx.m_services.attrs(), m_ectx.m_services.moduleResolver(), m_ectx.m_services.readTypes());
    }
    m_macroGuardNames = guard.names;
    if (!guard.names.empty()) {
        m_ectx.m_services.report(guard.includeRange, trust::transpiler::DiagId::CppMacroIsolation,
                                 "generated C++ isolates {} TrustLang identifier(s) from C/C++ macros of @[include] headers with #pragma push_macro/#undef; "
                                 "macros are restored around raw C++ blocks and after the generated code; "
                                 "use -fno-macro-isolation to let include macros apply to generated code",
                                 guard.names.size());
        m_ectx.appendTo(output_idx, guard.open);
    }
    const AstNodeBase* prev = nullptr;
    for (const auto& node : hir.nodes()) {
        if (!node) {
            continue;
        }
        if (isSuppressedDoc(node->kind())) {
            continue;
        }
        emitBlockSeparator(prev, *node, output_idx);
        generateNodeToFile(*node, output_idx);
        prev = node.get();
    }
    if (!hir.nodes().empty()) {
        m_ectx.appendTo(output_idx, "\n");
    }
    if (!guard.names.empty()) {
        m_ectx.appendTo(output_idx, guard.restore);
    }
    // МЕХАНИЗМ №1 - ПО ТИПУ: только ПОСЛЕ полного обхода AST формируем инклуды из собранных
    // типов (m_ectx.m_accumulators.usedTypes), затем препендим все директивы (emitCollectedIncludes).
    // POD-проверки инстанциаций Struct-шаблонов уже собраны при первом использовании типа
    // (порядок объявлений) и эмитятся ПОСЛЕ инклудов (в конце файла).
    m_includes.collectTypeIncludes();
    m_includes.emitCollectedIncludes(output_idx);
    m_includes.emitStructPodAsserts(output_idx);
    m_includes.emitNativeInterfaceAsserts(output_idx);
    // `#include "<pkg>.hppt"` (свой пакетный заголовок) эмитится в `emitCollectedIncludes`
    // после системных/пакетных include и до внешних пользовательских заголовков.
}

void CppTranspiler::generateHeaderToFile(const HirModule& hir, MapperFile output_idx, ModuleIndex module, const std::vector<AstNodePtr>& exports,
                                         const std::vector<std::string>& moduleIncludes, const std::set<DeclId>& publishedDecls, std::string ownHeaderName,
                                         bool preamble) {
    EXPECT(!m_hasEmitted && "CppTranspiler emits exactly one unit; construct a new instance for another artifact");
    m_hasEmitted = true;
    m_runtimeMetadataNeed = runtimeMetadataNeedOf(hir.nodes());
    // Собственный заголовок: include типа из ЭТОГО модуля в его же интерфейс не эмитится.
    m_ectx.m_output.ownHeaderInclude = ownHeaderName.empty() ? std::string() : "#include \"" + ownHeaderName + "\"";
    // Текущий выход эмиссии — заголовок: `m_output.out` читают эмиттеры (в т.ч. `emitExpr` при
    // эмиссии инициализатора `@[comptime@]`-константы); без установки он указывает на входной файл.
    m_ectx.m_output.out = output_idx;
    m_ectx.m_output.currentModule = module;
    std::set<DeclId> exportTerms;
    for (const auto& exported : exports) {
        if (exported) {
            const DeclId id = declarationIdOf(*exported);
            EXPECT(id.isValid() && "exported declaration must carry DeclId ([identity.declaration-determinism])");
            exportTerms.insert(id);
        }
    }
    if (!exportTerms.empty()) {
        MacroGuard guard;
        if (m_ectx.m_behavioral.macroIsolation) {
            guard = buildMacroGuard(hir, m_ectx.m_services.attrs(), m_ectx.m_services.moduleResolver(), m_ectx.m_services.readTypes());
        }
        m_macroGuardNames.clear();
        if (!guard.names.empty()) {
            m_macroGuardNames = guard.names;
            m_ectx.appendTo(output_idx, guard.open);
        }
        // Публикуемый набор нужен эмиттеру members/free-функций: ссылка на модульный символ
        // ВНЕ набора (напр. `__::`) невыразима в заголовке шаблона/constexpr - это диагностика.
        m_ectx.m_declFacts.declaredByHeader = publishedDecls;
        // Namespace модуля открывает САМ эмиттер (группировка «вне/внутри конверта»): нативные
        // декларации и entry остаются вне него.
        m_ectx.m_mode.forwardDeclOnly = true;
        m_ectx.m_mode.interfaceEmit = true;
        m_decl.emitModuleHeaderBody(hir.nodes(), exportTerms, output_idx);
        m_ectx.m_mode.interfaceEmit = false;
        m_ectx.m_mode.forwardDeclOnly = false;
        m_ectx.m_declFacts.declaredByHeader.clear();
        if (!guard.names.empty()) {
            m_ectx.appendTo(output_idx, guard.restore);
        }
    } else {
        m_macroGuardNames.clear();
    }
    // Инклуды по использованным типам — тот же механизм, что у `.cppt` (собираются на эмиссии).
    m_includes.collectTypeIncludes();
    m_includes.emitCollectedIncludes(output_idx);
    m_includes.emitNativeInterfaceAsserts(output_idx);
    // Баннер и `#pragma once` агрегированного пакетного заголовка — ОДИН раз (первый модуль
    // пакета). `#include` заголовков пакетов-владельцев реэкспорта добавляются всегда.
    std::string leading;
    if (preamble) {
        leading += "#pragma once\n";
    }
    if (!moduleIncludes.empty()) {
        leading += "\n";
        for (const auto& include : moduleIncludes) {
            leading += "#include \"" + include + "\"\n";
        }
    }
    if (!leading.empty()) {
        leading += "\n";
        m_ectx.m_services.source().outputPrependLeading(output_idx, leading);
    }
}

namespace {

/// Текст, с которого начнётся вывод блока (для пробела на одной строке). Прозрачные
/// синтетические обёртки (SemicolonStmt/ErrorExpr) собственного текста НЕ имеют -
/// разворачиваем ребёнка явно; узел без текста (нет WithText в классе) - пусто.
std::string_view blockLeadingText(const AstNodeBase& node) {
    if (node.kind() == ParserToken::Kind::SemicolonStmt) {
        const auto& semi = static_cast<const SemicolonStmt&>(node);
        return semi.m_expr ? blockLeadingText(*semi.m_expr) : std::string_view{};
    }
    if (node.kind() == ParserToken::Kind::ErrorExpr) {
        const auto& error = static_cast<const ErrorExpr&>(node);
        return error.m_original ? blockLeadingText(*error.m_original) : std::string_view{};
    }
    const HasText* text = node.as_text();
    return text != nullptr ? text->text() : std::string_view{};
}

} // namespace

void CppTranspiler::emitBlockSeparator(const AstNodeBase* prev, const AstNodeBase& node, MapperFile output_idx) {
    // Перевод строки между блоками вставляется только если они в исходнике на разных
    // строках: строка конца prev != строка начала node. Если строки совпадают (блоки
    // намеренно на одной строке) - перевод строки не выводится, вместо него пробел.
    if (!prev) {
        return; // первый блок - перевод строки не нужен
    }
    const bool sameSourceLine = m_ectx.m_services.source().line(prev->range().end) == m_ectx.m_services.source().line(node.range().begin);
    if (!sameSourceLine) {
        m_ectx.appendTo(output_idx, "\n");
    } else {
        emitSameLineSpace(blockLeadingText(node), output_idx);
    }
}

void CppTranspiler::emitSameLineSpace(std::string_view nextText, MapperFile output_idx) {
    // Для читаемости между блоками на одной строке ставим пробел, но не дублируем его,
    // если на границе уже есть пробельный символ (например, EMBED-содержимое с ведущими/
    // хвостовыми пробелами).
    const std::string_view body = m_ectx.m_services.source().outputBody(output_idx);
    const bool prevEndsWithSpace = !body.empty() && (body.back() == ' ' || body.back() == '\t');
    const bool nextStartsWithSpace = !nextText.empty() && (nextText.front() == ' ' || nextText.front() == '\t');
    if (!prevEndsWithSpace && !nextStartsWithSpace) {
        m_ectx.appendTo(output_idx, " ");
    }
}

void CppTranspiler::emitBlockChild(const AstNodeBase& child, MapperFile output_idx) {
    const size_t before = m_ectx.m_services.source().outputBody(output_idx).size();
    if (!is_block_kind(child.kind())) {
        m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix());
    }
    // Внутренние (file-private) символы получают модуль-уникальное имя (internalNameSuffix) —
    // anonymous namespace не нужен: изоляция одноимённых символов модулей обеспечена именем.
    emitLeadingDocumentation(child, output_idx);
    generateNodeToFile(child, output_idx);
    emitTrailingDocumentation(child, output_idx);
    if (m_ectx.m_services.source().outputBody(output_idx).size() != before) {
        const std::string_view body = m_ectx.m_services.source().outputBody(output_idx);
        if (body.empty() || body.back() != '\n') {
            m_ectx.appendTo(output_idx, "\n");
        }
    }
}

void CppTranspiler::emitSequenceBody(const Sequence& node, MapperFile output_idx) {
    // Sequence, ScopeBlock or ModuleNode → walk body. Метки именованных блоков и goto
    // вставляются анализатором (lowering) как отдельные узлы LabelStmt/GotoStmt - здесь
    // только кодогенерация: каждый узел m_body эмитится по своему kind.

    const bool inBlock = m_ectx.m_output.indentLevel() > 0;
    const AstNodeBase* prev = nullptr;
    for (const auto& child : node.m_body) {
        if (!child) {
            continue;
        }
        if (isSuppressedDoc(child->kind())) {
            continue;
        }
        if (inBlock) {
            // Внутри блока - каждый оператор с новой строки с отступом (нормальное форматирование).
            // Для блочных детей (ScopeBlock/sequence/ModuleDecl) отступ выставляет их собственный обход.
            // Перевод строки добавляется ПОСЛЕ каждого реально выведенного узла (а не до),
            // чтобы подавленные доки/пустые bundle'ы не оставляли «сиротских» пустых строк.
            emitBlockChild(*child, output_idx);
        } else {
            // На верхнем уровне (indent==0) - зеркалирование строк исходника.
            emitBlockSeparator(prev, *child, output_idx);
            // Внутренние (file-private) символы получили модуль-уникальное имя (internalNameSuffix);
            // обёртка `namespace { }` не нужна (изоляция обеспечена именем, см. decl_func_emit).
            emitLeadingDocumentation(*child, output_idx);
            generateNodeToFile(*child, output_idx);
            emitTrailingDocumentation(*child, output_idx);
            prev = child.get();
        }
    }
}

// module-level определения (функции/типы/области) эмитятся на namespace как обычно; top-level
// операторы (вкл. `x := ...`) собираются и эмитятся телом синтезированной entry-функции
// `<модуль>_main_` (python-подобно: переменные скрипта - локальные в main). pipeline затем
// дописывает `int main(){ return <entry>(); }` (см. pipeline.cpp single-file-ветку).
void CppTranspiler::emitSingleFileModuleBody(const ModuleNode& node, MapperFile output_idx) {
    // Виды узлов, остающиеся НА ВЕРХНЕМ УРОВНЕ (namespace) — `isModuleDefinitionKind`; прочие
    // (VarDecl/вызовы/управление/...) — top-level операторы скрипта.
    std::vector<const AstNodeBase*> scripts;
    const AstNodeBase* prev = nullptr;
    for (const auto& child : node.m_body) {
        if (!child) {
            continue;
        }
        if (isSuppressedDoc(child->kind())) {
            continue;
        }
        if (isModuleDefinitionKind(child->kind())) {
            emitBlockSeparator(prev, *child, output_idx);
            emitLeadingDocumentation(*child, output_idx);
            generateNodeToFile(*child, output_idx);
            emitTrailingDocumentation(*child, output_idx);
            prev = child.get();
        } else {
            scripts.push_back(child.get());
        }
    }

    if (scripts.empty()) {
        // Чистая библиотека (ни entry, ни top-level операторов): ничего не генерируем.
        // pipeline в single-file-режиме выдаст диагностику (нет `<модуль>_main_` в .cppt).
        return;
    }

    // Синтезируем entry-функцию `<модуль>_main_` (её имя задал Pipeline через
    // configureSingleFile и совпадает с ожидаемым pipeline entry_func_name).
    const std::string entryName = m_ectx.m_unit.singleFileEntryName.empty() ? "trust_script_main_" : m_ectx.m_unit.singleFileEntryName;
    m_ectx.appendTo(output_idx, "\nint " + entryName + "() {\n");
    m_ectx.m_output.scopeStack.push_back({/*indent=*/1});
    m_ectx.m_mode.inCppBlock = true;
    for (const AstNodeBase* child : scripts) {
        if (!child) {
            continue;
        }
        if (isSuppressedDoc(child->kind())) {
            continue;
        }
        emitBlockChild(*child, output_idx);
    }
    m_ectx.appendTo(output_idx, m_ectx.m_output.indentPrefix() + "return 0;\n");
    m_ectx.m_mode.inCppBlock = false;
    m_ectx.m_output.scopeStack.pop_back();
    m_ectx.appendTo(output_idx, "}\n");
}

// Placeholder для нереализованных expression-only kinds: "{}" только в expression-контексте.
void CppTranspiler::emitPlaceholderExpr(MapperFile output_idx) {
    if (m_ectx.m_mode.exprDepth > 0) {
        m_ectx.appendTo(output_idx, "{}");
    }
}

// Унифицированный вывод текста как вложенного выражения (только при m_mode.exprDepth>0).
void CppTranspiler::emitExprText(std::string_view text) {
    if (m_ectx.m_mode.exprDepth > 0) {
        m_ectx.append(text);
    }
}

void CppTranspiler::emitEmbedText(std::string_view text) {
    if (m_ectx.m_mode.exprDepth > 0 && !m_macroGuardNames.empty()) {
        std::vector<std::string> affected;
        for (std::size_t i = 0; i < text.size();) {
            if (std::isalnum(static_cast<unsigned char>(text[i])) == 0 && text[i] != '_') {
                ++i;
                continue;
            }
            std::size_t j = i;
            while (j < text.size() && (std::isalnum(static_cast<unsigned char>(text[j])) != 0 || text[j] == '_')) {
                ++j;
            }
            const std::string_view token = text.substr(i, j - i);
            if (std::find(m_macroGuardNames.begin(), m_macroGuardNames.end(), token) != m_macroGuardNames.end() &&
                std::find(affected.begin(), affected.end(), token) == affected.end()) {
                affected.emplace_back(token);
            }
            i = j;
        }
        if (!affected.empty()) {
            m_ectx.append(macroGuardPop(affected));
            m_ectx.append(text);
            m_ectx.append(macroGuardPushUndef(affected));
            return;
        }
    }
    emitExprText(text);
}

void CppTranspiler::generateNodeToFile(const AstNodeBase& node, MapperFile output_idx) {
    // KIND_DISPATCH_GUARD_BEGIN - внутри блока запрещены if/switch по kind() (см. cmake guard).
    // Единая диспетчеризация ПО KIND (ast/kind_dispatch.hpp, exhaustive consumer): каждый kind
    // реализован - эмиссия либо явный reject/skip; полнота набора проверена static_assert выше.
    // END - не узел: dispatchEmit падает (FAULT), тихого пропуска нет (AGENTS §5).
    m_ectx.m_output.out = output_idx;
    // В statement-контексте expression-kind допустим как standalone-выражение (так его видят
    // блоки и unit-тесты); контекстная проверка выполняется для обратного направления -
    // statement-kind в emitExpr.
    dispatchEmit(node, *this);
    // KIND_DISPATCH_GUARD_END
}

void CppTranspiler::emitExpr(const AstNodeBase* node) {
    // KIND_DISPATCH_GUARD_BEGIN - внутри блока запрещены if/switch по kind() (см. cmake guard).
    if (!node) {
        m_ectx.append("{}");
        return;
    }
    if (m_expr.emitSubstitutedExpr(node)) {
        return;
    }
    // Единая диспетчеризация ПО KIND (ast/kind_dispatch.hpp, exhaustive consumer) - как и для statement.
    // Различие statement/expression - глубина m_ectx.m_mode.exprDepth: visit_<Kind> добавляет
    // mapStart/mapStop и ';' только на верхнем уровне (m_ectx.m_mode.exprDepth==0); вложенный
    // вызов emitExpr (m_ectx.m_mode.exprDepth>0) - только текст выражения (без ';' и map).
    ++m_ectx.m_mode.exprDepth;
    dispatchEmit(*node, *this, KindCategory::ExprOnly);
    --m_ectx.m_mode.exprDepth;
    // KIND_DISPATCH_GUARD_END
}

std::string CppTranspiler::renderExprToString(const AstNodeBase* node) {
    EXPECT(node != nullptr && "renderExprToString: null expression");
    const MapperFile savedOut = m_ectx.m_output.out;
    const int savedDepth = m_ectx.m_mode.exprDepth;
    const bool savedDefaultArg = m_ectx.m_mode.inDefaultArg;
    const std::string name = std::format("trust_default_{}{}", m_exprRenderCounter++, kTranslationUnitExtension);
    MapperFile tmp = m_ectx.m_services.source().addOutput(name);
    m_ectx.m_output.out = tmp;
    m_ectx.m_mode.exprDepth = 0;
    m_ectx.m_mode.inDefaultArg = true;
    m_ectx.m_services.source().suppressMapping();
    // RAII: при исключении внутри emitExpr состояние эмиссии и suppression обязаны быть сняты,
    // а scratch-буфер удалён — иначе следующий saveOutput увидит «артефакт без карты».
    struct RenderStateGuard {
        CppTranspiler& self;
        MapperFile savedOut;
        MapperFile tmp;
        int savedDepth;
        bool savedDefaultArg;
        ~RenderStateGuard() {
            self.m_ectx.m_output.out = savedOut;
            self.m_ectx.m_mode.exprDepth = savedDepth;
            self.m_ectx.m_mode.inDefaultArg = savedDefaultArg;
            self.m_ectx.m_services.source().resumeMapping();
            (void)self.m_ectx.m_services.source().outputDrop(tmp);
        }
    } guard{*this, savedOut, tmp, savedDepth, savedDefaultArg};
    emitExpr(node);
    std::string text = m_ectx.m_services.source().outputResult(tmp);
    return text;
}

std::string CppTranspiler::renderValueForTargetToString(const AstNodeBase* value, TypeId target) {
    EXPECT(value != nullptr && "renderValueForTargetToString: null value");
    const MapperFile savedOut = m_ectx.m_output.out;
    const int savedDepth = m_ectx.m_mode.exprDepth;
    const bool savedDefaultArg = m_ectx.m_mode.inDefaultArg;
    const std::string name = std::format("trust_default_{}{}", m_exprRenderCounter++, kTranslationUnitExtension);
    MapperFile tmp = m_ectx.m_services.source().addOutput(name);
    m_ectx.m_output.out = tmp;
    m_ectx.m_mode.exprDepth = 0;
    m_ectx.m_mode.inDefaultArg = true;
    m_ectx.m_services.source().suppressMapping();
    struct RenderStateGuard {
        CppTranspiler& self;
        MapperFile savedOut;
        MapperFile tmp;
        int savedDepth;
        bool savedDefaultArg;
        ~RenderStateGuard() {
            self.m_ectx.m_output.out = savedOut;
            self.m_ectx.m_mode.exprDepth = savedDepth;
            self.m_ectx.m_mode.inDefaultArg = savedDefaultArg;
            self.m_ectx.m_services.source().resumeMapping();
            (void)self.m_ectx.m_services.source().outputDrop(tmp);
        }
    } guard{*this, savedOut, tmp, savedDepth, savedDefaultArg};
    emitValueForTarget(value, target);
    return m_ectx.m_services.source().outputResult(tmp);
}

void CppTranspiler::emitBodyNode(const AstNodePtr& body, MapperFile output_idx, bool mapBlock, const std::string& beforeCloseLabel,
                                 const std::string& afterOpen) {
    std::vector<AstNodePtr> stmts;
    MapperRange blockRange;
    collectBodyStatements(body, stmts, blockRange);
    m_stmt.emitBlockBodyToFile(stmts, blockRange, output_idx, mapBlock, beforeCloseLabel, afterOpen);
}

// Блоки-обёртки: обход тела; Attr - не обход.
void CppTranspiler::visit_sequence(const Sequence& n) {
    emitSequenceBody(n, m_ectx.m_output.out);
}

// Единая эмиссия приведения формы тензора: `(expr).reshape(d0, d1, …)`.
void CppTranspiler::emitTensorReshape(const std::vector<uint64_t>& dims) {
    if (dims.empty()) {
        return;
    }
    m_ectx.append(".reshape(");
    for (std::size_t i = 0; i < dims.size(); ++i) {
        if (i != 0) {
            m_ectx.append(", ");
        }
        m_ectx.append(std::to_string(dims[i]));
    }
    m_ectx.append(")");
}

// Return/Throw inline; Break/Continue → goto.
bool CppTranspiler::needsRefValueWrap(TypeId target, TypeId sourceType) const {
    if (target == INVALID_TYPE_ID) {
        return false;
    }
    const std::optional<RefType> targetKind = typeRefOf(target);
    if (!targetKind.has_value() || refAxisOf(*targetKind) != RefAxis::Shared) {
        return false;
    }
    if (sourceType == INVALID_TYPE_ID) {
        return true;
    }
    return isRefValueWrapConversion(m_ectx.m_services.readTypes(), sourceType, target);
}

bool CppTranspiler::needsRefValueWrap(const AstNodeBase* value, TypeId target) const {
    if (value == nullptr) {
        return false;
    }
    return needsRefValueWrap(target, ast::materializedValueType(*value).getTypeId());
}

void CppTranspiler::emitValueForTarget(const AstNodeBase* value, TypeId target) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    // `_` (none-литерал) в позиции значения: пустое значение обёртки (`Optional` → std::nullopt;
    // `shared`/`weak`/`unique` → пустая обёртка) — единый путь возврата/аргумента/элемента литерала.
    if (value != nullptr && isNoneMarker(value) && target != INVALID_TYPE_ID && isNoneLiteralTargetType(reg, target)) {
        if (isOptionalCppTarget(reg, target)) {
            m_ectx.append(optionalNulloptCpp(reg, m_ectx.cppFactsView()));
            return;
        }
        const TypeId tc = reg.store().desugaredTypeId(target);
        const std::optional<RefType> rk = typeRefOf(getTypeKind(tc));
        if (rk.has_value() && isSmartRefKind(*rk)) {
            if (const std::optional<std::string> cpp = m_names.emitTypeName(target)) {
                m_ectx.append(*cpp + "{}");
                return;
            }
        }
    }
    // `&lvalue` (dependent-borrow) в нативный указатель `ptr<T>` (C++ `T*`): эмитим АДРЕС
    // операнда `&<operand>` (легаси-стиль `out`-параметров `void f(T* out)`); `dependent` сам по
    // себе эмитится как объект (`T&`), что для указательной цели дало бы `T* p = v` — невалидный C++.
    if (value != nullptr && target != INVALID_TYPE_ID && typeRefOf(reg.store().desugaredTypeId(target)) == RefType::kPtr) {
        const auto* make = value->is<RefMakeExpr>() ? value->as<RefMakeExpr>() : nullptr;
        if (make != nullptr && !make->m_body.empty() && make->m_lowering == RefMakeExpr::MakeLowering::kReference) {
            m_ectx.append("&");
            emitExpr(make->m_body[0].get());
            return;
        }
    }
    // Тензор-цель из строки/словаря: объявленная языковая конверсия -> именованный вызов фабрики
    // провайдера (`trust::Tensor<Elem>::fromString` / `fromDict`). Единственный владелец решения —
    // tensorSourceKindOf/tensorSourceFactory (общий с семантикой). Источник-тензор эмитится как есть.
    if (value != nullptr && target != INVALID_TYPE_ID && reg.store().isTensorType(target)) {
        const TypeId source = ast::materializedValueType(*value).getTypeId();
        if (source != INVALID_TYPE_ID && !reg.store().isTensorType(source)) {
            const TensorSourceKind kind = tensorSourceKindOf(reg, source);
            const char* factory = tensorSourceFactory(kind);
            if (factory != nullptr) {
                if (const std::optional<std::string> elemCpp = m_names.emitTypeName(reg.store().tensorElementType(target))) {
                    m_ectx.append("trust::Tensor<" + *elemCpp + ">::" + factory + "(");
                    emitExpr(value);
                    m_ectx.append(")");
                    // Строка даёт ранг-1 тензор кодов символов, словарь — свою форму; при статической
                    // форме цели результат приводится к ней (единый reshape-эмиттер).
                    if (kind == TensorSourceKind::Str || kind == TensorSourceKind::Dict || kind == TensorSourceKind::Range) {
                        emitTensorReshape(reg.store().tensorDimensions(target));
                    }
                    return;
                }
            }
        }
    }
    // View `std::span<Elem>` → владеющий `std::vector<Elem>` (C++-материализация диапазона
    // итераторов; семантика разрешает эту конверсию как единственную view→container).
    if (value != nullptr && target != INVALID_TYPE_ID) {
        const TypeId source = ast::materializedValueType(*value).getTypeId();
        if (source != INVALID_TYPE_ID) {
            const TypeId sourceCanon = reg.store().desugaredTypeId(source);
            const TypeId targetCanon = reg.store().desugaredTypeId(target);
            const std::optional<TypeId> spanTemplate = reg.findType(type::Span);
            const bool sourceIsSpan = spanTemplate.has_value() && reg.store().isNativeTemplateType(sourceCanon) &&
                                      reg.store().nativeTemplateOwner(sourceCanon) == reg.store().desugaredTypeId(*spanTemplate);
            if (sourceIsSpan && reg.store().isVectorType(targetCanon)) {
                if (const std::optional<std::string> cpp = m_names.emitTypeName(target)) {
                    m_ectx.append("trust::spanToVector<" + *cpp + ">(");
                    emitExpr(value);
                    m_ectx.append(")");
                    return;
                }
            }
        }
    }
    if (value != nullptr && target != INVALID_TYPE_ID && isAnyType(target, reg)) {
        // Тип значения читает единый проектор материализованных слотов (владелец факта — семантика):
        // кодоген тип НЕ выводит повторно ([backend.no-reanalysis]).
        emitAnyValue(value, ast::materializedValueType(*value), AnyCarrier::kLangType);
        return;
    }
    // Цель — набор-значение (variant): значение эмитится в СВОЁМ материализованном типе, чтобы
    // C++ выбрал альтернативу варианта (тип элемента не выводится заново, [backend.no-reanalysis]).
    if (value != nullptr && target != INVALID_TYPE_ID && isTypeSetType(target, reg)) {
        emitVariantAlternativeValue(value, target, ast::materializedValueType(*value));
        return;
    }
    // Строковый литерал → невладеющий view std::string_view/std::span: конструируем view над статическим
    // буфером литерала (`sizeof(literal)-1`: NUL не входит; constexpr-пригодно). Единая точка
    // target-directed конверсии (симметрично arrayElementValueCompatible).
    if (value != nullptr && target != INVALID_TYPE_ID && value->kind() == ParserToken::Kind::StrChar && reg.store().isStaticViewType(target)) {
        if (const std::optional<std::string> cpp = m_names.emitTypeName(target)) {
            const std::string lit = renderExprToString(value);
            const TypeId targetCanon = reg.store().desugaredTypeId(target);
            const std::optional<TypeId> spanId = reg.findType(type::Span);
            const auto& viewArgs = reg.store().nativeTemplateArgs(targetCanon);
            const TypeId viewElem = viewArgs.empty()
                                        ? INVALID_TYPE_ID
                                        : getUnqualifiedType(isLowConstValueType(viewArgs.front()) ? withoutLowConst(viewArgs.front()) : viewArgs.front());
            const bool spanOfBytes = spanId.has_value() && reg.store().isNativeTemplateType(targetCanon) &&
                                     reg.store().nativeTemplateOwner(targetCanon) == reg.store().desugaredTypeId(*spanId) && viewElem != INVALID_TYPE_ID &&
                                     reg.store().desugaredTypeId(viewElem) == reg.store().desugaredTypeId(reg.getType(type::UInt8));
            if (spanOfBytes) {
                // `std::span<const uint8_t>` непосрественно из `const char*` не строится: trust-хелпер
                // переинтерпретирует байты (`@trust/span.hpp`, драйвер include — из фактов типа).
                m_ectx.append("trust::byteSpanOfLiteral(" + lit + ", sizeof(" + lit + ") - 1)");
                return;
            }
            m_ectx.append(*cpp + "(" + lit + ", sizeof(" + lit + ") - 1)");
            return;
        }
    }
    // Результат — ССЫЛОЧНЫЙ вид оси shared: значение оборачивается ЕДИНОЙ фабрикой по типу-владельцу
    // (`trust::ref_from_value<Owner>`/`ref_from_emplace<Owner>`/`ref_from_emplace_as<Owner, Actual>`,
    // где Owner — C++-имя целевого владельца: `std::shared_ptr<T>` или `trust::AccessShared<T,P,I>`).
    // Уже-shared источник копируется как есть (identity) — решение принимает единственный предикат
    // `needsRefValueWrap` (A2/[fact.owner]). Кодоген не ветвится по виду ссылки.
    if (needsRefValueWrap(value, target)) {
        if (const std::optional<std::string> cpp = m_names.emitTypeName(target)) {
            const TypeId pointee = reg.store().getPointeeType(reg.store().desugaredTypeId(target));
            // Конструкция record-класса с выбранным конструктором (`:T(args)`/`T(args)`) —
            // in-place создание в control block (`from_emplace`/`from_emplace_as`): без временного
            // объекта и без лишнего копирования (важно при пользовательском деструкторе/AST).
            const DictLiteralNode* ctorDict = nullptr;
            const CallExpr* ctorCall = nullptr;
            if (value->kind() == ParserToken::Kind::DictLiteral) {
                const auto* dict = value->as<DictLiteralNode>();
                if (dict != nullptr && ast::callSiteOf(*dict).effectiveSignature() != INVALID_TYPE_ID) {
                    ctorDict = dict;
                }
            } else if (value->kind() == ParserToken::Kind::CallExpr) {
                const auto* call = value->as<CallExpr>();
                if (call != nullptr && ast::callSiteOf(*call).effectiveSignature() != INVALID_TYPE_ID && call->m_callee &&
                    call->m_callee->kind() == ParserToken::Kind::Ident) {
                    const auto* ident = call->m_callee->as<IdentName>();
                    if (ident != nullptr && ident->resolvedDecl != nullptr && isTypeDeclKind(ident->resolvedDecl->kind())) {
                        ctorCall = call;
                    }
                }
            }
            // Статический тип значения (владелец факта — семантика); у КОНСТРУКТОРА объявленного
            // возврата нет, и в теле собственного класса `resultState` пуст — тогда источником служит
            // callee-тип конструктора. Решение о конкретном/неизвестном типе — по нему.
            TypeId source = ast::materializedValueType(*value).getTypeId();
            if (source == INVALID_TYPE_ID && value->kind() == ParserToken::Kind::CallExpr) {
                const auto* call = value->as<CallExpr>();
                if (call->m_callee != nullptr && call->m_callee->kind() == ParserToken::Kind::Ident) {
                    source = call->m_callee->as<IdentName>()->resolvedTypeId;
                }
            }
            if ((ctorDict != nullptr || ctorCall != nullptr) && pointee != INVALID_TYPE_ID && source != INVALID_TYPE_ID) {
                const bool derived = reg.store().desugaredTypeId(source) != reg.store().desugaredTypeId(pointee) && isSubtypeOf(reg, source, pointee);
                std::string sourceCpp;
                if (derived) {
                    const std::optional<std::string> sc = m_names.emitTypeName(source);
                    if (!sc.has_value() || sc->empty()) {
                        FAULT("unable to generate C++ type for shared emplace pointee '{}'", reg.printer().typeNameOf(source));
                    }
                    sourceCpp = *sc;
                }
                m_ectx.append(derived ? ("trust::ref_from_emplace_as<" + *cpp + ", " + sourceCpp + ">(") : ("trust::ref_from_emplace<" + *cpp + ">("));
                const auto emitArgValue = [&](const AstNodeBase* arg, TypeId castTarget) {
                    if (arg == nullptr) {
                        return;
                    }
                    if (castTarget == INVALID_TYPE_ID) {
                        emitExpr(arg);
                    } else if (isAnyType(castTarget, reg) || isTypeSetType(castTarget, reg)) {
                        emitValueForTarget(arg, castTarget);
                    } else {
                        m_expr.emitCastOperand(arg, castTarget);
                    }
                };
                bool firstArg = true;
                if (ctorCall != nullptr) {
                    const std::size_t argc = ast::argumentCount(*ctorCall);
                    const std::span<const TypeId> ctorCasts = ast::callSiteOf(*ctorCall).argumentCasts();
                    for (std::size_t i = 0; i < argc; ++i) {
                        const AstNodeBase* arg = ast::argumentValueAt(*ctorCall, i);
                        if (!firstArg) {
                            m_ectx.append(", ");
                        }
                        firstArg = false;
                        emitArgValue(arg, i < ctorCasts.size() ? ctorCasts[i] : INVALID_TYPE_ID);
                    }
                } else {
                    std::size_t valueIndex = 0;
                    const std::span<const TypeId> ctorCasts = ast::callSiteOf(*ctorDict).argumentCasts();
                    for (const auto& el : ctorDict->m_body) {
                        if (!el || !el->is<ElementMember>()) {
                            continue;
                        }
                        const AstNodeBase* arg = static_cast<const ElementMember&>(*el).m_value.get();
                        if (arg == nullptr) {
                            continue;
                        }
                        if (!firstArg) {
                            m_ectx.append(", ");
                        }
                        firstArg = false;
                        emitArgValue(arg, valueIndex < ctorCasts.size() ? ctorCasts[valueIndex] : INVALID_TYPE_ID);
                        ++valueIndex;
                    }
                }
                m_ectx.append(")");
                return;
            }
            // Фабрика значения по типу-владельцу: фактический тип производного значения сохраняется
            // внутри `OwnerFactory` (срез невозможен); кодоген вид ссылки не различает.
            m_ectx.append("trust::ref_from_value<" + *cpp + ">(");
            emitExpr(value);
            m_ectx.append(")");
            return;
        }
    }
    // Ковариантный UPCAST ссылок (`shared<D>`→`shared<B>` при `D <: B`): копирующий конструктор
    // обёртки — explicit, поэтому copy-init (`return d;`, `T x = d;`) c ним не сработал бы; эмитим
    // прямую инициализацию целевым типом. Единая точка эмиссии ссылочной обёртки ([fact.owner]/[fact.single-derivation]).
    if (value != nullptr && target != INVALID_TYPE_ID) {
        const std::optional<RefType> targetKind = typeRefOf(reg.store().desugaredTypeId(target));
        if (targetKind.has_value() && refAxisOf(*targetKind) == RefAxis::Shared) {
            const TypeId source = ast::materializedValueType(*value).getTypeId();
            if (source != INVALID_TYPE_ID && isCovariantRefConversion(reg, source, target)) {
                if (const std::optional<std::string> cpp = m_names.emitTypeName(target)) {
                    m_ectx.append(*cpp + "(");
                    emitExpr(value);
                    m_ectx.append(")");
                    return;
                }
            }
        }
    }
    emitExpr(value);
}

void CppTranspiler::emitVariantAlternativeValue(const AstNodeBase* value, TypeId target, QualType valueState) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId source = valueState.getTypeId();
    if (value == nullptr || source == INVALID_TYPE_ID || isTypeSetType(source, reg)) {
        emitExpr(value);
        return;
    }
    const TypeId sourceC = reg.store().desugaredTypeId(source);
    // Альтернатива набора, которой принадлежит значение: точное совпадение identity, иначе —
    // арифметическая альтернатива (числовое значение может войти в более широкую числовую ветку).
    TypeId alternative = source;
    bool matched = false;
    if (const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(reg.store().desugaredTypeId(target)); set != nullptr) {
        for (const TypeSetBranchData& branch : set->branches) {
            if (reg.store().desugaredTypeId(branch.root) == sourceC) {
                alternative = branch.root;
                matched = true;
                break;
            }
        }
        if (!matched && isArithmeticGroup(typeGroupOf(sourceC))) {
            for (const TypeSetBranchData& branch : set->branches) {
                if (isArithmeticGroup(reg.groupOf(branch.root))) {
                    alternative = branch.root;
                    matched = true;
                    break;
                }
            }
        }
    }
    const bool needsWrap = is_literal_kind(value->kind()) || (matched && reg.store().desugaredTypeId(alternative) != sourceC);
    const std::optional<std::string> cpp = m_names.emitTypeName(needsWrap ? alternative : source);
    if (needsWrap && cpp && !cpp->empty() && value->kind() != ParserToken::Kind::RationalLiteral) {
        m_ectx.append(*cpp + "(");
        emitExpr(value);
        m_ectx.append(")");
    } else {
        emitExpr(value);
    }
}

void CppTranspiler::emitAnyValue(const AstNodeBase* value, QualType valueState, AnyCarrier carrier) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    const TypeId source = valueState.getTypeId();
    if (source == INVALID_TYPE_ID || isAnyType(source, reg)) {
        emitExpr(value);
        return;
    }
    std::string carrierCppName(kAnyRuntimeCppName);
    if (carrier == AnyCarrier::kLangType) {
        carrierCppName = m_names.anyTypeName();
    }
    // Тег — runtime-форма trust-типа значения (registry_index встроенных типов в ABI не входит).
    const QualType tag = m_names.toRuntimeType(valueState);
    m_ectx.append(carrierCppName + std::format("{{trust::QualType::fromRaw(0x{:x}), ", tag.raw()));
    // Литерал печатается в C++-типе своего trust-типа (по нему выбирается ветка variant); RationalLiteral
    // уже эмитится как `trust::Rational(...)`. Категорию значения определяет группа тега, а не C++-тип.
    const std::optional<std::string> cpp = m_names.emitTypeName(source);
    if (cpp && !cpp->empty() && is_literal_kind(value->kind()) && value->kind() != ParserToken::Kind::RationalLiteral) {
        m_ectx.append(*cpp + "(");
        emitExpr(value);
        m_ectx.append(")");
    } else {
        emitExpr(value);
    }
    m_ectx.append("}");
}

void CppTranspiler::emitJumpValue(std::string_view keyword, const JumpStmt& n) {
    // Синтетические jump-узлы lowering (void-return по имени функции) не имеют Term →
    // range невалиден → маппинг пропускается (нет исходного trust-текста).
    const MapperRange r = n.range();
    std::unique_ptr<MapperScope> scope;
    if (!r.isInvalid()) {
        scope = std::make_unique<MapperScope>(m_ectx.m_services.source(), r, m_ectx.m_output.out);
    }
    auto returnTypeOfJump = [&]() -> TypeId {
        TypeId returnType = INVALID_TYPE_ID;
        if (n.m_funcDecl != nullptr && n.m_funcDecl->m_type != nullptr && n.m_funcDecl->m_type->kind() == ParserToken::Kind::TypeName) {
            const auto* annotation = n.m_funcDecl->m_type->as<IdentType>();
            if (annotation != nullptr) {
                returnType = annotation->resolvedState.isValid() ? annotation->resolvedState.getTypeId() : annotation->resolvedTypeId;
            }
        }
        return returnType;
    };
    if (n.m_value != nullptr && isNoneMarker(n.m_value.get())) {
        const TypeId returnType = returnTypeOfJump();
        const TypeReadModel& reg = m_ectx.m_services.readTypes();
        const bool voidTarget = returnType == INVALID_TYPE_ID || typeGroupOf(getTypeKind(reg.store().desugaredTypeId(returnType))) == Group::kVoid;
        m_ectx.append(keyword);
        if (!voidTarget) {
            m_ectx.append(" ");
            emitValueForTarget(n.m_value.get(), returnType);
        }
        m_ectx.append(";");
        return;
    }
    if (n.m_value) {
        m_ectx.append(keyword);
        m_ectx.append(" ");
        // Целевой тип возврата — материализованный тип аннотации функции (`:Any` → носитель с тегом).
        // При наличии квалификаторов (const/reftype/policy) аннотация несёт их в `resolvedState` —
        // это ПОЛНЫЙ тип цели (напр. `Shared<A>`), иначе — pointee. Единый владелец обёртки:
        // emitValueForTarget сам эмитит `trust::ref_from_value<Owner>(<value>)` для ссылочной цели
        // `shared`; здесь обёртка НЕ дублируется (A2/[fact.owner]).
        TypeId returnType = INVALID_TYPE_ID;
        if (n.m_funcDecl != nullptr && n.m_funcDecl->m_type != nullptr && n.m_funcDecl->m_type->kind() == ParserToken::Kind::TypeName) {
            const auto* annotation = n.m_funcDecl->m_type->as<IdentType>();
            if (annotation != nullptr) {
                returnType = annotation->resolvedState.isValid() ? annotation->resolvedState.getTypeId() : annotation->resolvedTypeId;
            }
        }
        emitValueForTarget(n.m_value.get(), returnType);
        m_ectx.append(";");
    } else {
        // `_` в Optional-возврате — пустое значение (std::nullopt), не void-возврат.
        TypeId returnType = INVALID_TYPE_ID;
        if (n.m_funcDecl != nullptr && n.m_funcDecl->m_type != nullptr) {
            if (const auto* annotation = n.m_funcDecl->m_type->as<IdentType>(); annotation != nullptr) {
                returnType = annotation->resolvedTypeId;
            }
        }
        if (isOptionalCppTarget(m_ectx.m_services.readTypes(), returnType)) {
            m_ectx.append(keyword);
            m_ectx.append(" " + optionalNulloptCpp(m_ectx.m_services.readTypes(), m_ectx.cppFactsView()) + ";");
            return;
        }
        m_ectx.append(keyword);
        m_ectx.append(";");
    }
}

// AstNodeAttr-kind'ы, не генерируемые как statement → осознанный Skip (узел не производится).
void CppTranspiler::visit_Program(const AstNodeAttr& node) {
    // Program - корневой маркер, не узел AST (нет производителя).
    faultUnexpectedKind("CppTranspiler", node);
}

// Kind=InitCond — Term-only носитель; конвертер не строит из него AST-узел.
void CppTranspiler::visit_InitCond(const Sequence& node) {
    faultUnexpectedKind("CppTranspiler", node);
}

// Kind=NotApplicable: узел никогда не строится (convertForKind<NotApplicable> → Fatal), в AST не
// появляется. Достижение кодогена - инвариант-нарушение.
void CppTranspiler::visit_NotApplicable(const AstNodeAttr& node) {
    faultUnexpectedKind("CppTranspiler", node);
}

// Kind=TypeSet: набор типов (`:A + :B`) допустим ТОЛЬКО как тип (определение/параметр/возврат).
// Узел доходит до кодогена лишь при использовании набора КАК ЗНАЧЕНИЯ → явная ошибка
// (без молчаливой пустой инициализации).
void CppTranspiler::visit_TypeSet(const Sequence& node) {
    FAULT("type set is allowed only as a type, not as a value");
}

void CppTranspiler::visit_ModuleDecl(const ModuleNode& n) {
    m_decl.visit_ModuleDecl(n);
}

void CppTranspiler::visit_VarDecl(const VarDecl& n) {
    m_decl.visit_VarDecl(n);
}

void CppTranspiler::visit_FuncDecl(const FuncDecl& n) {
    m_decl.visit_FuncDecl(n);
}

void CppTranspiler::visit_TypeDecl(const Binary& n) {
    m_decl.visit_TypeDecl(n);
}

void CppTranspiler::visit_NameDecl(const Binary& n) {
    m_decl.visit_NameDecl(n);
}

void CppTranspiler::visit_WalrusExpr(const Binary& n) {
    // Walrus `(name := expr)` разворачивается ПРЕ-семантически (captureLastResult): объявление
    // поднимается в начало блока, узел заменяется ссылкой на имя. До кодогена узел не доходит.
    faultUnexpectedKind("CppTranspiler", n);
}

void CppTranspiler::visit_EnumDecl(const Sequence& n) {
    m_decl.visit_EnumDecl(n);
}

void CppTranspiler::visit_EnumMemberList(const Sequence& n) {
    m_decl.visit_EnumMemberList(n);
}

void CppTranspiler::visit_StructDecl(const RecordDecl& n) {
    m_decl.visit_StructDecl(n);
}

void CppTranspiler::visit_ClassDecl(const ClassDecl& n) {
    m_decl.visit_ClassDecl(n);
}

void CppTranspiler::visit_StructField(const Sequence& n) {
    m_decl.visit_StructField(n);
}

void CppTranspiler::visit_ScopeBlock(const ScopeBlock& n) {
    m_stmt.visit_ScopeBlock(n);
}

void CppTranspiler::visit_DestructureDecl(const DestructureDecl& n) {
    m_stmt.visit_DestructureDecl(n);
}

void CppTranspiler::visit_ReturnStmt(const JumpStmt& n) {
    m_stmt.visit_ReturnStmt(n);
}

void CppTranspiler::visit_ThrowStmt(const JumpStmt& n) {
    m_stmt.visit_ThrowStmt(n);
}

void CppTranspiler::visit_AwaitExpr(const AwaitExpr& n) {
    m_expr.visit_AwaitExpr(n);
}

void CppTranspiler::visit_WhenAll(const Sequence& n) {
    m_stmt.visit_When(n);
}

void CppTranspiler::visit_WhenAny(const Sequence& n) {
    m_stmt.visit_When(n);
}

void CppTranspiler::visit_CoroutineYield(const JumpStmt& n) {
    m_stmt.visit_CoroutineYield(n);
}

void CppTranspiler::visit_BreakStmt(const JumpStmt& n) {
    m_stmt.visit_BreakStmt(n);
}

void CppTranspiler::visit_ContinueStmt(const JumpStmt& n) {
    m_stmt.visit_ContinueStmt(n);
}

void CppTranspiler::visit_GotoStmt(const LabelRef& n) {
    m_stmt.visit_GotoStmt(n);
}

void CppTranspiler::visit_LabelStmt(const LabelRef& n) {
    m_stmt.visit_LabelStmt(n);
}

void CppTranspiler::visit_SemicolonStmt(const SemicolonStmt& n) {
    m_stmt.visit_SemicolonStmt(n);
}

void CppTranspiler::visit_ErrorExpr(const ErrorExpr& node) {
    // ErrorExpr создаётся diagnose-then-replace и означает уже сообщённую ошибку: кодоген после
    // ошибки не выполняется. Достижение здесь - нарушение инварианта, а не «тихий» пропуск.
    faultUnexpectedKind("CppTranspiler", node);
}

void CppTranspiler::visit_IfStmt(const IfStmt& n) {
    m_stmt.visit_IfStmt(n);
}

void CppTranspiler::visit_WhileStmt(const WhileStmt& n) {
    m_stmt.visit_WhileStmt(n);
}

void CppTranspiler::visit_DoWhileStmt(const DoWhileStmt& n) {
    m_stmt.visit_DoWhileStmt(n);
}

void CppTranspiler::visit_MatchingStmt(const MatchStmt& n) {
    m_stmt.visit_MatchingStmt(n);
}

void CppTranspiler::visit_WithStmt(const WithStmt& n) {
    m_stmt.visit_WithStmt(n);
}

void CppTranspiler::visit_AssignmentStmt(const AstNodeAttr& n) {
    m_stmt.visit_AssignmentStmt(n);
}

void CppTranspiler::visit_BlockStmt(const AstNodeAttr& n) {
    m_stmt.visit_BlockStmt(n);
}

void CppTranspiler::visit_ThenBlock(const AstNodeAttr& n) {
    m_stmt.visit_ThenBlock(n);
}

void CppTranspiler::visit_ElseBlock(const AstNodeAttr& n) {
    m_stmt.visit_ElseBlock(n);
}

void CppTranspiler::visit_WhileElseBlock(const AstNodeAttr& n) {
    m_stmt.visit_WhileElseBlock(n);
}

void CppTranspiler::visit_TryCatchStmt(const TryCatchStmt& n) {
    m_stmt.visit_TryCatchStmt(n);
}

void CppTranspiler::visit_CatchBlock(const CatchBlock& n) {
    m_stmt.visit_CatchBlock(n);
}

void CppTranspiler::visit_MatchingCase(const AstNodeAttr& n) {
    m_stmt.visit_MatchingCase(n);
}

void CppTranspiler::visit_MatchingElseBlock(const AstNodeAttr& n) {
    m_stmt.visit_MatchingElseBlock(n);
}

void CppTranspiler::visit_Attr(const Sequence& n) {
    m_expr.visit_Attr(n);
}

void CppTranspiler::visit_Parameter(const Parameter& n) {
    m_expr.visit_Parameter(n);
}

void CppTranspiler::visit_TemplateParam(const TemplateParam& n) {
    m_expr.visit_TemplateParam(n);
}

void CppTranspiler::visit_Capture(const Capture& n) {
    m_expr.visit_Capture(n);
}

void CppTranspiler::visit_PositionalArgument(const CallArgument& n) {
    m_expr.visit_PositionalArgument(n);
}

void CppTranspiler::visit_NamedArgument(const CallArgument& n) {
    m_expr.visit_NamedArgument(n);
}

void CppTranspiler::visit_DictElement(const ElementMember& n) {
    m_expr.visit_DictElement(n);
}

void CppTranspiler::visit_VariantMember(const ElementMember& n) {
    m_expr.visit_VariantMember(n);
}

void CppTranspiler::visit_EnumMember(const ElementMember& n) {
    m_expr.visit_EnumMember(n);
}

void CppTranspiler::visit_TypeSetMember(const TypeSetMember& n) {
    m_expr.visit_TypeSetMember(n);
}

void CppTranspiler::visit_LastResultRef(const SystemRefExpr& n) {
    m_expr.visit_LastResultRef(n);
}

void CppTranspiler::visit_ParentRef(const SystemRefExpr& n) {
    m_expr.visit_ParentRef(n);
}

void CppTranspiler::visit_ArgsDictRef(const SystemRefExpr& n) {
    m_expr.visit_ArgsDictRef(n);
}

void CppTranspiler::visit_SelfExpr(const SelfExpr& n) {
    m_expr.visit_SelfExpr(n);
}

void CppTranspiler::visit_ArgRefExpr(const ArgRefExpr& n) {
    m_expr.visit_ArgRefExpr(n);
}

void CppTranspiler::visit_ContextTypeValue(const ContextTypeValue& n) {
    m_expr.visit_ContextTypeValue(n);
}

void CppTranspiler::visit_TypeInfoRef(const TypeInfoExpr& n) {
    m_expr.visit_TypeInfoRef(n);
}

void CppTranspiler::visit_AssignOp(const Binary& n) {
    m_expr.visit_AssignOp(n);
}

void CppTranspiler::visit_AppendStmt(const Binary& n) {
    m_expr.visit_AppendStmt(n);
}

void CppTranspiler::visit_MathOp(const Binary& n) {
    m_expr.visit_MathOp(n);
}

void CppTranspiler::visit_IncDecOp(const Binary& n) {
    m_expr.visit_IncDecOp(n);
}

void CppTranspiler::visit_BitwiseOp(const Binary& n) {
    m_expr.visit_BitwiseOp(n);
}

void CppTranspiler::visit_CompareOp(const Binary& n) {
    m_expr.visit_CompareOp(n);
}

void CppTranspiler::visit_LogicalOp(const Binary& n) {
    m_expr.visit_LogicalOp(n);
}

void CppTranspiler::visit_CoalesceOp(const Binary& n) {
    m_expr.visit_CoalesceOp(n);
}

void CppTranspiler::visit_CastOp(const Binary& n) {
    m_expr.visit_CastOp(n);
}

void CppTranspiler::visit_MemberAccess(const Binary& n) {
    m_expr.visit_MemberAccess(n);
}

void CppTranspiler::visit_SafeField(const Binary& n) {
    m_expr.visit_SafeField(n);
}

void CppTranspiler::visit_ArrayAccess(const Binary& n) {
    m_expr.visit_ArrayAccess(n);
}

void CppTranspiler::visit_IntLiteral(const Literal& n) {
    m_expr.visit_IntLiteral(n);
}

void CppTranspiler::visit_RationalLiteral(const Literal& n) {
    m_expr.visit_RationalLiteral(n);
}

void CppTranspiler::visit_StrChar(const Literal& n) {
    m_expr.visit_StrChar(n);
}

void CppTranspiler::visit_StrWChar(const Literal& n) {
    m_expr.visit_StrWChar(n);
}

void CppTranspiler::visit_StrTChar(const Literal& n) {
    m_expr.visit_StrTChar(n);
}

void CppTranspiler::visit_StrChar8(const Literal& n) {
    m_expr.visit_StrChar8(n);
}

void CppTranspiler::visit_StrChar16(const Literal& n) {
    m_expr.visit_StrChar16(n);
}

void CppTranspiler::visit_StrChar32(const Literal& n) {
    m_expr.visit_StrChar32(n);
}

void CppTranspiler::visit_FloatLiteral(const Literal& n) {
    m_expr.visit_FloatLiteral(n);
}

void CppTranspiler::visit_ContextMacro(const ContextMacro& n) {
    m_expr.visit_ContextMacro(n);
}

void CppTranspiler::visit_CheckAreaStmt(const CheckAreaStmt& n) {
    // Маркер @_CHECK_AREA_ должен быть удалён анализатором (NameResolutionPass).
    // Если он дожил до кодогенерации - ошибка логики, а не тихий пропуск.
    (void)n;
    FAULT("CheckAreaStmt reached the transpiler (must be removed by the analyzer)");
}

void CppTranspiler::visit_DebugStmt(const DebugStmt& n) {
    // Маркеры @_DEBUG_/@_DEBUG_SCOPE_ должны быть удалены анализатором (NameResolutionPass).
    // Если они дожили до кодогенерации - ошибка логики, а не тихий пропуск.
    (void)n;
    FAULT("DebugStmt reached the transpiler (must be removed by the analyzer)");
}

void CppTranspiler::visit_EmbedExpr(const RawText& n) {
    m_expr.visit_EmbedExpr(n);
}

void CppTranspiler::visit_SystemName(const SystemName& n) {
    // Системный литерал потребляется рефлекторами/семантикой; до кодогена доходить не должен.
    faultUnexpectedKind("CppTranspiler", n);
}

void CppTranspiler::visit_Document(const RawText& n) {
    m_expr.visit_Document(n);
}

void CppTranspiler::visit_Ident(const IdentName& n) {
    m_expr.visit_Ident(n);
}

void CppTranspiler::visit_TypeName(const IdentType& n) {
    m_expr.visit_TypeName(n);
}

void CppTranspiler::visit_CallExpr(const CallExpr& n) {
    m_expr.visit_CallExpr(n);
}

void CppTranspiler::visit_VarRef(const AstNodeAttr& n) {
    m_expr.visit_VarRef(n);
}

void CppTranspiler::visit_ArrayInit(const DictLiteralNode& n) {
    m_expr.visit_ArrayInit(n);
}

void CppTranspiler::visit_DictLiteral(const DictLiteralNode& n) {
    m_expr.visit_DictLiteral(n);
}

void CppTranspiler::visit_Tuple(const DictLiteralNode& n) {
    m_expr.visit_Tuple(n);
}

void CppTranspiler::visit_RangeExpr(const RangeExpr& n) {
    m_expr.visit_RangeExpr(n);
}

void CppTranspiler::visit_RefMakeExpr(const RefMakeExpr& n) {
    m_expr.visit_RefMakeExpr(n);
}

void CppTranspiler::visit_RefTakeExpr(const RefTakeExpr& n) {
    m_expr.visit_RefTakeExpr(n);
}

void CppTranspiler::visit_RefLockExpr(const Sequence& n) {
    m_expr.visit_RefLockExpr(n);
}

void CppTranspiler::visit_RefLockDeref(const Sequence& n) {
    m_expr.visit_RefLockDeref(n);
}

void CppTranspiler::visit_Ellipsis(const Sequence& n) {
    m_expr.visit_Ellipsis(n);
}

void CppTranspiler::visit_Filling(const Sequence& n) {
    m_expr.visit_Filling(n);
}

void CppTranspiler::visit_TrustContract(const TrustContract& n) {
    m_contract.visit_TrustContract(n);
}

void CppTranspiler::visit_TrustElem(const TrustElem& n) {
    m_contract.visit_TrustElem(n);
}

} // namespace trust
