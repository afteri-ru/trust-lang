#include "transpiler/emit/decl_emit.hpp"
#include "location/module_name.hpp"
#include "transpiler/emit/decl_emit_common.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "ast/owned_walk.hpp"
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
#include "ast/value_slots.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
namespace trust {

namespace {

/// Квалификаторы функции из атрибутов: лидирующие (__attribute__((const/pure)), consteval)
/// и завершающий (noexcept). Для МЕТОДА класса добавляются `virtual` (лидирующий) и
/// `override` (завершающий) по атрибутам `@[virtual@]`/`@[override@]`. В OUT-OF-LINE определении
/// метода (`qualMember`, `Owner::f()`) `virtual`/`override` НЕ печатаются — они допустимы ТОЛЬКО
/// внутри тела класса (иначе «only specified inside the class definition»).
void initFuncQualifiers(CppEmitContext& ectx, const FuncDecl& func, const AttrPool& attrs, bool isMember, bool qualMember, std::string& lead,
                        std::string& trail) {
    if (isMember && !qualMember && func.has_attr(attrs, attr::Virtual)) {
        lead = "virtual " + lead; // лидирующий: перед типом возврата
    }
    if (func.has_attr(attrs, attr::Inline)) {
        lead = "inline " + lead; // C++-ключевое слово-спецификатор (не атрибут)
    }
    // `const` сильнее `pure`: печатается ТОЛЬКО сильнейший — два GNU-атрибута на одной
    // декларации конфликтуют (g++/clang -Werror: pure ignored/conflicts with const).
    if (func.has_attr(attrs, attr::FuncConst)) {
        lead += "__attribute__((const)) ";
    } else if (func.has_attr(attrs, attr::FuncPure)) {
        lead += "__attribute__((pure)) ";
    }
    if (func.has_attr(attrs, attr::Comptime)) {
        // `@[comptime@]` → `consteval` (C++20); гейт целевого стандарта (fail-closed).
        lead += "consteval ";
    }
    // `^`/`@[const@]` на МЕТОДЕ — C++-квалификатор `const` (константный метод): завершающий,
    // до `noexcept`/`override` (`T f() const noexcept override`).
    if (isMember && func.has_attr(attrs, attr::Const)) {
        trail += " const";
    }
    if (func.has_attr(attrs, attr::NoExcept)) {
        trail += " noexcept";
    }
    if (isMember && !qualMember && func.has_attr(attrs, attr::Override)) {
        trail += " override"; // завершающий: после списка параметров
    }
    if (isMember && !qualMember && func.has_attr(attrs, attr::Final)) {
        trail += " final"; // завершающий: после override/const/noexcept
    }
    // ISO/GNU-атрибуты объявления функции: [[nodiscard]]/[[deprecated]]/[[maybe_unused]]/[[noreturn]]
    // и [[gnu::always_inline/noinline/flatten/used/unused/visibility/section/hot/cold]].
    // Лидируют (перед virtual/constexpr/return type) — валидная позиция C++-атрибутов.
    lead = cppFuncAttrPrefix(attrs, func) + lead;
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
    /// Аксессор default-аргумента: определение в области объявления (inline/static), вызов у клиента —
    /// `scope::name()`. ЕДИНЫЙ кодек имени — `defaultAccessorName`.
    struct DefaultAccessor {
        const Parameter* param = nullptr;
        std::string name;
        std::string returnType;                 ///< C++-тип параметра (явный: `auto` до определения члена недопустим)
        std::vector<const Parameter*> deps;     ///< предыдущие параметры, используемые default-выражением
        std::vector<std::size_t> depRawIndices; ///< их позиции в `FuncDecl::m_params` (для резолва C++-типа)
    };
    bool funcRangeValid = false;
    bool isEntry = false;
    bool emittedDefault = false;
    /// Чисто виртуальный метод (`@[virtual@]` без тела) — в C++ печатается `= 0`.
    bool pureVirtual = false;
    /// Конструктор/деструктор: C++-имя = имя класса (без манглинга), без типа возврата.
    bool ctorDtor = false;
    /// Нативный экспорт с C-линковкой: к `lead` добавляется `extern "C" `.
    bool nativeExportCLinkage = false;
    /// Model B(b): C-ABI-имя символа экспорта (`@[export("NAME")@]` без `::`). C++-имя (source)
    /// сохраняется; символ `NAME` публикуется `asm`-меткой на объявлении/определении (без обёртки).
    std::string cExportAsm;
    /// namespace-сегменты extern (`extern("ns::fib")`): определение эмитится внутри них.
    std::vector<std::string> namespaces;
    std::string name;
    std::string retType;
    std::string templateHeader;
    /// Список типовых аргументов объявления `<T, U...>`: нужен default-аксессору шаблонной функции
    /// (у него нет аргументов для вывода, поэтому в C++-default печатаются параметры объявления).
    std::string templateArgList;
    std::string lead;
    std::string trail;
    std::string paramsStr;
    /// Позиция ИМЕНИ параметра ОТНОСИТЕЛЬНО начала `paramsStr` (для source-map). Абсолютное
    /// смещение выводится в `emitFunctionSignature` из фактически напечатанного префикса —
    /// формула «<prefix><name>(<params>» существует в одном месте.
    std::vector<std::pair<const Parameter*, uint32_t>> paramNamePositions;
    std::vector<DefaultAccessor> defaultAccessors;
    /// Активные типовые параметры должны жить до конца эмиссии тела (generic-функция).
    std::unique_ptr<ActiveTemplateParamsGuard> templateGuard;
};

bool DeclEmitter::resolveParamCppType(const FuncDecl& decl, const Parameter& param, std::size_t position, std::string& cppType) const {
    // ЕДИНЫЙ рендер C++-типа параметра для функций и лямбд. Пустая аннотация — материализуемый
    // Any (тип-имя из реестра), Void/None — "void". Const — const, type-pack — "...".
    std::string type;
    // Специализированная позиция читает представление из АКТИВНОЙ единицы (по позиции параметра);
    // иначе — базовое представление слота (владелец факта — стадия `Optimize`, [backend.no-reanalysis]).
    if (const std::optional<TypeId> unitRep = m_ectx.representationOfParameter(decl, position)) {
        auto repName = m_driver.m_names.emitTypeName(*unitRep);
        EXPECT(repName.has_value() && "specialized parameter representation must render a C++ name");
        type = std::move(*repName);
    } else if (auto rep = m_ectx.representationOf(&param)) {
        // Представление слота (владелец факта — стадия `Optimize`, [backend.no-reanalysis]): выбор C++-типа
        // параметра читается из факта; без факта — аннотация параметра/Any.
        auto repName = m_driver.m_names.emitTypeName(*rep);
        EXPECT(repName.has_value() && "parameter representation must render a C++ name");
        type = std::move(*repName);
    } else if (param.m_type && param.m_type->kind() == ParserToken::Kind::TypeName) {
        const std::string_view pt = requiredText(*param.m_type);
        // `Void`/`None` БЕЗ вида ссылки — просто `void`. С `@[reftype(...)@]` (напр. `@[reftype("ptr")@] Void`)
        // вид ссылки обязан сохраниться (`void*`, TL-0105) — идём общей веткой резолва имени типа.
        const bool refAnnotated = refKindOfTypeSpec(param.m_type.get(), m_ectx.m_services.attrs()).has_value();
        if ((pt == type::Void || pt == type::None) && !refAnnotated) {
            type = "void";
        } else {
            const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(param.m_type.get());
            if (!resolved) {
                return false; // имени нет: диагностику уже выдал TypeNameResolver ([diag.fail-closed]: без сентинела "")
            }
            type = *resolved;
        }
    } else if (auto anyId = m_ectx.m_services.readTypes().findType(type_generic::Any)) {
        auto anyName = m_driver.m_names.emitTypeName(*anyId);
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
        m_driver.m_includes.recordUsedType(*optId);
        type = std::string(tpl) + "<" + type + ">";
    }
    if (param.has_attr(m_ectx.m_services.attrs(), attr::Const) && type != "void") {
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
    // `Void`/`None` без вида ссылки → `void`; с `@[reftype("ptr")@]` — `void*` (общая ветка резолва).
    if ((rt == type::Void || rt == type::None) && !refKindOfTypeSpec(typeNode.get(), m_ectx.m_services.attrs()).has_value()) {
        return true;
    }
    const std::optional<std::string> resolved = m_driver.m_names.emitTypeNameForNode(typeNode.get());
    if (!resolved) {
        return false; // имени нет (диагностика выдана TypeNameResolver)
    }
    cppType = *resolved;
    return true;
}

bool DeclEmitter::prepareFunctionSignature(const FuncDecl& func_node, bool isMember, std::string_view memberOwner, bool suppressDefaults, Signature& sig,
                                           bool qualifyMember) {
    // АЛИАС имени (`f :- g;`): C++-функция не эмитится.
    if (func_node.aliasKind() != AliasKind::None) {
        return false;
    }
    // @include/@link собираются ДО ранних выходов: нативные импорты/шаблон-типы не эмитят
    // C++-функцию, но их заголовки/линковка обязаны попасть в артефакт.
    m_driver.m_includes.collectInclude(func_node);
    m_driver.m_includes.collectLinkLib(func_node);
    sig.funcRangeValid = !func_node.range().isInvalid();
    if (func_node.isNativeImport()) {
        // Native import не эмитит C++-функцию/параметры: обычный ранний выход. Исключение —
        // объявление с default-аргументами: нужны только его default-аксессоры.
        bool anyDefaultParam = false;
        if (func_node.m_params) {
            for (const auto& raw : *func_node.m_params) {
                if (raw && raw->is<Parameter>() && raw->as<Parameter>()->m_value != nullptr) {
                    anyDefaultParam = true;
                    break;
                }
            }
        }
        if (!anyDefaultParam) {
            return false;
        }
    }
    const std::string trustName = std::string(func_node.text());
    // Экспорт (`@[export("...")@]`): символ публикуется под заданным C/C++-именем; trust-манглинг,
    // модульная изоляция и trust-defaults не применяются. ABI задан атрибутом: C → `extern "C"`, C++ → без него.
    const std::string_view native = m_ectx.m_services.declCppFacts().cppNameOf(func_node.declId());
    const bool nativeExport = !native.empty();
    // Model B(b): C-ABI-имя символа экспорта — ОТДЕЛЬНЫЙ факт (реальное C++-имя сохраняется).
    const std::string_view cExportAlias = m_ectx.m_services.declCppFacts().cppAliasNameOf(func_node.declId());
    const bool emitTrustDefaults = !nativeExport || func_node.isNativeImport();
    sig.isEntry = func_node.hasBody() && !m_ectx.m_mode.inCppBlock && trustName.ends_with(moduleEntrySuffix());

    if (const auto guard = stackCheckGuardOf(func_node, m_ectx.m_services.attrs())) {
        m_ectx.m_declFacts.registerStackCheck(func_node, *guard);
    }

    // Короткое имя класса-владельца: `owner` может быть квалифицирован (`N::C`, `Outer::Inner`)
    // или нести аргументы шаблона-специализации (`Box<int32_t>`).
    std::string memberShort;
    if (!memberOwner.empty()) {
        memberShort = std::string(memberOwner);
        if (const std::size_t sep = memberShort.rfind("::"); sep != std::string::npos) {
            memberShort.erase(0, sep + 2);
        }
        if (const std::size_t lt = memberShort.find('<'); lt != std::string::npos) {
            memberShort.erase(lt);
        }
    }

    if (!cExportAlias.empty()) {
        // Model B(b): C-ABI-экспорт (`@[export("NAME")@]` без `::`) СОХРАНЯЕТ trust-производное
        // C++-имя (source) — модульный интерфейс/заголовок остаются согласованными, внутренняя
        // линковка использует реальное имя. C-символ `NAME` публикуется `asm`-меткой (без обёртки).
        sig.name = func_node.m_isOperator ? m_ectx.operatorImplName(trustName)
                                          : m_ectx.cppName(trustName, sig.isEntry ? CppEntityKind::kEntry : CppEntityKind::kFunction);
        sig.cExportAsm = std::string(cExportAlias);
    } else if (nativeExport) {
        // `@[export("a::b::c")@]` задаёт ПОЛНОЕ C++-имя символа ([antipatterns.forbidden]). Сегменты, уже открытые
        // объемлющей namespace-областью (`ns:: { ... }`), повторно НЕ открываются — иначе имя
        // вкладывалось бы само в себя (`namespace Sass { namespace Sass { … } }`).
        const CppQualifiedParts parts = splitCppName(native);
        const std::vector<std::string> open = openNamespaceSegments(m_ectx.m_output.namespaceStack);
        const std::optional<std::vector<std::string>> remaining = namespacesToOpenForFullName(parts.namespaces, open);
        if (!remaining.has_value()) {
            FAULT("export name '{}' is not reachable from the enclosing namespace '{}'", native, namespacePathString(open));
            return false;
        }
        sig.namespaces = *remaining;
        sig.name = parts.name;
        sig.nativeExportCLinkage = cppLinkageOf(native) == CppLinkage::C;
    } else if (isMember && !memberShort.empty() && (trustName == memberShort || trustName == "~" + memberShort)) {
        // Конструктор/деструктор: C++-имя = имя класса (`Rect`) либо `~класс`, без типа возврата.
        sig.ctorDtor = true;
        sig.name = (trustName.front() == '~' ? "~" : "") + std::string(utils::cppDeclName(memberShort));
    } else {
        // Оператор: ТЕЛО живёт в именованной реализации под своим dunder-именем ([fact.owner]). C++-оператор
        // (если существует) эмитится отдельным делегатором, который её вызывает (emitOperatorDelegator).
        if (func_node.m_isOperator) {
            sig.name = m_ectx.operatorImplName(trustName);
        } else {
            sig.name = m_ectx.cppName(trustName, sig.isEntry ? CppEntityKind::kEntry : CppEntityKind::kFunction);
        }
        EXPECT((!func_node.m_isOperator || !sig.name.empty()) && "operator declaration: unknown operator symbol (semantic must validate first)");
    }
    // ВНУТРЕННИЙ (не экспортируемый) символ модульного уровня: модуль-уникальный суффикс C++-имени
    // вместо anonymous namespace — изоляция одноимённых file-private символов модулей при агрегации
    // их вывода в один TU. Ссылки (visit_Ident) применяют тот же суффикс (единая формула).
    if (!func_node.m_isOperator && !isMember) {
        if (func_node.isFilePrivate()) {
            sig.name += m_ectx.internalNameSuffix(m_ectx.m_output.currentModule);
        } else if (func_node.visibility == AstNodeBase::Visibility::Protected) {
            sig.name += m_ectx.internalProtectedNameSuffix(m_ectx.m_output.currentModule);
        }
    }
    // Свободная реализация оператора изолируется `namespace trust`: dunder-имя (`_eq_`) не
    // зарезервировано вне глобальной области. Делегатор `operator…` остаётся в области типа
    // (ADL); member-форма живёт в области класса (класс уже даёт изоляцию).
    if (func_node.m_isOperator && !isMember && !nativeExport) {
        sig.namespaces = {"trust"};
    }
    if (!memberOwner.empty() && (!sig.ctorDtor || qualifyMember)) {
        sig.name = std::string(memberOwner) + "::" + sig.name;
    }
    if (sig.isEntry) {
        m_ectx.m_declFacts.registerFunctionName(func_node, sig.name, trustName);
    } else if (nativeExport) {
        // C++-linkage экспорт: C++-имя символа фиксировано атрибутом (модульная изоляция не применяется).
        m_ectx.m_declFacts.registerFunctionName(func_node, std::string(native), trustName);
    } else if (func_node.m_isOperator && !isMember && !nativeExport) {
        // Свободная реализация оператора — в `namespace trust` (см. prepareFunctionSignature).
        m_ectx.m_declFacts.registerFunctionName(func_node, "trust::" + std::string(sig.name), trustName);
    } else {
        std::string defaultScope;
        if (!isMember && !func_node.isNativeImport()) {
            // Аксессор default-аргумента свободной функции эмитится в текущей namespace-области
            // вывода + namespace-сегментах самого имени (единый владелец имени — здесь).
            const CppQualifiedParts parts = splitCppName(sig.name);
            std::string scope;
            for (const std::string& ns : m_ectx.m_output.namespaceStack) {
                if (!scope.empty()) {
                    scope += "::";
                }
                scope += ns;
            }
            for (const std::string& ns : parts.namespaces) {
                if (!scope.empty()) {
                    scope += "::";
                }
                scope += ns;
            }
            defaultScope = std::move(scope);
        }
        m_ectx.m_declFacts.registerFunctionName(func_node, m_ectx.m_output.qualifiedCppName(sig.name), trustName, std::move(defaultScope));
    }

    const bool skipForwardDefaults = func_node.hasBody() && m_ectx.m_declFacts.forwardFunctionDefaults.contains(sig.name);
    // Объявление публикуется заголовком модуля: default/аксессор уже там; повтор в .cppt запрещён C++.
    // На проходе ИНТЕРФЕЙСА (interfaceEmit) объявление эмитится впервые (в т.ч. тело generic в заголовке
    // при BodyEmitInHeaderGuard) — аксессоры обязаны попасть в заголовок вместе с ним.
    const bool publishedByHeader = !m_ectx.m_mode.interfaceEmit && !m_ectx.m_mode.forwardDeclOnly &&
                                   (m_ectx.m_declFacts.isPublishedByHeader(&func_node) || m_ectx.m_declFacts.isDeclaredByHeader(&func_node));
    const bool emitDefaults = emitTrustDefaults && !skipForwardDefaults && !suppressDefaults && !publishedByHeader;

    // Типовые параметры активируются ДО рендера ret/params (`:T` -> `T`), guard живёт до конца
    // эмиссии тела (generic-функция). Шапка шаблона строится единым helper'ом (общим с
    // record-классами и обёртками нативных классов).
    if (func_node.m_templateParams.has_value()) {
        const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
            return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
        };
        const CppTemplateParams tpl = cppTemplateParams(func_node.m_templateParams, valueTypeCpp);
        if (!tpl.names.empty()) {
            // `requires(...)` генерируется ИЗ ГРАНИЦЫ параметра: C++ перепроверяет контракт trust.
            sig.templateHeader = tpl.header + templateRequiresClause(func_node.m_templateParams, func_node.range()) + " ";
            sig.templateGuard = std::make_unique<ActiveTemplateParamsGuard>(m_ectx, tpl.names);
            sig.templateArgList = "<";
            for (std::size_t i = 0; i < tpl.names.size(); ++i) {
                if (i > 0) {
                    sig.templateArgList += ", ";
                }
                sig.templateArgList += tpl.names[i];
                if (i < tpl.packs.size() && tpl.packs[i]) {
                    sig.templateArgList += "...";
                }
            }
            sig.templateArgList += ">";
        }
    }

    sig.retType = "void";
    if (!resolveReturnCppType(func_node.m_type, sig.retType)) {
        return false;
    }
    if (sig.isEntry && func_node.m_type == nullptr) {
        sig.retType = "int";
    }
    initFuncQualifiers(m_ectx, func_node, m_ectx.m_services.attrs(), isMember, qualifyMember, sig.lead, sig.trail);
    // Статический МЕТОД trust-класса (имя-ключ содержит `::`): в C++ — член `static` с БАРЕ-именем
    // ВНУТРИ тела класса. Owner-квалификация в теле класса недопустима («extra qualification on
    // member»); адресация снаружи — `C::name(...)` (канон) / `C.name(...)` (warning).
    if (isMember && utils::isStaticName(trustName)) {
        const std::string bare = utils::cppDeclName(utils::shortNameOf(utils::bareName(trustName)));
        if (qualifyMember && !memberOwner.empty()) {
            // Определение статического члена ВНЕ тела класса: `static` не пишется, имя
            // квалифицируется владельцем (`C C::mk(...) { ... }`).
            sig.name = std::string(memberOwner) + "::" + bare;
        } else {
            sig.name = bare;
            sig.lead = "static " + sig.lead;
        }
    }
    // Чисто виртуальный слот: `@[virtual@]` без тела → C++ `= 0` (абстрактный метод базового класса).
    if (isMember && func_node.has_attr(m_ectx.m_services.attrs(), attr::Virtual) && !func_node.hasBody()) {
        sig.pureVirtual = true;
    }
    // `@[export@]` публикует символ под внешним именем: при глобальном `-fvisibility=hidden`
    // без default-видимости он остаётся `GLOBAL HIDDEN` и недоступен потребителю `.so`.
    // Явный `@[visibility(...)@]` уже эмитится через cppFuncAttrPrefix — дублировать запрещено.
    const bool publishesSymbol = nativeExport || !sig.cExportAsm.empty();
    const std::string exportVisibility =
        (publishesSymbol && !func_node.has_attr(m_ectx.m_services.attrs(), attr::Visibility)) ? cppDefaultVisibilityAttr() : std::string();
    if (sig.nativeExportCLinkage) {
        // extern: C-линковка (`extern "C"`); имя символа фиксировано атрибутом. Атрибут видимости
        // ставится ПОСЛЕ linkage-specification (`extern "C" [[gnu::visibility(...)]] ...`): перед
        // `extern` список атрибутов недопустим ("an attribute list cannot appear here").
        sig.lead = "extern \"C\" " + exportVisibility + sig.lead;
    } else if (!exportVisibility.empty()) {
        sig.lead = exportVisibility + sig.lead;
    }

    std::string paramTypesOnly;
    std::vector<const Parameter*> slotParams = ast::parameterSlotsOf(func_node);
    std::unordered_map<const Parameter*, std::size_t> rawIndexByParam;
    if (func_node.m_params) {
        for (std::size_t ri = 0; ri < func_node.m_params->size(); ++ri) {
            const AstNodeBase* raw = (*func_node.m_params)[ri].get();
            if (raw != nullptr && raw->is<Parameter>()) {
                rawIndexByParam.emplace(raw->as<Parameter>(), ri);
            }
        }
    }
    const auto slotIndexOf = [&](const Parameter* p) -> std::uint32_t {
        for (std::uint32_t si = 0; si < slotParams.size(); ++si) {
            if (slotParams[si] == p) {
                return si;
            }
        }
        return static_cast<std::uint32_t>(slotParams.size());
    };
    // C++-default допустим только у параметра, у которого ВСЕ следующие параметры тоже имеют
    // C++-default (иначе сигнатура невалидна: `f(int b = ..., int c)`). Зависимый default
    // C++-default-аргументом невыразим, поэтому он обрывает цепочку defaults слева.
    std::vector<bool> cppDefaultAvailable(slotParams.size(), false);
    bool trailingCppDefaults = true;
    for (std::size_t si = slotParams.size(); si-- > 0;) {
        const Parameter* slotParam = slotParams[si];
        trailingCppDefaults = trailingCppDefaults && slotParam != nullptr && slotParam->m_value != nullptr && slotParam->defaultParamRefs.empty();
        cppDefaultAvailable[si] = trailingCppDefaults;
    }
    if (func_node.m_params) {
        for (size_t i = 0; i < func_node.m_params->size(); ++i) {
            if (i > 0) {
                sig.paramsStr += ", ";
                paramTypesOnly += ", ";
            }
            const AstNodeBase* rawParam = (*func_node.m_params)[i].get();
            if (rawParam == nullptr || !rawParam->is<Parameter>()) {
                // Контракт AST: параметр функции — Parameter. Иное — нарушение, а не повод
                // подставить `Any` (подстановка без владельца факта запрещена, [diag.fail-closed]).
                FAULT("function '{}' parameter #{} is not an argument node (AST contract)", func_node.text(), i);
            }
            const Parameter* paramNode = rawParam->as<Parameter>();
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
            const std::string accessorReturnType = paramCppType;
            // ISO [[maybe_unused]] — префикс типа; GNU [[gnu::unused]] — суффикс после имени.
            paramCppType = cppParamAttrPrefix(m_ectx.m_services.attrs(), *paramNode) + paramCppType;
            const std::string paramTrailingAttr = cppTrailingAttrSuffix(m_ectx.m_services.attrs(), *paramNode);
            paramTypesOnly += paramCppType;
            std::string paramName = utils::cppDeclName(requiredText(*paramNode));
            if (paramName.empty()) {
                sig.paramsStr += paramCppType;
            } else {
                const uint32_t namePos = static_cast<uint32_t>(sig.paramsStr.size()) + static_cast<uint32_t>(paramCppType.length()) + 1;
                sig.paramsStr += paramCppType + " " + paramName + paramTrailingAttr;
                sig.paramNamePositions.emplace_back(paramNode, namePos);
            }
            if (emitDefaults && paramNode->m_value) {
                // C++ default = вызов аксессора, определённого в области объявления: выражение
                // компилируется в контексте объявления (межмодульная корректность), а клиент лишь
                // вызывает его. Тот же аксессор использует анализатор для подстановки в вызове.
                const std::uint32_t slot = slotIndexOf(paramNode);
                const std::string accessor = defaultAccessorName(func_node.declId(), slot);
                std::vector<const Parameter*> deps;
                std::vector<std::size_t> depRawIndices;
                deps.reserve(paramNode->defaultParamRefs.size());
                depRawIndices.reserve(paramNode->defaultParamRefs.size());
                for (const std::uint32_t ref : paramNode->defaultParamRefs) {
                    if (ref < slotParams.size()) {
                        const Parameter* dep = slotParams[ref];
                        deps.push_back(dep);
                        const auto rawIt = rawIndexByParam.find(dep);
                        depRawIndices.push_back(rawIt != rawIndexByParam.end() ? rawIt->second : 0);
                    }
                }
                sig.defaultAccessors.push_back(Signature::DefaultAccessor{paramNode, accessor, accessorReturnType, deps, depRawIndices});
                if (deps.empty() && slot < cppDefaultAvailable.size() && cppDefaultAvailable[slot]) {
                    sig.paramsStr += " = ";
                    sig.paramsStr += accessor;
                    sig.paramsStr += sig.templateArgList;
                    sig.paramsStr += "()";
                    sig.emittedDefault = true;
                }
                // Зависимый default нельзя выразить C++-default-аргументом (C++ запрещает ссылку
                // на параметры в default); аксессор вызывается только на trust-сайтах вызова.
            }
        }
    }
    if (sig.isEntry) {
        m_ectx.m_unit.entryParams = paramTypesOnly;
        m_ectx.m_unit.sawEntry = true;
    }
    // Mem-initializer-list принадлежит ОПРЕДЕЛЕНИЮ конструктора: в заголовочном объявлении
    // (forwardDeclOnly) он невалиден (`B(int32_t v) : A(v);`). Тело эмитится там же, где
    // base-list: в .cppt либо inline в заголовке (BodyEmitInHeaderGuard снимает forwardDeclOnly).
    if (sig.ctorDtor && func_node.hasBody() && !m_ectx.m_mode.forwardDeclOnly && !func_node.m_baseInits.empty()) {
        // Базовые инициализаторы конструктора (C++ mem-initializer-list): `B(...) : A(v), C(w)`.
        std::string baseList;
        for (const AstNodePtr& stmt : func_node.m_baseInits) {
            if (!stmt || stmt->kind() != ParserToken::Kind::DictLiteral) {
                continue;
            }
            const auto& dl = static_cast<const DictLiteralNode&>(*stmt);
            const TypeId baseType = dl.resultState.getTypeId();
            std::optional<std::string> baseCpp;
            if (baseType != INVALID_TYPE_ID) {
                baseCpp = m_driver.m_names.emitTypeName(baseType);
            }
            if (!baseCpp.has_value() && dl.m_type) {
                baseCpp = m_driver.m_names.emitTypeNameForNode(dl.m_type.get());
            }
            if (!baseCpp.has_value()) {
                continue;
            }
            if (!baseList.empty()) {
                baseList += ", ";
            }
            baseList += *baseCpp + "(";
            bool first = true;
            for (const AstNodePtr& raw : dl.m_body) {
                const AstNodeBase* value = raw.get();
                if (value != nullptr && value->is<ElementMember>()) {
                    value = value->as<ElementMember>()->m_value.get();
                }
                if (value == nullptr) {
                    continue;
                }
                if (!first) {
                    baseList += ", ";
                }
                first = false;
                baseList += m_driver.renderExprToString(value);
            }
            baseList += ")";
        }
        if (!baseList.empty()) {
            sig.trail += " : " + baseList;
        }
    }
    if (sig.nativeExportCLinkage || !sig.cExportAsm.empty()) {
        // C-сцепление несовместимо с C++-именами (namespace/templates/std-типы): диагностика,
        // иначе генерируется невалидный C++.
        if (requiresCppLinkage(sig.retType) || requiresCppLinkage(sig.paramsStr)) {
            FAULT("C-linkage export '{}' requires C-compatible types (no C++ namespaces/templates)", func_node.text());
            return false;
        }
    }
    return true;
}

void DeclEmitter::emitFunctionSignature(const FuncDecl& func_node, const Signature& sig, MapperFile output_idx) {
    // Позиции для source-map выводятся из фактически напечатанного префикса «<templateHeader><lead><ret> »:
    // offset имени = длина префикса; параметры смещены от начала `paramsStr`.
    const std::string prefix = sig.templateHeader + sig.lead + (sig.ctorDtor ? std::string() : (sig.retType + " "));
    std::string text = prefix + sig.name + "(" + sig.paramsStr + ")" + sig.trail;
    if (!sig.cExportAsm.empty() && (m_ectx.m_mode.forwardDeclOnly || !func_node.hasBody())) {
        // Model B(b): `asm`-метка on a DECLARATION only (not valid on a function definition).
        text += " asm(\"" + sig.cExportAsm + "\")";
    }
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
            m_driver.m_includes.recordRequiredInclude("@trust/stack_check.hpp");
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

void DeclEmitter::emitOperatorDelegator(const FuncDecl& func_node, const Signature& implSig, bool isMember, std::string_view memberOwner,
                                        MapperFile output_idx) {
    // Делегатор генерируется ТОЛЬКО для операторов с C++-аналогом (нет `operator//`/`operator===`).
    const std::string_view trustName = func_node.text();
    const std::string_view symbol = op::symbolOfFunction(trustName);
    if (symbol.empty() || !m_ectx.m_services.target().cppOperatorHasCppForm(symbol)) {
        return;
    }
    const std::string operatorName = m_ectx.m_services.target().cppOperatorName(symbol);
    EXPECT(!operatorName.empty() && "operator delegator: C++ operator name must be non-empty here");
    // Имя делегатора: `Class::operator…` (out-of-line) или `operator…` (в теле класса / free).
    const std::string delegName = memberOwner.empty() ? operatorName : std::string(memberOwner) + "::" + operatorName;
    // Параметры делегатора (с именами — чтобы передать их в реализацию) и список аргументов.
    std::string params;
    std::string args;
    const std::size_t paramCount = func_node.m_params ? func_node.m_params->size() : 0;
    for (std::size_t i = 0; i < paramCount; ++i) {
        const AstNodeBase* rawParam = (*func_node.m_params)[i].get();
        if (rawParam == nullptr || !rawParam->is<Parameter>()) {
            return; // AST-контракт нарушен — диагностику даёт вызывающий путь
        }
        const Parameter* paramNode = rawParam->as<Parameter>();
        if (isVariadicParamMarker(paramNode)) {
            // Вариадический оператор-тело (не нативный) невыразим C++ `operator…`: `...` нельзя
            // переслать делегатором. Явная диагностика вместо генерации невалидного C++ (без fallback).
            FAULT("operator '{}' with a variadic '...' parameter cannot be represented as a C++ operator", symbol);
            return;
        }
        // Postfix dummy `Int32` эмитится как C++ `int` (зеркалит реализацию). Значение dummy в C++
        // не определено и реализацией не читается — передаём `0`.
        const bool postfixDummy = op::isIncDecFunction(trustName) && ((isMember && paramCount == 1 && i == 0) || (!isMember && paramCount == 2 && i == 1));
        if (postfixDummy) {
            if (i > 0) {
                params += ", ";
                args += ", ";
            }
            params += "int";
            args += "0";
            continue;
        }
        std::string paramType;
        if (!resolveParamCppType(func_node, *paramNode, i, paramType)) {
            return;
        }
        paramType = cppParamAttrPrefix(m_ectx.m_services.attrs(), *paramNode) + paramType;
        std::string paramName = utils::cppDeclName(requiredText(*paramNode));
        if (paramName.empty()) {
            paramName = "p" + std::to_string(i);
        }
        if (i > 0) {
            params += ", ";
            args += ", ";
        }
        params += paramType + " " + paramName;
        params += cppTrailingAttrSuffix(m_ectx.m_services.attrs(), *paramNode);
        args += paramName;
    }
    // Квалификаторы делегатора: const/noexcept/constexpr (адаптер синтаксиса; не virtual/не gnu-attr —
    // чистота/виртуальность наследуются от реализации, которую делегатор вызывает).
    std::string lead;
    if (func_node.has_attr(m_ectx.m_services.attrs(), attr::Comptime)) {
        // Делегатор comptime-функции → `consteval` (C++20); гейт целевого стандарта (fail-closed).
        lead = "consteval ";
    }
    std::string trail;
    if (isMember && func_node.has_attr(m_ectx.m_services.attrs(), attr::Const)) {
        trail += " const";
    }
    if (func_node.has_attr(m_ectx.m_services.attrs(), attr::NoExcept)) {
        trail += " noexcept";
    }
    // Лист реализации: member — `this-><dunder>`, свободная — `trust::<dunder>` (обёртка namespace).
    const std::string& implFull = implSig.name;
    const std::size_t sep = implFull.rfind("::");
    const std::string implLeaf = (sep == std::string::npos) ? implFull : implFull.substr(sep + 2);
    const std::string call = (isMember ? std::string("this->") : std::string("trust::")) + implLeaf + "(" + args + ")";
    const std::string header = implSig.templateHeader + lead + implSig.retType + " " + delegName + "(" + params + ")" + trail;
    // Абстрактный оператор: делегатор — чистый виртуальный слот (`= 0`), реализацию даёт наследник.
    if (implSig.pureVirtual) {
        m_ectx.appendTo(output_idx, "\n" + header + " = 0;\n");
        return;
    }
    if (!func_node.hasBody() || m_ectx.m_mode.forwardDeclOnly) {
        m_ectx.appendTo(output_idx, "\n" + header + ";\n");
        return;
    }
    m_ectx.appendTo(output_idx, "\n" + header + " { ");
    if (implSig.retType == "void") {
        m_ectx.appendTo(output_idx, call + ";");
    } else {
        m_ectx.appendTo(output_idx, "return " + call + ";");
    }
    m_ectx.appendTo(output_idx, " }\n");
}

void DeclEmitter::generateFuncDeclToFile(const FuncDecl& func_node, MapperFile output_idx, bool isMember, std::string_view memberOwner, bool suppressDefaults,
                                         bool qualifyMember) {
    // Специализация горячего пути: один HIR-узел эмитится как НЕСКОЛЬКО C++-функций (перегрузки по
    // конкретным представлениям многовариантных параметров). HIR не клонируется ([representation.single-entry]).
    const std::vector<representation::SpecializationUnit>* units = m_ectx.specializationsOf(&func_node);
    if (units == nullptr || units->empty()) {
        emitFuncDeclUnit(func_node, output_idx, isMember, memberOwner, suppressDefaults, qualifyMember);
        return;
    }
    for (std::size_t i = 0; i < units->size(); ++i) {
        if (i > 0) {
            m_ectx.appendTo(output_idx, "\n");
        }
        ActiveSpecializationGuard guard(m_ectx, func_node, &(*units)[i]);
        MappingSuppressScope suppress(m_ectx.m_services.source(), i > 0);
        emitFuncDeclUnit(func_node, output_idx, isMember, memberOwner, suppressDefaults, qualifyMember);
    }
}

void DeclEmitter::emitFuncDeclUnit(const FuncDecl& func_node, MapperFile output_idx, bool isMember, std::string_view memberOwner, bool suppressDefaults,
                                   bool qualifyMember) {
    Signature sig;
    if (!prepareFunctionSignature(func_node, isMember, memberOwner, suppressDefaults, sig, qualifyMember)) {
        return;
    }
    // Native import не эмитит C++-функцию: наружу выходят только default-аксессоры в глобальной
    // области (имена уникальны по DeclId). Чужой C++-namespace (имя символа `%lib::f`) не
    // открывается — аксессор компилятора не должен попадать в namespace внешней библиотеки.
    const bool nativeImportOnly = func_node.isNativeImport();
    if (!nativeImportOnly) {
        // extern: определение живёт ВНУТРИ заданных namespace-сегментов; открываем их до mapStart,
        // чтобы маппинг тела/сигнатуры не смещался.
        for (const std::string& ns : sig.namespaces) {
            m_ectx.appendTo(output_idx, cppNamespaceOpen(ns, /*inlineForm=*/true));
        }
        // TL-0116: вложенный namespace-сегмент затеняет одноимённый ГЛОБАЛЬНЫЙ тип в теле функции
        // (напр. экспорт `Sass::Offset::measure` при типе `Offset`). В самом внутреннем namespace
        // вводим `using ::Сегмент;` для каждого сегмента, называющего существующий тип — внутри тела
        // такое имя разрешается в глобальный тип («класс и функция в разных областях», как в C++).
        for (const std::string& ns : sig.namespaces) {
            const std::optional<TypeId> named = m_ectx.m_services.readTypes().findType(ns);
            if (named.has_value() && *named != INVALID_TYPE_ID) {
                m_ectx.appendTo(output_idx, "using ::" + ns + ";\n");
            }
        }
    }
    // Аксессоры default-аргументов — ДО сигнатуры: C++-default ссылается на них, а выражение обязано
    // компилироваться в контексте объявления (не в контексте вызывающего).
    if (!sig.defaultAccessors.empty()) {
        const auto defaultAccessorDecl = [&](const Signature::DefaultAccessor& acc, bool isMemberAccessor) -> std::string {
            EXPECT(acc.param != nullptr && acc.param->m_value != nullptr && "default accessor requires an expression");
            const std::string prefix = sig.templateHeader + (isMemberAccessor ? "static " : "inline ") + acc.returnType + " " + acc.name + "(";
            std::string params;
            for (std::size_t di = 0; di < acc.deps.size(); ++di) {
                const Parameter* dep = acc.deps[di];
                EXPECT(dep != nullptr && "default accessor dependency must be a parameter");
                std::string depType;
                const std::size_t rawIndex = di < acc.depRawIndices.size() ? acc.depRawIndices[di] : 0;
                if (!resolveParamCppType(func_node, *dep, rawIndex, depType)) {
                    return {};
                }
                if (di > 0) {
                    params += ", ";
                }
                params += depType + " " + utils::cppDeclName(requiredText(*dep));
            }
            return prefix + params + ") { return " + m_driver.renderExprToString(acc.param->m_value.get()) + "; }";
        };
        if (isMember) {
            for (const Signature::DefaultAccessor& acc : sig.defaultAccessors) {
                m_ectx.appendTo(output_idx, defaultAccessorDecl(acc, true) + "\n");
            }
        } else {
            const CppQualifiedParts parts = splitCppName(sig.name);
            if (!nativeImportOnly) {
                for (const std::string& ns : parts.namespaces) {
                    m_ectx.appendTo(output_idx, cppNamespaceOpen(ns, /*inlineForm=*/false));
                }
            }
            for (const Signature::DefaultAccessor& acc : sig.defaultAccessors) {
                m_ectx.appendTo(output_idx, defaultAccessorDecl(acc, false) + "\n");
            }
            if (!nativeImportOnly) {
                for (std::size_t i = 0; i < parts.namespaces.size(); ++i) {
                    m_ectx.appendTo(output_idx, cppNamespaceClose(/*inlineForm=*/false));
                }
            }
        }
    }
    // Native import не эмитит C++-функцию: default-аксессоры (если есть) уже выше, сигнатура/тело —
    // нет. Возвращаемся ДО closure-типов/карты/сигнатуры.
    if (nativeImportOnly) {
        return;
    }
    // Именованные closure-классы generic-лямбд тела — ДО сигнатуры (тип определён анализатором;
    // генерируемый C++ не использует `auto`).
    if (!m_ectx.m_mode.forwardDeclOnly) {
        emitGenericLambdaFunctors(func_node, output_idx);
    }
    if (sig.funcRangeValid && !m_ectx.m_services.source().mappingSuppressed()) {
        // Диапазон объявления записывается заголовком: в `.cppt` он принадлежит интерфейсу.
        const bool recordRange = m_ectx.m_mode.forwardDeclOnly || m_ectx.m_output.selfHeaderInclude.empty();
        m_ectx.m_services.source().mapStart(func_node.range(), output_idx, recordRange);
    }
    // Выражение приёмника `$0` доступно ТОЛЬКО в теле метода-члена (`(*this)`).
    const std::string savedSelfExpr = m_ectx.m_output.selfExpr;
    m_ectx.m_output.selfExpr = isMember ? "(*this)" : std::string();
    if (!sig.cExportAsm.empty() && func_node.hasBody() && !m_ectx.m_mode.forwardDeclOnly && sig.defaultAccessors.empty()) {
        // `asm`-метка допустима только на объявлении (не на определении): публикуем прототип с ней.
        // `sig.trail` обязателен — иначе `noexcept`/`const` разойдутся с определением.
        m_ectx.appendTo(output_idx, sig.lead + sig.retType + " " + sig.name + "(" + sig.paramsStr + ")" + sig.trail + " asm(\"" + sig.cExportAsm + "\");\n");
    }
    emitFunctionSignature(func_node, sig, output_idx);
    emitFunctionBody(func_node, sig, output_idx);
    m_ectx.m_output.selfExpr = savedSelfExpr;
    // Свободная реализация оператора эмитится в `namespace trust`; делегатор `operator…` обязан
    // жить в области типа (ADL), поэтому закрываем `trust` ДО делегатора и не закрываем повторно.
    bool namespacesClosed = false;
    if (func_node.m_isOperator && !isMember && !sig.namespaces.empty()) {
        for (std::size_t i = 0; i < sig.namespaces.size(); ++i) {
            m_ectx.appendTo(output_idx, cppNamespaceClose(/*inlineForm=*/true));
        }
        namespacesClosed = true;
    }
    if (func_node.m_isOperator) {
        emitOperatorDelegator(func_node, sig, isMember, memberOwner, output_idx);
    }
    if (!namespacesClosed) {
        for (std::size_t i = 0; i < sig.namespaces.size(); ++i) {
            m_ectx.appendTo(output_idx, cppNamespaceClose(/*inlineForm=*/true));
        }
    }
}

// Лямбда-выражение как ЗНАЧЕНИЕ: `[captures](params)[ -> Ret] { body }`.
// Захваты — имена: по значению (`[x, y]`) или по ссылке (`[&x]`); параметры/тело - как у функции.
// Специализированный путь: НЕ generateFuncDeclToFile (тот эмитит top-level определение и ломает выражение).
void DeclEmitter::emitGenericLambdaFunctors(const AstNodeBase& owner, MapperFile output_idx) {
    std::vector<const FuncDecl*> lambdas;
    walkOwnedNodes(owner, [&](const AstNodeBase& node) {
        if (!node.is<FuncDecl>()) {
            return;
        }
        const auto& lambda = *node.as<FuncDecl>();
        if (lambda.isLambda() && lambda.m_templateParams.has_value()) {
            lambdas.push_back(&lambda);
        }
    });
    // Пост-порядок: вложенные closure-классы определяются раньше внешних.
    for (auto it = lambdas.rbegin(); it != lambdas.rend(); ++it) {
        const FuncDecl& lambda = **it;
        const DeclId declId = lambda.declId();
        EXPECT(declId.isValid() && "generated closure class requires a declaration id");
        if (!m_ectx.emittedGenericLambdas.insert(declId.value()).second) {
            continue;
        }
        EXPECT((!lambda.m_captures || lambda.m_captures->empty()) && "a capturing generic lambda must be rejected by semantic analysis");
        std::string returnCpp;
        if (!resolveReturnCppType(lambda.m_type, returnCpp)) {
            return; // диагностика уже выдана; артефакт не сохраняется
        }
        const CppTemplateParams tpl = cppTemplateParams(lambda.m_templateParams);
        std::unique_ptr<ActiveTemplateParamsGuard> templateGuard;
        if (!tpl.names.empty()) {
            templateGuard = std::make_unique<ActiveTemplateParamsGuard>(m_ectx, tpl.names);
        }
        const std::string name = "trust_lambda_" + std::to_string(declId.value());
        m_ectx.appendTo(output_idx, "struct " + name + " {\n");
        if (!tpl.header.empty()) {
            m_ectx.appendTo(output_idx, tpl.header + "\n");
        }
        m_ectx.appendTo(output_idx, returnCpp + " operator()(");
        if (lambda.m_params) {
            for (std::size_t i = 0; i < lambda.m_params->size(); ++i) {
                const AstNodeBase* rawParam = (*lambda.m_params)[i].get();
                const Parameter* param = (rawParam != nullptr && rawParam->is<Parameter>()) ? rawParam->as<Parameter>() : nullptr;
                EXPECT(param != nullptr && "lambda parameter must be an argument node (AST contract)");
                if (i > 0) {
                    m_ectx.appendTo(output_idx, ", ");
                }
                std::string paramType;
                if (!resolveParamCppType(lambda, *param, i, paramType)) {
                    return;
                }
                paramType = cppParamAttrPrefix(m_ectx.m_services.attrs(), *param) + paramType;
                const std::string paramName = utils::cppDeclName(requiredText(*param));
                m_ectx.appendTo(output_idx, paramType + " " + paramName);
                if (!paramName.empty()) {
                    m_ectx.appendTo(output_idx, cppTrailingAttrSuffix(m_ectx.m_services.attrs(), *param));
                }
            }
        }
        m_ectx.appendTo(output_idx, ")");
        const std::string requiresClause = templateRequiresClause(lambda.m_templateParams, lambda.range());
        if (!requiresClause.empty()) {
            m_ectx.appendTo(output_idx, requiresClause);
        }
        auto* body = lambda.body();
        if (body != nullptr) {
            m_ectx.m_output.scopeStack.push_back({m_ectx.m_output.indentLevel()});
            m_driver.m_stmt.emitBlockBodyToFile(*body, lambda.blockRange(), output_idx, /*mapBlock=*/true, {}, {}, nullptr, nullptr);
            m_ectx.m_output.scopeStack.pop_back();
        } else {
            m_ectx.appendTo(output_idx, " {}");
        }
        m_ectx.appendTo(output_idx, "\n};\n");
    }
}

void DeclEmitter::emitLambdaExpr(const FuncDecl& func_node) {
    // Generic-лямбда: значение — именованный closure-класс (без `auto` и без скрытого C++-вывода типа).
    if (func_node.m_templateParams.has_value()) {
        EXPECT((!func_node.m_captures || func_node.m_captures->empty()) && "capturing generic lambda must be rejected by semantic analysis");
        EXPECT(func_node.declId().isValid() && "generic lambda closure requires a declaration id");
        m_ectx.append("trust_lambda_" + std::to_string(func_node.declId().value()) + "()");
        return;
    }
    // Шапка типовых параметров generic-лямбды (`<T>`): `[...]<typename T>(...)`. Имена должны быть
    // активны до конца эмиссии тела (рендер `:T`), поэтому guard живёт весь вызов.
    const ValueTemplateTypeNameFn valueTypeCpp = [this](const TemplateParam& binder) -> std::optional<std::string> {
        return binder.m_type ? m_driver.m_names.emitTypeNameForNode(binder.m_type.get()) : std::nullopt;
    };
    const CppTemplateParams tpl = cppTemplateParams(func_node.m_templateParams, valueTypeCpp);
    std::unique_ptr<ActiveTemplateParamsGuard> templateGuard;
    if (!tpl.names.empty()) {
        templateGuard = std::make_unique<ActiveTemplateParamsGuard>(m_ectx, tpl.names);
    }
    const std::string requiresClause = templateRequiresClause(func_node.m_templateParams, func_node.range());
    // Список захватов (по значению): trust-имя -> C++-идентификатор переменной-источника.
    m_ectx.append("[");
    bool firstCap = true;
    bool hasValueCapture = false;
    if (func_node.m_captures) {
        for (const auto& cap : *func_node.m_captures) {
            if (!cap || !cap->is<Capture>()) {
                continue;
            }
            if (!firstCap) {
                m_ectx.append(", ");
            }
            firstCap = false;
            if (const auto* capArg = cap->as<Capture>(); capArg != nullptr && capArg->isReferenceCapture()) {
                // Ссылочный захват-алиас: C++ `[&x]` (тело использует имя как значение).
                m_ectx.append("&");
            } else {
                hasValueCapture = true;
            }
            m_ectx.append(utils::cppDeclName(requiredText(*cap)));
        }
    }
    m_ectx.append("]");
    if (tpl.names.empty()) {
        m_ectx.append("(");
    } else {
        // `<typename T, ...>`: в C++ template-заголовок лямбды идёт СРАЗУ после списка захватов.
        m_ectx.append(tpl.header.substr(std::string_view("template ").size()));
        m_ectx.append("(");
    }
    // Параметры.
    if (func_node.m_params) {
        for (size_t i = 0; i < func_node.m_params->size(); ++i) {
            if (i > 0) {
                m_ectx.append(", ");
            }
            const AstNodeBase* rawParam = (*func_node.m_params)[i].get();
            const Parameter* p = (rawParam != nullptr && rawParam->is<Parameter>()) ? rawParam->as<Parameter>() : nullptr;
            if (p == nullptr) {
                // Не-аргумент в списке параметров лямбды — нарушение контракта AST: диагностика
                // ([diag.fail-closed] — без молчаливой подстановки), параметр эмитится как Any (тип неизвестен).
                FAULT("lambda parameter is not a valid argument node");
                m_ectx.append(m_driver.m_names.anyTypeName());
                continue;
            }
            if (isVariadicParamMarker(p)) {
                // Единый с функциями признак вариадик-маркера (не сравнение текста, [diag.fail-closed]).
                m_ectx.append("...");
                continue;
            }
            // Тип параметра — ЕДИНЫЙ рендер с функциями (аннотация/Void/Any/const/pack). Невыразимый
            // тип: диагностика уже выдана TypeNameResolver, параметр эмитится как Any (значение всё равно
            // не скомпилируется без типа, но без молчаливой подмены — диагностика есть).
            std::string ptype;
            if (!resolveParamCppType(func_node, *p, i, ptype)) {
                ptype = m_driver.m_names.anyTypeName();
            }
            ptype = cppParamAttrPrefix(m_ectx.m_services.attrs(), *p) + ptype;
            m_ectx.append(ptype);
            m_ectx.append(" ");
            const std::string pname = utils::cppDeclName(requiredText(*p));
            m_ectx.append(pname);
            if (!pname.empty()) {
                m_ectx.append(cppTrailingAttrSuffix(m_ectx.m_services.attrs(), *p));
            }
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
    // Захват по значению — копия; её изменение в теле требует C++ `mutable`
    // (std::function хранит mutable-лямбду и вызывает её). Ref-захват мутирует источник.
    if (hasValueCapture) {
        m_ectx.append(" mutable");
    }
    if (!func_node.m_type && !requiresClause.empty()) {
        m_ectx.append(requiresClause);
    }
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
        // `requires(...)` лямбды — после trailing return type (C++20 lambda-declarator).
        if (!requiresClause.empty()) {
            m_ectx.append(requiresClause);
        }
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

/// Ветка границы в терминах, нужных C++-constraint: вид предиката + головной тип + исключения +
/// КОНЪЮНКТЫ группы `op (X, Y, …)` (кандидат обязан удовлетворить head И все conjuncts — AND).
struct ConstraintBranch {
    bool structural{false};
    TypeId head{INVALID_TYPE_ID};
    std::vector<TypeId> excluded;
    std::vector<TypeId> conjuncts;
};

/// Голова-тип члена группы-конъюнкции: тип (`IdentType`) ИЛИ литеральный образец-требование
/// (`DictLiteral` → решённый семантикой `requirementType`). `structural` — вид предиката по связке.
std::optional<TypeId> memberPatternType(const TypeSetMember& member, bool& structural) {
    const std::string_view sign = member.text();
    structural = (sign == "~~" || sign == "<~" || sign == "<~~");
    if (member.m_type && member.m_type->kind() == ParserToken::Kind::DictLiteral) {
        const auto& requirement = static_cast<const DictLiteralNode&>(*member.m_type);
        if (requirement.requirementType == INVALID_TYPE_ID) {
            return std::nullopt;
        }
        return requirement.requirementType;
    }
    if (!member.m_type || !member.m_type->is<IdentType>()) {
        return std::nullopt;
    }
    const TypeId head = static_cast<const IdentType&>(*member.m_type).resolvedTypeId;
    if (head == INVALID_TYPE_ID) {
        return std::nullopt;
    }
    return head;
}

/// Номинальный/структурный член annotation-набора: связка в `text()` члена, тип — в `m_type`.
bool appendAstBoundMember(const TypeSetMember& member, std::vector<ConstraintBranch>& branches) {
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
                branches.push_back(ConstraintBranch{isStructuralRelation(b.relation), b.root, b.excluded, b.conjuncts});
            }
            return true;
        }
        branches.push_back(ConstraintBranch{false, resolved, {}});
        return true;
    }
    if (annotation.kind() != ParserToken::Kind::TypeSet) {
        return false;
    }
    const auto& seq = static_cast<const Sequence&>(annotation);
    if (seq.isConjunctGroup) {
        // ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)`: одна ветка (первый элемент — head, прочие — conjuncts).
        ConstraintBranch branch;
        bool first = true;
        for (const auto& child : seq.m_body) {
            if (!child || !child->is<TypeSetMember>()) {
                return false;
            }
            bool structural = false;
            const std::optional<TypeId> head = memberPatternType(*child->as<TypeSetMember>(), structural);
            if (!head.has_value()) {
                return false;
            }
            if (first) {
                branch.structural = structural;
                branch.head = *head;
                first = false;
            } else {
                branch.conjuncts.push_back(*head);
            }
        }
        if (first) {
            return false;
        }
        branches.push_back(std::move(branch));
        return true;
    }
    for (const auto& child : seq.m_body) {
        if (!child || !child->is<TypeSetMember>() || !appendAstBoundMember(*child->as<TypeSetMember>(), branches)) {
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
        const std::optional<std::string> fieldCpp = m_driver.m_names.emitTypeName(ftype);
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
    // Требования-МЕТОДЫ структурной границы в C++-constraint НЕ переносятся ([call.scope-aware-bounds]): требование
    // может быть обеспечено свободной функцией/расширением из лексической области объявления
    // ограниченной сущности (definition-site), которое невыразимо как member-requirement.
    // Источник истины — семантическая проверка границы (провайдер `BoundExtensionScope`);
    // target-проекция остаётся только для полей (`~~ (n: Type, ...)`), которые свободной
    // функцией не удовлетворяются.
    if (const auto* fields = reg.store().fieldsOf(pat)) {
        for (const TupleElementData& field : *fields) {
            if (field.access == Visibility::Public && !appendField(field.name, field.type)) {
                return {};
            }
        }
    }
    if (requirements.empty()) {
        return {}; // образец без публичных членов: проверять нечего
    }
    return "requires(" + params + ") { " + requirements + "}";
}

std::string DeclEmitter::templateRequiresClause(const std::optional<std::vector<AstNodePtr>>& binders, MapperRange range) {
    if (!binders.has_value()) {
        return {};
    }
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    std::vector<std::string> perParam;
    for (const auto& node : *binders) {
        if (!node || !node->is<TemplateParam>()) {
            continue;
        }
        const auto& binder = *node->as<TemplateParam>();
        if (binder.isTypePack || binder.isValueTemplateParam || !binder.m_type) {
            continue; // пак/value-параметр/без границы — requires-ограничения нет
        }
        std::vector<ConstraintBranch> branches;
        if (!collectBoundBranches(reg, *binder.m_type, branches)) {
            continue;
        }
        const std::string paramName{binder.text()};
        // C++-проекция ОДНОГО образца ветки: структурный — `requires(...)`; класс — `std::derived_from`;
        // примитив/групповой корень — широкий концепт (`typeGroupOf` — владелец группировки; ограничение
        // слабее trust, но никогда не отвергает принятый тип). nullopt — невыразимо.
        const auto patternExprOf = [&](TypeId pattern, bool structural) -> std::optional<std::string> {
            if (structural) {
                std::string e = structuralRequirementExpression(reg, pattern, paramName);
                if (e.empty()) {
                    return std::nullopt;
                }
                return e;
            }
            const TypeId canon = reg.store().desugaredTypeId(pattern);
            const bool isClass = canon != INVALID_TYPE_ID && (reg.store().isRecordType(canon) || reg.store().isNativeClassType(canon));
            if (isClass) {
                const std::optional<std::string> headCpp = m_driver.m_names.emitTypeName(canon);
                if (!headCpp.has_value()) {
                    return std::nullopt;
                }
                return "std::derived_from<" + paramName + ", " + *headCpp + ">";
            }
            switch (typeGroupOf(canon)) {
            case Group::kIntegers:
            case Group::kUnsigned:
                return "std::integral<" + paramName + ">";
            case Group::kNumbers:
                return "std::floating_point<" + paramName + ">";
            case Group::kLogical:
            case Group::kStrings: {
                const std::optional<std::string> headCpp = m_driver.m_names.emitTypeName(canon);
                if (!headCpp.has_value()) {
                    return std::nullopt;
                }
                return "std::same_as<" + paramName + ", " + *headCpp + ">";
            }
            default:
                return std::nullopt; // нет широкого C++-концепта — ветка невыразима
            }
        };
        std::string expr;
        bool supported = true;
        for (const ConstraintBranch& branch : branches) {
            std::optional<std::string> headExpr = patternExprOf(branch.head, branch.structural);
            if (!headExpr.has_value()) {
                supported = false; // ветка невыразима — весь параметр без constraint
                break;
            }
            std::string branchExpr = *headExpr;
            // КОНЪЮНКЦИЯ группы `op (X, Y, …)`: head && все conjuncts (AND внутри ветки).
            for (const TypeId conjunct : branch.conjuncts) {
                std::optional<std::string> conjunctExpr = patternExprOf(conjunct, branch.structural);
                if (!conjunctExpr.has_value()) {
                    supported = false;
                    break;
                }
                branchExpr += " && " + *conjunctExpr;
            }
            if (!supported) {
                break;
            }
            // Исключения КЛАССА (номинал) сужают ветку подтипом (`!derived_from`); для примитивной/
            // групповой головы исключения НЕ вычитаем (точное вычитание сузило бы constraint — ложные отказы).
            const TypeId headCanonical = reg.store().desugaredTypeId(branch.head);
            const bool headIsClass = !branch.structural && headCanonical != INVALID_TYPE_ID &&
                                     (reg.store().isRecordType(headCanonical) || reg.store().isNativeClassType(headCanonical));
            if (headIsClass) {
                for (const TypeId excluded : branch.excluded) {
                    const TypeId exCanonical = reg.store().desugaredTypeId(excluded);
                    const bool exIsClass =
                        exCanonical != INVALID_TYPE_ID && (reg.store().isRecordType(exCanonical) || reg.store().isNativeClassType(exCanonical));
                    const std::optional<std::string> exCpp = exIsClass ? m_driver.m_names.emitTypeName(exCanonical) : std::nullopt;
                    if (!exCpp.has_value()) {
                        supported = false;
                        break;
                    }
                    branchExpr += " && !std::derived_from<" + paramName + ", " + *exCpp + ">";
                }
                if (!supported) {
                    break;
                }
            }
            if (!branch.conjuncts.empty()) {
                // Обязательный ПРОВЕРЯЕМЫЙ комментарий: ветка собрана из нескольких образцов (AND).
                branchExpr = "/* trust-conjunction */ " + branchExpr;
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
    // `requires(...)`-clause и `<concepts>` требуют C++20; гейт целевого стандарта (fail-closed).
    return clause;
}

} // namespace trust
