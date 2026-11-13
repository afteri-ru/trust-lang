#include "transpiler/emit/decl_emit.hpp"
#include "transpiler/emit/decl_emit_common.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/types.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/call.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
namespace trust {

namespace {

/// Квалификаторы функции из атрибутов: лидирующие (__attribute__((const/pure)), constexpr)
/// и завершающий (noexcept). Для МЕТОДА класса добавляются `virtual` (лидирующий) и
/// `override` (завершающий) по атрибутам `@[virtual]`/`@[override]`.
void initFuncQualifiers(const FuncDecl& func, const AttrPool& attrs, bool isMember, std::string& lead, std::string& trail) {
    if (isMember && func.has_attr(attrs, attr::Virtual)) {
        lead = "virtual " + lead; // лидирующий: перед типом возврата
    }
    if (func.has_attr(attrs, attr::FuncConst)) {
        lead += "__attribute__((const)) ";
    }
    if (func.has_attr(attrs, attr::FuncPure)) {
        lead += "__attribute__((pure)) ";
    }
    if (func.has_attr(attrs, attr::FuncConstexpr)) {
        lead += "constexpr ";
    }
    if (func.has_attr(attrs, attr::NoExcept)) {
        trail += " noexcept";
    }
    if (isMember && func.has_attr(attrs, attr::Override)) {
        trail += " override"; // завершающий: после списка параметров
    }
}

} // namespace

namespace {

/// Специализация эмитит ОДНО объявление несколько раз: source-map уже связал trust-диапазон с
/// первой единицей, повторный маппинг — нарушение «один trust-узел → одна цель». Дополнительные
/// единицы эмитятся без маппинга (сама функция та же; адресация — первая единица).
class MappingSuppressScope {
  public:
    MappingSuppressScope(SourceMapWriter& writer, bool active)
    : m_writer(writer)
    , m_active(active) {
        if (m_active) {
            m_writer.suppressMapping();
        }
    }
    ~MappingSuppressScope() {
        if (m_active) {
            m_writer.resumeMapping();
        }
    }
    MappingSuppressScope(const MappingSuppressScope&) = delete;
    MappingSuppressScope& operator=(const MappingSuppressScope&) = delete;

  private:
    SourceMapWriter& m_writer;
    bool m_active = false;
};

} // namespace

struct DeclEmitter::Signature {
    bool funcRangeValid = false;
    bool isEntry = false;
    bool emittedDefault = false;
    /// Чисто виртуальный метод (`@[virtual]` без тела) — в C++ печатается `= 0`.
    bool pureVirtual = false;
    /// Конструктор/деструктор: C++-имя = имя класса (без манглинга), без типа возврата.
    bool ctorDtor = false;
    /// Нативный экспорт с C-линковкой: к `lead` добавляется `extern "C" `.
    bool nativeExportCLinkage = false;
    /// namespace-сегменты extern (`extern("ns::fib")`): определение эмитится внутри них.
    std::vector<std::string> namespaces;
    std::string name;
    std::string retType;
    std::string templateHeader;
    std::string lead;
    std::string trail;
    std::string paramsStr;
    /// Позиция ИМЕНИ параметра ОТНОСИТЕЛЬНО начала `paramsStr` (для source-map). Абсолютное
    /// смещение выводится в `emitFunctionSignature` из фактически напечатанного префикса —
    /// формула «<prefix><name>(<params>» существует в одном месте.
    std::vector<std::pair<const ArgNode*, uint32_t>> paramNamePositions;
    /// Активные типовые параметры должны жить до конца эмиссии тела (generic-функция).
    std::unique_ptr<ActiveTemplateParamsGuard> templateGuard;
};

bool DeclEmitter::resolveParamCppType(const FuncDecl& decl, const ArgNode& param, std::size_t position, std::string& cppType) const {
    // ЕДИНЫЙ рендер C++-типа параметра для функций и лямбд. Пустая аннотация — материализуемый
    // Any (тип-имя из реестра), Void/None — "void". ReadOnly — const, type-pack — "...".
    std::string type;
    // Специализированная позиция читает представление из АКТИВНОЙ единицы (по позиции параметра);
    // иначе — базовое представление слота (владелец факта — стадия `Optimize`, R39).
    if (const std::optional<TypeId> unitRep = m_ectx.representationOfParameter(decl, position)) {
        auto repName = m_driver.m_type.emitTypeName(*unitRep);
        EXPECT(repName.has_value() && "specialized parameter representation must render a C++ name");
        type = std::move(*repName);
    } else if (auto rep = m_ectx.representationOf(&param)) {
        // Представление слота (владелец факта — стадия `Optimize`, R39): выбор C++-типа
        // параметра читается из факта; отсутствие факта → прежний путь (аннотация/Any).
        auto repName = m_driver.m_type.emitTypeName(*rep);
        EXPECT(repName.has_value() && "parameter representation must render a C++ name");
        type = std::move(*repName);
    } else if (param.m_type && param.m_type->kind() == ParserToken::Kind::TypeName) {
        const std::string_view pt = requiredText(*param.m_type);
        if (pt == type::Void || pt == type::None) {
            type = "void";
        } else {
            const std::optional<std::string> resolved = m_driver.m_type.emitTypeNameForNode(param.m_type.get());
            if (!resolved) {
                return false; // имени нет: диагностику уже выдал TypeEmitter (R9: без сентинела "")
            }
            type = *resolved;
        }
    } else if (auto anyId = m_ectx.m_services.readTypes().findType(type_generic::Any)) {
        auto anyName = m_driver.m_type.emitTypeName(*anyId);
        EXPECT(anyName.has_value() && "untyped parameter: Any type must have a C++ name");
        type = std::move(*anyName);
    } else {
        EXPECT(false && "untyped parameter: Any type must be registered");
    }
    if (param.has_attr(m_ectx.m_services.attrs(), attr::Optional) && type != "void") {
        const auto optId = m_ectx.m_services.readTypes().findType(type_category::Optional);
        EXPECT(optId.has_value() && "optional parameter: builtin Optional type must be registered");
        const std::string_view tpl = m_ectx.cppFactsView().nativeTemplateCppName(*optId);
        EXPECT(!tpl.empty() && "optional parameter: C++ template name must be seeded");
        m_driver.m_type.recordUsedType(*optId);
        type = std::string(tpl) + "<" + type + ">";
    }
    if (param.has_attr(m_ectx.m_services.attrs(), attr::ReadOnly) && type != "void") {
        type = "const " + type;
    }
    if (param.isTypePack) {
        type += "...";
    }
    cppType = std::move(type);
    return true;
}

bool DeclEmitter::resolveReturnCppType(const AstNodePtr& typeNode, std::string& cppType) const {
    // ЕДИНЫЙ рендер типа возврата для функций и лямбд: Void/None (и отсутствие аннотации на этом
    // уровне) — "void"; невыразимый тип — false (диагностика выдана).
    cppType = "void";
    if (!typeNode || typeNode->kind() != ParserToken::Kind::TypeName) {
        return true;
    }
    const std::string_view rt = requiredText(*typeNode);
    if (rt == type::Void || rt == type::None) {
        return true;
    }
    const std::optional<std::string> resolved = m_driver.m_type.emitTypeNameForNode(typeNode.get());
    if (!resolved) {
        return false; // имени нет (диагностика выдана TypeEmitter)
    }
    cppType = *resolved;
    return true;
}

bool DeclEmitter::prepareFunctionSignature(const FuncDecl& func_node, bool isMember, std::string_view memberOwner, bool suppressDefaults, Signature& sig) {
    // АЛИАС имени (`f :- g;`): C++-функция не эмитится.
    if (func_node.aliasKind() != AliasKind::None) {
        return false;
    }
    // @include/@link собираются ДО ранних выходов: нативные импорты/шаблон-типы не эмитят
    // C++-функцию, но их заголовки/линковка обязаны попасть в артефакт.
    m_driver.m_type.collectInclude(func_node);
    m_driver.m_type.collectLinkLib(func_node);
    if (func_node.isNativeImport()) {
        return false;
    }

    sig.funcRangeValid = !func_node.range().isInvalid();
    const std::string trustName = std::string(func_node.text());
    // Экспорт (`@[export("...")]`): символ публикуется под заданным C/C++-именем; trust-манглинг,
    // модульная изоляция и trust-defaults не применяются. ABI задан атрибутом: C → `extern "C"`, C++ → без него.
    const std::string_view native = m_ectx.m_services.declCppFacts().cppNameOf(func_node.declId());
    const bool nativeExport = !native.empty();
    const bool emitTrustDefaults = !nativeExport;
    sig.isEntry = func_node.hasBody() && !m_ectx.m_mode.inCppBlock && m_ectx.m_output.hiddenNamespaceDepth == 0 && trustName.ends_with("__main__");

    if (const auto guard = stackCheckGuardOf(func_node, m_ectx.m_services.attrs())) {
        m_ectx.m_declFacts.registerStackCheck(func_node, *guard);
    }

    if (nativeExport) {
        // `extern("ns::fib")`: внутри namespace-сегментов имя — последний компонент,
        // сами сегменты открываются вокруг эмиссии (generateFuncDeclToFile). Разбор
        // `ns::sub::name` — общий с типом/переменной (`splitCppName`).
        const CppQualifiedParts parts = splitCppName(native);
        sig.namespaces = parts.namespaces;
        sig.name = parts.name;
        sig.nativeExportCLinkage = cppLinkageOf(native) == CppLinkage::C;
    } else if (isMember && !memberOwner.empty() && (trustName == memberOwner || trustName == "~" + std::string(memberOwner))) {
        // Конструктор/деструктор: C++-имя = имя класса (`Rect`) либо `~класс`, без типа возврата.
        sig.ctorDtor = true;
        sig.name = (trustName.front() == '~' ? "~" : "") + std::string(utils::cppDeclName(memberOwner));
    } else {
        sig.name =
            m_ectx.cppName(trustName, sig.isEntry ? CppEntityKind::kEntry : (func_node.m_isOperator ? CppEntityKind::kOperator : CppEntityKind::kFunction));
        EXPECT((!func_node.m_isOperator || !sig.name.empty()) && "operator declaration: unknown operator symbol (semantic must validate first)");
    }
    if (!memberOwner.empty() && !sig.ctorDtor) {
        sig.name = std::string(memberOwner) + "::" + sig.name;
    }
    if (sig.isEntry) {
        m_ectx.m_declFacts.registerFunctionName(func_node, sig.name, trustName);
    } else if (nativeExport) {
        // Экспорт: C/C++-имя символа фиксировано атрибутом (модульная изоляция не применяется).
        m_ectx.m_declFacts.registerFunctionName(func_node, std::string(native), trustName);
    } else {
        m_ectx.m_declFacts.registerFunctionName(func_node, m_ectx.m_output.qualifiedCppName(sig.name), trustName);
    }

    const bool skipForwardDefaults = func_node.hasBody() && m_ectx.m_declFacts.forwardFunctionDefaults.contains(sig.name);
    const bool emitDefaults = emitTrustDefaults && !skipForwardDefaults && !suppressDefaults;

    // Типовые параметры активируются ДО рендера ret/params (`:T` -> `T`), guard живёт до конца
    // эмиссии тела (generic-функция). Шапка шаблона строится единым helper'ом (общим с
    // record-классами и обёртками нативных классов).
    if (func_node.m_templateParams.has_value()) {
        const CppTemplateParams tpl = cppTemplateParams(func_node.m_templateParams);
        if (!tpl.names.empty()) {
            // `requires(...)` генерируется ИЗ ГРАНИЦЫ параметра: C++ перепроверяет контракт trust.
            sig.templateHeader = tpl.header + templateRequiresClause(func_node.m_templateParams) + " ";
            sig.templateGuard = std::make_unique<ActiveTemplateParamsGuard>(m_ectx, tpl.names);
        }
    }

    sig.retType = "void";
    if (!resolveReturnCppType(func_node.m_type, sig.retType)) {
        return false;
    }
    if (sig.isEntry && func_node.m_type == nullptr) {
        sig.retType = "int";
    }
    initFuncQualifiers(func_node, m_ectx.m_services.attrs(), isMember, sig.lead, sig.trail);
    // Чисто виртуальный слот: `@[virtual]` без тела → C++ `= 0` (абстрактный метод базового класса).
    if (isMember && func_node.has_attr(m_ectx.m_services.attrs(), attr::Virtual) && !func_node.hasBody()) {
        sig.pureVirtual = true;
    }
    if (sig.nativeExportCLinkage) {
        // extern: C-линковка (extern "C"); имя символа фиксировано атрибутом.
        sig.lead = "extern \"C\" " + sig.lead;
    }

    std::string paramTypesOnly;
    if (func_node.m_params) {
        for (size_t i = 0; i < func_node.m_params->size(); ++i) {
            if (i > 0) {
                sig.paramsStr += ", ";
                paramTypesOnly += ", ";
            }
            const AstNodeBase* rawParam = (*func_node.m_params)[i].get();
            if (rawParam == nullptr || !rawParam->is<ArgNode>()) {
                // Контракт AST: параметр функции — ArgNode. Иное — нарушение, а не повод
                // подставить `Any` (подстановка без владельца факта запрещена, R9).
                FAULT("function '{}' parameter #{} is not an argument node (AST contract)", func_node.text(), i);
            }
            const ArgNode* paramNode = rawParam->as<ArgNode>();
            if (isVariadicParamMarker(paramNode)) {
                sig.paramsStr += "...";
                paramTypesOnly += "...";
                continue;
            }
            const size_t paramsCount = func_node.m_params->size();
            const bool postfixDummy = func_node.m_isOperator && op::isIncDecFunction(trustName) &&
                                      ((isMember && paramsCount == 1 && i == 0) || (!isMember && paramsCount == 2 && i == 1));
            if (postfixDummy) {
                sig.paramsStr += "int";
                paramTypesOnly += "int";
                continue;
            }
            std::string paramCppType;
            if (!resolveParamCppType(func_node, *paramNode, i, paramCppType)) {
                return false;
            }
            paramTypesOnly += paramCppType;
            std::string paramName = utils::cppDeclName(requiredText(*paramNode));
            if (paramName.empty()) {
                sig.paramsStr += paramCppType;
            } else {
                const uint32_t namePos = static_cast<uint32_t>(sig.paramsStr.size()) + static_cast<uint32_t>(paramCppType.length()) + 1;
                sig.paramsStr += paramCppType + " " + paramName;
                sig.paramNamePositions.emplace_back(paramNode, namePos);
            }
            if (emitDefaults && paramNode->m_value) {
                sig.paramsStr += " = ";
                sig.paramsStr += m_driver.renderExprToString(paramNode->m_value.get());
                sig.emittedDefault = true;
            }
        }
    }
    if (sig.isEntry) {
        m_ectx.m_unit.entryParams = paramTypesOnly;
        m_ectx.m_unit.sawEntry = true;
    }
    if (sig.nativeExportCLinkage) {
        // C-сцепление несовместимо с C++-именами (namespace/templates/std-типы): диагностика,
        // иначе генерируется невалидный C++.
        if (requiresCppLinkage(sig.retType) || requiresCppLinkage(sig.paramsStr)) {
            m_ectx.m_services.report(func_node.range(), trust::transpiler::DiagId::Codegen,
                                     "C-linkage export '{}' requires C-compatible types (no C++ namespaces/templates)", func_node.text());
            return false;
        }
    }
    return true;
}

void DeclEmitter::emitFunctionSignature(const FuncDecl& func_node, const Signature& sig, MapperFile output_idx) {
    // Позиции для source-map выводятся из фактически напечатанного префикса «<templateHeader><lead><ret> »:
    // offset имени = длина префикса; параметры смещены от начала `paramsStr`.
    const std::string prefix = sig.templateHeader + sig.lead + (sig.ctorDtor ? std::string() : (sig.retType + " "));
    const std::string text = prefix + sig.name + "(" + sig.paramsStr + ")" + sig.trail;
    m_ectx.appendTo(output_idx, text);
    const uint32_t namePrefix = static_cast<uint32_t>(prefix.size());
    if (!func_node.hasBody() && sig.emittedDefault) {
        m_ectx.m_declFacts.forwardFunctionDefaults.insert(sig.name);
    }
    if (sig.funcRangeValid && !sig.name.empty()) {
        const MapperLocation trustFnBegin = m_ectx.m_services.source().makeLoc(func_node.range().begin.fileIdx(), func_node.range().begin.offset());
        const MapperLocation trustFnEnd =
            m_ectx.m_services.source().makeLoc(trustFnBegin.fileIdx(), trustFnBegin.offset() + static_cast<uint32_t>(func_node.text().size()));
        const MapperRange trustFnNameRange(trustFnBegin, trustFnEnd);
        mapDeclaredName(output_idx, trustFnNameRange, namePrefix, func_node.text(), sig.name);
    }
    // paramsStr начинается после «<prefix><name>(».
    const uint32_t paramsBegin = namePrefix + static_cast<uint32_t>(sig.name.size()) + 1;
    for (const auto& [paramNode, relNamePos] : sig.paramNamePositions) {
        const std::string rawParam = std::string(requiredText(*paramNode));
        if (rawParam.empty()) {
            continue;
        }
        mapDeclaredName(output_idx, paramNode->range(), paramsBegin + relNamePos, rawParam, utils::cppDeclName(rawParam));
    }
    if (sig.funcRangeValid && !m_ectx.m_services.source().mappingSuppressed()) {
        m_ectx.m_services.source().mapStop(func_node.range());
    }
}

void DeclEmitter::emitFunctionBody(const FuncDecl& func_node, const Signature& sig, MapperFile output_idx) {
    auto* fb = func_node.body();
    if (!fb || m_ectx.m_mode.forwardDeclOnly) {
        m_ectx.appendTo(output_idx, sig.pureVirtual ? " = 0;" : ";");
        return;
    }
    const MapperRange blockRange = func_node.blockRange();
    std::string beforeClose;
    if (sig.isEntry && !bodyEndsWithReturn(*fb)) {
        beforeClose = "return 0;";
    }
    std::string afterOpen;
    if (sig.isEntry && analysis::stackCheckActive(m_ectx.m_behavioral)) {
        std::string init;
        const auto funcs = m_ectx.m_behavioral.stackCheckFunctions;
        if (!funcs.empty()) {
            const auto addrs = m_ectx.resolveStackCheckAddresses(funcs);
            if (!addrs.empty()) {
                std::string list;
                for (size_t i = 0; i < addrs.size(); ++i) {
                    if (i) {
                        list += ", ";
                    }
                    list += addrs[i];
                }
                init += "trust::stack_check::set_limit({" + list + "});\n";
            }
        }
        if (auto reserve = m_ectx.m_behavioral.stackCheckReserve) {
            init += "trust::stack_check::set_reserve(" + std::to_string(*reserve) + ");\n";
        }
        if (!init.empty()) {
            m_driver.m_type.recordRequiredInclude("@trust/stack_check.hpp");
            afterOpen = init;
        }
    }
    std::vector<AstNodePtr> preTrust;
    std::vector<AstNodePtr> postTrust;
    for (const auto& t : func_node.m_trust) {
        if (!t) {
            continue;
        }
        if (t->is<TrustContract>() && t->as<TrustContract>()->kind == PropertyKind::Post) {
            postTrust.push_back(t);
        } else {
            preTrust.push_back(t);
        }
    }
    const bool isVoidFunc = (sig.retType == "void");
    m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel()});
    m_driver.m_stmt.emitBlockBodyToFile(*fb, blockRange, output_idx, /*mapBlock=*/true, beforeClose, afterOpen, preTrust.empty() ? nullptr : &preTrust,
                                        (isVoidFunc && !postTrust.empty()) ? &postTrust : nullptr);
    m_ectx.m_output.scopeStack.pop_back();
}

void DeclEmitter::generateFuncDeclToFile(const FuncDecl& func_node, MapperFile output_idx, bool isMember, std::string_view memberOwner, bool suppressDefaults) {
    // Специализация горячего пути: один HIR-узел эмитится как НЕСКОЛЬКО C++-функций (перегрузки по
    // конкретным представлениям многовариантных параметров). HIR не клонируется (R16).
    const std::vector<representation::SpecializationUnit>* units = m_ectx.specializationsOf(&func_node);
    if (units == nullptr || units->empty()) {
        emitFuncDeclUnit(func_node, output_idx, isMember, memberOwner, suppressDefaults);
        return;
    }
    for (std::size_t i = 0; i < units->size(); ++i) {
        if (i > 0) {
            m_ectx.appendTo(output_idx, "\n");
        }
        ActiveSpecializationGuard guard(m_ectx, func_node, &(*units)[i]);
        MappingSuppressScope suppress(m_ectx.m_services.source(), i > 0);
        emitFuncDeclUnit(func_node, output_idx, isMember, memberOwner, suppressDefaults);
    }
}

void DeclEmitter::emitFuncDeclUnit(const FuncDecl& func_node, MapperFile output_idx, bool isMember, std::string_view memberOwner, bool suppressDefaults) {
    Signature sig;
    if (!prepareFunctionSignature(func_node, isMember, memberOwner, suppressDefaults, sig)) {
        return;
    }
    // Заголовок модуля эмитит ту же сигнатуру с подавленным маппингом (позиции принадлежат `.cppt`).
    // extern: определение живёт ВНУТРИ заданных namespace-сегментов; открываем их до mapStart,
    // чтобы маппинг тела/сигнатуры не смещался.
    for (const std::string& ns : sig.namespaces) {
        m_ectx.appendTo(output_idx, cppNamespaceOpen(ns, /*inlineForm=*/true));
    }
    if (sig.funcRangeValid && !m_ectx.m_services.source().mappingSuppressed()) {
        // Диапазон объявления записывается заголовком: в `.cppt` он принадлежит интерфейсу.
        const bool recordRange = m_ectx.m_mode.forwardDeclOnly || m_ectx.m_output.selfHeaderInclude.empty();
        m_ectx.m_services.source().mapStart(func_node.range(), output_idx, recordRange);
    }
    // Выражение приёмника `$0` доступно ТОЛЬКО в теле метода-члена (`(*this)`).
    const std::string savedSelfExpr = m_ectx.m_output.selfExpr;
    m_ectx.m_output.selfExpr = isMember ? "(*this)" : std::string();
    emitFunctionSignature(func_node, sig, output_idx);
    emitFunctionBody(func_node, sig, output_idx);
    m_ectx.m_output.selfExpr = savedSelfExpr;
    for (std::size_t i = 0; i < sig.namespaces.size(); ++i) {
        m_ectx.appendTo(output_idx, cppNamespaceClose(/*inlineForm=*/true));
    }
}

// Лямбда-выражение как ЗНАЧЕНИЕ: `[captures](params)[ -> Ret] { body }`.
// Захваты - только имена по значению (C++-захват копией `[c_x, c_y]`); параметры/тело - как у функции.
// Специализированный путь: НЕ generateFuncDeclToFile (тот эмитит top-level определение и ломает выражение).
void DeclEmitter::emitLambdaExpr(const FuncDecl& func_node) {
    // Список захватов (по значению): trust-имя -> C++-идентификатор (c_x).
    m_ectx.append("[");
    bool firstCap = true;
    if (func_node.m_captures) {
        for (const auto& cap : *func_node.m_captures) {
            if (!cap || cap->kind() != ParserToken::Kind::ArgNode) {
                continue;
            }
            if (!firstCap) {
                m_ectx.append(", ");
            }
            firstCap = false;
            m_ectx.append(utils::cppDeclName(requiredText(*cap)));
        }
    }
    m_ectx.append("](");
    // Параметры.
    if (func_node.m_params) {
        for (size_t i = 0; i < func_node.m_params->size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            const AstNodeBase* rawParam = (*func_node.m_params)[i].get();
            const ArgNode* p = (rawParam != nullptr && rawParam->is<ArgNode>()) ? rawParam->as<ArgNode>() : nullptr;
            if (p == nullptr) {
                // Не-аргумент в списке параметров лямбды — нарушение контракта AST: диагностика
                // (R9 — без молчаливой подстановки), параметр эмитится как Any (тип неизвестен).
                m_ectx.m_services.report(func_node.range(), trust::transpiler::DiagId::Codegen, "lambda parameter is not a valid argument node");
                m_ectx.append(m_driver.m_type.anyTypeName());
                continue;
            }
            if (isVariadicParamMarker(p)) {
                // Единый с функциями признак вариадик-маркера (не сравнение текста, R9).
                m_ectx.append("...");
                continue;
            }
            // Тип параметра — ЕДИНЫЙ рендер с функциями (аннотация/Void/Any/const/pack). Невыразимый
            // тип: диагностика уже выдана TypeEmitter, параметр эмитится как Any (значение всё равно
            // не скомпилируется без типа, но без молчаливой подмены — диагностика есть).
            std::string ptype;
            if (!resolveParamCppType(func_node, *p, i, ptype)) {
                ptype = m_driver.m_type.anyTypeName();
            }
            m_ectx.append(ptype);
            m_ectx.append(" ");
            m_ectx.append(utils::cppDeclName(requiredText(*p)));
            if (p->m_value) {
                m_ectx.append(" = ");
                // ТОТ ЖЕ путь, что default-аргумент функции (`renderExprToString`): подавленный
                // mapping и ВЫКЛЮЧЕННЫЕ overflow-проверки (default — не тело функции; lambda-обёртка
                // с захватом в значении по умолчанию недопустима).
                m_ectx.append(m_driver.renderExprToString(p->m_value.get()));
            }
        }
    }
    m_ectx.append(")");
    // Тип возврата — ЕДИНЫЙ рендер с функциями (Void/None → `void`).
    if (func_node.m_type) {
        std::string ret;
        if (!resolveReturnCppType(func_node.m_type, ret)) {
            // Диагностика уже выдана. Лямбда без типа возврата — молчаливая подмена контракта,
            // поэтому остаток сигнатуры/тела не эмитим (при диагностике артефакт не сохраняется).
            return;
        }
        m_ectx.append(" -> ");
        m_ectx.append(ret);
    }
    // Тело.
    auto* fbBody = func_node.body();
    if (fbBody && !m_ectx.m_mode.forwardDeclOnly) {
        m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel()});
        m_driver.m_stmt.emitBlockBodyToFile(*fbBody, func_node.blockRange(), m_ectx.m_output.out, /*mapBlock=*/true, {}, {}, nullptr, nullptr);
        m_ectx.m_output.scopeStack.pop_back();
    } else {
        m_ectx.append(" {}");
    }
}

} // namespace trust

namespace trust {

namespace {

/// Ветка границы в терминах, нужных C++-constraint: вид предиката + головной тип + исключения.
struct ConstraintBranch {
    bool structural{false};
    TypeId head{INVALID_TYPE_ID};
    std::vector<TypeId> excluded;
};

/// Номинальный/структурный член annotation-набора: связка в `text()` члена, тип — в `m_type`.
bool appendAstBoundMember(const ArgNode& member, std::vector<ConstraintBranch>& branches) {
    const std::string_view sign = member.text();
    if (sign == "-") {
        if (branches.empty() || !member.m_type || !member.m_type->is<IdentType>()) {
            return false;
        }
        branches.back().excluded.push_back(static_cast<const IdentType&>(*member.m_type).resolvedTypeId);
        return true;
    }
    if (member.m_type && member.m_type->kind() == ParserToken::Kind::DictLiteral) {
        // Литеральный образец-граница: TypeId требования решён семантикой на узле образца.
        const auto& requirement = static_cast<const DictLiteralNode&>(*member.m_type);
        if (requirement.requirementType == INVALID_TYPE_ID) {
            return false;
        }
        branches.push_back(ConstraintBranch{true, requirement.requirementType, {}});
        return true;
    }
    if (!member.m_type || !member.m_type->is<IdentType>()) {
        return false;
    }
    const TypeId head = static_cast<const IdentType&>(*member.m_type).resolvedTypeId;
    if (head == INVALID_TYPE_ID) {
        return false;
    }
    // Структурная (интерфейсная/полевая) ветка: `~~`, `<~`, `<~~`; номинальная — `:`/`~`.
    const bool structural = (sign == "~~" || sign == "<~" || sign == "<~~");
    branches.push_back(ConstraintBranch{structural, head, {}});
    return true;
}

/// Ветки границы из узла-аннотации: именованный набор-тип (реестр) либо inline-набор (AST).
/// false — форма не разобрана (constraint не выразим).
bool collectBoundBranches(const TypeReadModel& reg, const AstNodeBase& annotation, std::vector<ConstraintBranch>& branches) {
    if (annotation.kind() == ParserToken::Kind::TypeName) {
        const TypeId resolved = reg.store().desugaredTypeId(static_cast<const IdentType&>(annotation).resolvedTypeId);
        if (resolved == INVALID_TYPE_ID) {
            return false;
        }
        if (const auto* set = reg.store().getTypeDataAs<TypeSetTypeData>(resolved)) {
            for (const TypeSetBranchData& b : set->branches) {
                branches.push_back(ConstraintBranch{isStructuralRelation(b.relation), b.root, b.excluded});
            }
            return true;
        }
        branches.push_back(ConstraintBranch{false, resolved, {}});
        return true;
    }
    if (annotation.kind() != ParserToken::Kind::TypeSet) {
        return false;
    }
    for (const auto& child : static_cast<const Sequence&>(annotation).m_body) {
        if (!child || !child->is<ArgNode>() || !appendAstBoundMember(*child->as<ArgNode>(), branches)) {
            return false;
        }
    }
    return !branches.empty();
}

} // namespace

std::string DeclEmitter::structuralRequirementExpression(const TypeReadModel& reg, TypeId pattern, std::string_view candidateType) {
    const TypeId pat = reg.store().desugaredTypeId(pattern);
    if (pat == INVALID_TYPE_ID) {
        return {};
    }
    // Проверяется КАНДИДАТ (типовой параметр): `requires(T p) { { p.x } -> ... }`. Образец задаёт
    // только СОСТАВ требований (имена/типы его публичных членов), не тип witness-значения.
    const std::string paramName = "p";
    std::string params = std::string(candidateType) + " " + paramName;
    std::string requirements;
    // Требование-ПОЛЕ: с типом (`-> convertible_to<T>`) либо только наличие (`{ p.n }`).
    const auto appendField = [&](const std::string& fname, QualType ftype) -> bool {
        if (!ftype.isValid()) {
            requirements += "{ " + paramName + "." + utils::cppDeclName(fname) + " }; ";
            return true;
        }
        const std::optional<std::string> fieldCpp = m_driver.m_type.emitTypeName(ftype);
        if (!fieldCpp.has_value()) {
            return false;
        }
        requirements += "{ " + paramName + "." + utils::cppDeclName(fname) + " } -> std::convertible_to<" + *fieldCpp + ">; ";
        return true;
    };
    if (const auto* requirement = reg.store().getTypeDataAs<RequirementTypeData>(pat)) {
        // Литеральный образец-ТРЕБОВАНИЕ (`<T ~~ ( n: Int32, )>`): только ПОЛЯ (методы — образцом-классом).
        for (const MemberRequirementTag& member : requirement->shape.members) {
            if (member.kind == MemberRequirementKind::kField && !appendField(member.name, QualType::fromTypeId(member.type))) {
                return {};
            }
        }
        if (requirements.empty()) {
            return {};
        }
        return "requires(" + params + ") { " + requirements + "}";
    }
    std::size_t argIndex = 0;
    if (const auto* fields = reg.store().fieldsOf(pat)) {
        for (const TupleElementData& field : *fields) {
            if (field.access == Visibility::Public && !appendField(field.name, field.type)) {
                return {};
            }
        }
    }
    for (const MethodKey& key : reg.methods().methodKeysOf(pat)) {
        // Операторы в constraint не переносим: их C++-имя строится целевым контрактом, а не именем
        // члена; отсутствие такого требования делает проверку слабее, но не даёт ложных отказов.
        if (key.name.size() > 4 && key.name.starts_with("__") && key.name.ends_with("__")) {
            continue;
        }
        const std::optional<MethodRef> patternMethod = reg.methods().findMethodInfo(pat, key);
        if (!patternMethod.has_value()) {
            continue;
        }
        for (const CallableSignature& entry : patternMethod->entries) {
            if (entry.access != Visibility::Public) {
                continue;
            }
            const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(reg.store().desugaredTypeId(entry.signature));
            if (fd == nullptr) {
                return {};
            }
            std::string args;
            for (const TypeId paramType : fd->paramTypes) {
                const std::optional<std::string> paramCpp = m_driver.m_type.emitTypeName(paramType);
                if (!paramCpp.has_value()) {
                    return {};
                }
                const std::string argName = "a" + std::to_string(argIndex++);
                params += ", " + *paramCpp + " " + argName;
                if (!args.empty()) {
                    args += ", ";
                }
                args += argName;
            }
            const std::string call = std::string(paramName) + "." + utils::cppDeclName(key.name) + "(" + args + ")";
            if (fd->returnType == INVALID_TYPE_ID) {
                requirements += "{ " + call + " }; "; // void: достаточно наличия члена
            } else {
                const std::optional<std::string> retCpp = m_driver.m_type.emitTypeName(fd->returnType);
                if (!retCpp.has_value()) {
                    return {};
                }
                requirements += "{ " + call + " } -> std::convertible_to<" + *retCpp + ">; ";
            }
        }
    }
    if (requirements.empty()) {
        return {}; // образец без публичных членов: проверять нечего
    }
    return "requires(" + params + ") { " + requirements + "}";
}

std::string DeclEmitter::templateRequiresClause(const std::optional<std::vector<AstNodePtr>>& binders) {
    if (!binders.has_value()) {
        return {};
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    std::vector<std::string> perParam;
    for (const auto& node : *binders) {
        if (!node || !node->is<ArgNode>()) {
            continue;
        }
        const auto& binder = *node->as<ArgNode>();
        if (binder.isTypePack || !binder.m_type) {
            continue; // пак/без границы — ограничения нет
        }
        std::vector<ConstraintBranch> branches;
        if (!collectBoundBranches(reg, *binder.m_type, branches)) {
            continue;
        }
        const std::string paramName{binder.text()};
        std::string expr;
        bool supported = true;
        for (const ConstraintBranch& branch : branches) {
            std::string branchExpr;
            if (branch.structural) {
                branchExpr = structuralRequirementExpression(reg, branch.head, paramName);
            } else {
                const TypeId headCanonical = reg.store().desugaredTypeId(branch.head);
                const bool headIsClass =
                    headCanonical != INVALID_TYPE_ID && (reg.store().isRecordType(headCanonical) || reg.store().isNativeClassType(headCanonical));
                if (headIsClass) {
                    const std::optional<std::string> headCpp = m_driver.m_type.emitTypeName(headCanonical);
                    if (headCpp.has_value()) {
                        branchExpr = "std::derived_from<" + paramName + ", " + *headCpp + ">";
                    }
                    // Исключения класса сужают ветку подтипом (`!derived_from`).
                    for (const TypeId excluded : branch.excluded) {
                        const TypeId exCanonical = reg.store().desugaredTypeId(excluded);
                        const bool exIsClass =
                            exCanonical != INVALID_TYPE_ID && (reg.store().isRecordType(exCanonical) || reg.store().isNativeClassType(exCanonical));
                        const std::optional<std::string> exCpp = exIsClass ? m_driver.m_type.emitTypeName(exCanonical) : std::nullopt;
                        if (!exCpp.has_value()) {
                            branchExpr.clear();
                            break;
                        }
                        branchExpr += " && !std::derived_from<" + paramName + ", " + *exCpp + ">";
                    }
                } else {
                    // Примитивы/групповые корни: точное множество подтипов ПОЛУЗАМКНУТО, но его
                    // перечисление по реестру дало бы НЕ-ПОЛНЫЙ набор (типы без доступной C++-
                    // реализации) → constraint стал бы УЖЕ контракта (ложные отказы). Поэтому
                    // проецируем группу (`typeGroupOf` — владелец группировки) в ШИРОКИЙ C++-концепт:
                    // ограничение слабее trust, но никогда не отвергает принятый тип.
                    const Group headGroup = typeGroupOf(headCanonical);
                    switch (headGroup) {
                    case Group::kIntegers:
                    case Group::kUnsigned:
                        branchExpr = "std::integral<" + paramName + ">";
                        break;
                    case Group::kNumbers:
                        branchExpr = "std::floating_point<" + paramName + ">";
                        break;
                    case Group::kLogical:
                    case Group::kStrChar:
                    case Group::kStrWide: {
                        const std::optional<std::string> headCpp = m_driver.m_type.emitTypeName(headCanonical);
                        if (headCpp.has_value()) {
                            branchExpr = "std::same_as<" + paramName + ", " + *headCpp + ">";
                        }
                        break;
                    }
                    default:
                        break; // нет широкого C++-концепта — ветка невыразима
                    }
                    // Исключения в этой ветке НЕ вычитаем: точное вычитание сузило бы constraint
                    // (ложные отказы). Широкий концепт + пропуск исключений = безопасно (слабее).
                }
            }
            if (branchExpr.empty()) {
                supported = false; // ветка невыразима — весь параметр без constraint
                break;
            }
            if (!expr.empty()) {
                expr += " || ";
            }
            expr += "(" + branchExpr + ")";
        }
        if (supported && !expr.empty()) {
            perParam.push_back(expr);
        }
    }
    if (perParam.empty()) {
        return {};
    }
    std::string clause = " requires (";
    for (std::size_t i = 0; i < perParam.size(); ++i) {
        if (i > 0) {
            clause += " && ";
        }
        clause += perParam[i];
    }
    clause += ")";
    m_ectx.m_accumulators.requiredIncludes.insert("#include <concepts>");
    return clause;
}

} // namespace trust
