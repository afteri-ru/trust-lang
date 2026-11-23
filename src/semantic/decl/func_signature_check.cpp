// Проверки сигнатуры объявления функции (см. include/semantic/decl/func_signature_check.hpp).
#include "types/type_read.hpp"
#include "location/module_name.hpp"
#include "semantic/core/ast_view.hpp"
#include "semantic/decl/func_signature_check.hpp"
#include "semantic/decl/attr_applicability.hpp"
#include "semantic/decl/type_attr_check.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/typer/operator_check.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/typer/type_set.hpp"
#include "symbols/decl_binders.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/ref_syntax.hpp"
#include "ast/token.hpp"
#include "diag/diag.hpp"
#include "semantic/diag.hpp"
#include "session/context.hpp"
#include "types/call.hpp"
#include "types/type_system.hpp"
#include "types/type_data.hpp"
#include "types/types.hpp"
#include "types/typekind.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"
#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace trust::semantic {

bool validateReservedFuncName(Context& ctx, const FuncDecl& func_node) {
    const std::string name{func_node.text()};
    if (utils::isCppReservedIdent(utils::encodeIdent(name))) {
        ctx.report(func_node.range(), semantic::DiagId::ReservedIdentifier,
                   "function identifier '{}' is reserved in C++ ('__' or '_' followed by an uppercase letter); rename it", name);
    }
    if (!op::isSystemName(name) || name == moduleEntrySuffix() || name == op::boolConversionFunctionName() || op::isOperatorFunctionName(name)) {
        return true;
    }
    ctx.diag().report(Severity::Error, func_node.range(), "system name '{}' is reserved; only registered operator system functions may be declared", name);
    return false;
}

namespace {

/// Именованный набор типов в позиции-аннотации: голое имя (`combi`), резолвящееся в тип-набор
/// (Group::kTypeSets). Инлайновый набор (`:(:A + :B)`) распознаётся по Kind::TypeSet в вызывающем.
bool isNamedTypeSet(AnalysisContext& actx, const AstNodeBase* type_node) {
    if (type_node == nullptr || type_node->kind() != ParserToken::Kind::TypeName) {
        return false;
    }
    const std::string_view name = utils::stripTypeSigil(static_cast<const IdentType&>(*type_node).text());
    const std::optional<TypeId> id = actx.types().lookupTypeName(name);
    return id.has_value() && actx.registry().read().groupOf(*id) == Group::kTypeSets;
}

} // namespace

bool desugarTypeSetSignature(AnalysisContext& actx, FuncDecl& func_node) {
    Context& ctx = actx.ctx();
    // Граница типового параметра (`<T:(:A + :B)>`) — тоже набор: комбинация проверяется ТЕМ ЖЕ
    // валидатором, что и набор-тип. Невалидная граница делает объявление невалидным (не игнорируется).
    bool bound_valid = true;
    if (func_node.m_templateParams.has_value()) {
        forEachArgParam(func_node.m_templateParams, [&](const ArgNode& binder, std::size_t) {
            if (!binder.m_type) {
                return;
            }
            if (binder.m_type->kind() == ParserToken::Kind::TypeSet) {
                if (!validateTypeSet(actx.types(), actx.registry(), actx.ctx().diag(), static_cast<const Sequence&>(*binder.m_type),
                                     /*allowStructural=*/true)) {
                    bound_valid = false;
                }
                return;
            }
            // Имя типа-границы (`<T:Integer>`): неразрешённое имя — ошибка, а не тихий пропуск границы
            // (иначе параметр остался бы без границы и ограничение исчезло бы из identity).
            if (binder.m_type->kind() == ParserToken::Kind::TypeName) {
                const std::optional<TypeId> boundType = actx.types().resolveTypeRef(*binder.m_type);
                if (!boundType.has_value()) {
                    ctx.diag().report(Severity::Error, binder.m_type->range(), "type '{}' not found", requiredText(*binder.m_type));
                    bound_valid = false;
                } else if (*boundType == INVALID_TYPE_ID) {
                    bound_valid = false; // причину уже выдал resolveTypeRef (напр. неоднозначное имя)
                }
            }
        });
    }
    if (!bound_valid) {
        return false;
    }
    // Параметры обрабатываются ДО возврата: позиционное сопоставление набора в возврате опирается
    // на скрытый типовой параметр набора-ПАРАМЕТРА.
    bool has_type_set = false;
    TypeId hidden_set = INVALID_TYPE_ID; // набор, уже представленный скрытым параметром
    TypeId hidden_id = INVALID_TYPE_ID;  // TypeId скрытого параметра (единый на весь набор)
    if (func_node.m_params) {
        for (auto& pnode : *func_node.m_params) {
            if (!pnode || !pnode->is<ArgNode>()) {
                continue;
            }
            ArgNode& arg = *pnode->as<ArgNode>();
            if (!arg.m_type) {
                continue;
            }
            const bool inline_set = arg.m_type->kind() == ParserToken::Kind::TypeSet;
            if (inline_set &&
                !validateTypeSet(actx.types(), actx.registry(), actx.ctx().diag(), static_cast<const Sequence&>(*arg.m_type), /*allowStructural=*/true)) {
                return false;
            }
            if (!inline_set && !isNamedTypeSet(actx, arg.m_type.get())) {
                continue;
            }
            // Скрытый типовой параметр набора добавляется к параметрам метода (как явный
            // generic-метод `<T:set>`); вывод на вызове — унификацией типовых параметров
            // (`resolveCallOverloadWithTemplates`), как у свободных generic-функций.
            const TypeId set = annotationTypeSetId(actx.types(), *arg.m_type);
            if (set == INVALID_TYPE_ID) {
                return false; // причину уже выдал resolveTypeRef/validateTypeSet
            }
            has_type_set = true;
            if (hidden_set == INVALID_TYPE_ID) {
                // Перенос владения аннотацией: исходный набор становится ГРАНИЦЕЙ скрытого параметра
                // (диагностики границы продолжают указывать на исходный текст), параметр получает имя.
                const MapperRange setRange = arg.m_type->range();
                auto binder = std::make_shared<ArgNode>(std::string(kTypeSetParamName), std::move(arg.m_type));
                binder->setRange(setRange);
                if (!func_node.m_templateParams.has_value()) {
                    func_node.m_templateParams.emplace();
                }
                func_node.m_templateParams->push_back(binder);
                hidden_set = set;
                hidden_id = templateParamTypeId(actx.types(), actx.registry(), *binder, INVALID_TYPE_ID, 0, 0);
                EXPECT(hidden_id != INVALID_TYPE_ID && "type set bound must intern into a template parameter");
            } else if (hidden_set != set) {
                // Два РАЗНЫХ набора потребовали бы совместной диспетчеризации (комбинаторика членов).
                ctx.diag().report(Severity::Error, arg.m_type->range(),
                                  "function signature may use at most one distinct type set; two different sets would need combined dispatch");
                return false;
            }
            auto annotation = std::make_shared<IdentType>(kTypeSetParamName);
            // Скрытый параметр не объявлен в шаблонном скоупе (он появился после его открытия):
            // аннотация несёт готовый факт, чтобы резолв не искал это имя в реестре типов.
            annotation->resolvedTypeId = hidden_id;
            annotation->resolvedState = QualType::fromTypeId(hidden_id);
            arg.m_type = annotation;
        }
    }
    // Набор в ПОЗИЦИИ ВОЗВРАТА. Если его состав ТОТ ЖЕ, что набор-параметр (позиционное
    // сопоставление), тип возврата — сам скрытый типовой параметр `T` (инстанциация подставит тип
    // аргумента), а не замкнутый вариант. Иначе inline-набор возврата — замкнутый набор-значение
    // (`std::variant`); именованный набор резолвится по имени в набор-значение.
    const bool inline_return_set = func_node.m_type && func_node.m_type->kind() == ParserToken::Kind::TypeSet;
    const bool named_return_set = !inline_return_set && isNamedTypeSet(actx, func_node.m_type.get());
    if (inline_return_set || named_return_set) {
        // Inline-набор возврата валидируется как ЗНАЧЕНИЕ (структурные ветки не имеют представления-значения).
        if (inline_return_set &&
            !validateTypeSet(actx.types(), actx.registry(), actx.ctx().diag(), static_cast<const Sequence&>(*func_node.m_type), /*allowStructural=*/false)) {
            return false;
        }
        const TypeId returnSet = annotationTypeSetId(actx.types(), *func_node.m_type);
        EXPECT(returnSet != INVALID_TYPE_ID && "return type set must intern into a set type");
        if (hidden_set != INVALID_TYPE_ID && returnSet == hidden_set) {
            // Позиционное сопоставление: возврат есть сам скрытый параметр `T`.
            auto annotation = std::make_shared<IdentType>(kTypeSetParamName);
            annotation->setRange(func_node.m_type->range());
            annotation->resolvedTypeId = hidden_id;
            annotation->resolvedState = QualType::fromTypeId(hidden_id);
            func_node.m_type = annotation;
        } else if (inline_return_set) {
            // Материализуем тип возврата как аннотацию с ГОТОВЫМ фактом (у узла-набора нет
            // `IdentType::resolvedTypeId`, который читает кодоген) — замкнутый набор-значение.
            auto annotation = std::make_shared<IdentType>(actx.registry().read().printer().typeNameOf(returnSet));
            annotation->setRange(func_node.m_type->range());
            annotation->resolvedTypeId = returnSet;
            annotation->resolvedState = QualType::fromTypeId(returnSet);
            func_node.m_type = annotation;
        }
        // Именованный набор возврата, НЕ совпадающий с набором-параметром, оставляем как есть:
        // резолвится по имени в набор-значение.
    }
    return !has_type_set || hidden_id != INVALID_TYPE_ID;
}

bool validateNativeForwardDecl(Context& ctx, const FuncDecl& func_node) {
    // Импорт — нативная цель справа (`:= %cpp ...;`). Тип возврата обязан быть явным: он
    // определяет C++-сигнатуру внешнего символа, выводить его не из чего.
    if (!func_node.isNativeImport() || func_node.hasBody() || func_node.m_type) {
        return true;
    }
    ctx.diag().report(Severity::Error, func_node.range(), "native import of '{}' must declare an explicit return type: write 'name(...):T := %cpp ...;'",
                      func_node.text());
    return false;
}

bool validateDelegationTarget(Context& ctx, const FuncDecl& func_node) {
    const std::string* target = func_node.forwardingTarget();
    if (target == nullptr) {
        return true; // не делегирование
    }
    const std::string self{utils::bareName(func_node.text())};
    if (utils::bareName(*target) != self) {
        return true;
    }
    ctx.diag().report(Severity::Error, func_node.range(), "declaration '{}' delegates to itself; bind the native C/C++ member on the right with ':= %{} ...;'",
                      func_node.text(), self);
    return false;
}

void checkStackCheckAttr(Context& ctx, const FuncDecl& func_node) {
    const AttrPool& attrs = ctx.attrs();
    const auto sc = attrs.lookup(attr::StackCheck);
    if (!sc.has_value() || !func_node.has_attr(*sc)) {
        return;
    }
    const auto* args = func_node.attr_args(*sc);
    if (args == nullptr || args->empty()) {
        return;
    }
    if (args->size() != 1) {
        ctx.diag().report(Severity::Error, func_node.range(), "@[stack_check@] expects zero or one integer argument (stack size in bytes)");
        return;
    }
    const std::string& value = args->at(0);
    bool digits_only = !value.empty();
    for (const char c : value) {
        if (c < '0' || c > '9') {
            digits_only = false;
            break;
        }
    }
    if (!digits_only) {
        ctx.diag().report(Severity::Error, func_node.range(), "@[stack_check({})@]: argument must be a non-negative integer (stack size in bytes)", value);
    }
}

void checkCoroutineAttr(Context& ctx, const FuncDecl& func_node) {
    const AttrPool& attrs = ctx.attrs();
    if (const auto coroutineId = attrs.lookup(attr::Coroutine); coroutineId.has_value() && func_node.has_attr(*coroutineId)) {
        if (const auto* capabilities = func_node.attr_args(*coroutineId); capabilities != nullptr && !capabilities->empty()) {
            ctx.diag().report(Severity::Error, func_node.range(),
                              "@[coroutine(...)@]: frame capabilities are declared on the frame type declaration "
                              "(@[coroutine(awaitable|yieldable)]), not on a coroutine function");
        }
    }
    if (const auto awaitableId = attrs.lookup(attr::Awaitable); awaitableId.has_value() && func_node.has_attr(*awaitableId)) {
        ctx.diag().report(Severity::Error, func_node.range(), "@[awaitable] applies to a type declaration, not to a function");
    }
    // Метки на параметрах и return-типе: протокол объявляется на объявлении типа/функции, а не на
    // типе-использовании; без этой проверки атрибут молча игнорировался бы (AGENTS п.5).
    struct ParamMarkCheck {
        Context& ctx;

        void operator()(const ArgNode& arg, std::size_t) const {
            reportAsyncMarksOnInvalidCarrier(ctx, {&arg, arg.m_type.get()}, "function parameter '" + std::string(arg.text()) + "'");
        }
    };
    forEachArgParam(func_node.m_params, ParamMarkCheck{ctx});
    if (func_node.m_type) {
        reportAsyncMarksOnInvalidCarrier(ctx, {func_node.m_type.get()}, "the function return type");
    }
}

void checkReturnTypeQualifiers(Context& ctx, const FuncDecl& func_node) {
    if (!func_node.m_type) {
        return;
    }
    // Стандартные C++-атрибуты на типе возврата не применимы (all new attrs reject):
    // qualifiers belong to variable/parameter declarations, protocols — to declarations.
    semantic::checkAttrApplicability(ctx, {func_node.m_type.get()}, semantic::AttrCarrier::ReturnType);
    const AstNodeAttr* type_attr = func_node.m_type->as_attr();
    if (type_attr == nullptr) {
        return;
    }
    const AttrPool& attrs = ctx.attrs();
    const auto reject = [&](std::string_view attr_name) {
        const auto id = attrs.lookup(attr_name);
        if (!id.has_value() || !type_attr->has_attr(*id)) {
            return;
        }
        ctx.diag().report(Severity::Error, type_attr->range(),
                          "attribute '{}' is not supported on a function return type (qualifiers apply to variable/parameter declarations only)", attr_name);
    };
    reject(attr::Deleter);
    reject(attr::Lifetime);
    reject(attr::Pin);
    reject(attr::Thread);
}

void checkReturnRefMarkers(Context& ctx, const FuncDecl& func_node) {
    if (!func_node.m_type) {
        return;
    }
    const auto kind = refKindOfTypeNode(func_node.m_type.get());
    if (!kind.has_value() || !hasShortRefMarker(*kind)) {
        return;
    }
    ctx.diag().report(Severity::Error, func_node.m_type->range(),
                      "short reference markers are not allowed in a function return type; use the explicit attribute @[reftype(\"...\")]");
}

bool validateOperatorForm(Context& ctx, const FuncDecl& func_node, bool in_type_body, bool inside_function) {
    if (!func_node.m_isOperator || in_type_body) {
        return true;
    }
    if (inside_function) {
        ctx.diag().report(Severity::Error, func_node.range(), "a free operator must be declared at module scope");
        return false;
    }
    return validateOperatorDecl(ctx, func_node, /*isMember=*/false);
}

bool validateTemplateParamsUsed(const TypeResolution& types, TypeSystem& reg, Context& ctx, const FuncDecl& func_node, TypeId func_type) {
    if (!func_node.m_templateParams.has_value()) {
        return true;
    }
    std::vector<TypeId> used_params;
    collectTemplateParams(reg, func_type, used_params);
    bool ok = true;
    forEachArgParam(func_node.m_templateParams, [&](const ArgNode& binder, std::size_t) {
        if (!ok) {
            return;
        }
        // Единый путь: TypeId параметра с границей `T:Bound` (как в сигнатуре/scope).
        const TypeId param_id = templateParamTypeId(types, reg, binder, INVALID_TYPE_ID, 0, 0);
        if (std::find(used_params.begin(), used_params.end(), param_id) != used_params.end()) {
            return;
        }
        ctx.diag().report(Severity::Error, binder.range(), "template parameter '{}' is not used in the signature", binder.text());
        ok = false;
    });
    return ok;
}

bool validateFreeOperatorOperand(Context& ctx, const FuncDecl& func_node, TypeId func_type) {
    if (!func_node.m_isOperator) {
        return true;
    }
    if (!operatorHasUserOperand(ctx.types(), func_type)) {
        ctx.diag().report(Severity::Error, func_node.range(), "free operator '{}' must have at least one parameter of a user-defined type",
                          std::string_view{func_node.text()});
        return false;
    }
    // Модуль входит в идентичность, поэтому один и тот же operator для одного типа мог бы быть
    // объявлен в разных модулях; у operator-функции нет синтаксиса квалификации. Правило (как ADL
    // в C++/D): свободный оператор живёт в модуле типа одного из операндов — тогда у клиента
    // ровно один кандидат (иначе — неоднозначность без способа её разрешить).
    if (func_node.module.isValid()) {
        const auto* sig = ctx.readTypes().store().getTypeDataAs<FunctionTypeData>(func_type);
        bool same_module = false;
        if (sig != nullptr) {
            for (const TypeId param : sig->paramTypes) {
                // Граница типового параметра — языковой «владелец» оператора: его модуль.
                const TypeId operandType = ctx.readTypes().store().desugaredTypeId(boundViewOf(ctx.readTypes(), param));
                if (operandType != INVALID_TYPE_ID && ctx.readTypes().store().moduleOf(operandType) == func_node.module) {
                    same_module = true;
                    break;
                }
            }
        }
        if (!same_module) {
            ctx.diag().report(Severity::Error, func_node.range(),
                              "free operator '{}' must be declared in the module of one of its parameter types (module isolation)",
                              std::string_view{func_node.text()});
            return false;
        }
    }
    return true;
}

bool validateBoolConversionDecl(Context& ctx, const FuncDecl& func_node, bool isMember) {
    if (func_node.text() != op::boolConversionFunctionName()) {
        return true;
    }
    if (!isMember) {
        ctx.diag().report(Severity::Error, func_node.range(), "the boolean conversion '_bool_' must be declared as a member of a type");
        return false;
    }
    const std::size_t params = func_node.m_params ? func_node.m_params->size() : 0;
    if (params != 0) {
        ctx.diag().report(Severity::Error, func_node.range(), "boolean conversion '_bool_' takes no parameters, got {}", params);
        return false;
    }
    if (!func_node.m_type) {
        ctx.diag().report(Severity::Error, func_node.range(), "boolean conversion '_bool_' must declare the return type ':Bool'");
        return false;
    }
    return true;
}

PackParamInfo collectPackParams(const FuncDecl& func_node) {
    // Единый экстрактор binder-контекста объявления: pack-вид уже вычислен в bindersOf.
    PackParamInfo info;
    for (const TemplateBinder& binder : bindersOf(func_node)) {
        if (!binder.isPack) {
            continue;
        }
        ++info.count;
        info.names.insert(binder.name);
    }
    return info;
}

bool validatePackDeclCount(Context& ctx, const FuncDecl& func_node, const PackParamInfo& pack_info) {
    if (pack_info.count > 1) {
        ctx.diag().report(Severity::Error, func_node.range(), "multiple type parameter packs are not supported (pack zipping is not implemented)");
        return false;
    }
    if (pack_info.count == 0) {
        return true;
    }
    bool has_variadic = false;
    forEachArgParam(func_node.m_params, [&](const ArgNode& arg, std::size_t) {
        if (has_variadic || !isVariadicParamMarker(&arg)) {
            return;
        }
        has_variadic = true;
        ctx.diag().report(Severity::Error, arg.range(), "C-style variadic '...' cannot be combined with a type parameter pack");
    });
    return !has_variadic;
}

bool validatePackSlotShape(Context& ctx, const FuncDecl& func_node, const PackParamInfo& pack_info) {
    const std::size_t nparams = func_node.m_params.has_value() ? func_node.m_params->size() : 0;
    std::size_t pack_slots = 0;
    bool invalid = false;
    forEachArgParam(func_node.m_params, [&](const ArgNode& arg, std::size_t index) {
        if (invalid || !arg.isTypePack) {
            return;
        }
        // Только ПОСЛЕДНИЙ слот может быть pack-ом - поэтому больше одного слота не бывает:
        // любой предыдущий отвергается здесь же.
        ++pack_slots;
        if (index + 1 != nparams) {
            invalid = true;
            ctx.diag().report(Severity::Error, arg.range(), "type parameter pack must be the last parameter (non-trailing packs are not implemented)");
            return;
        }
        if (pack_info.count == 0) {
            invalid = true;
            ctx.diag().report(Severity::Error, arg.range(), "function parameter pack '{}' requires a template parameter declared as '<T...>'", arg.text());
        }
    });
    if (invalid) {
        return false;
    }
    if (pack_info.count == 1 && pack_slots == 0) {
        const std::string pack_name = *pack_info.names.begin();
        ctx.diag().report(Severity::Error, func_node.range(), "type parameter pack '{}' must be used as a trailing function parameter pack ('xs: {}...')",
                          pack_name, pack_name);
        return false;
    }
    return true;
}

namespace {

/// Контекст проверки позиции pack-параметра.
enum class PackUsageMode {
    ReturnType,       ///< возврат: pack допустим только внутри спискового контекста
    NonPackParameter, ///< обычный параметр: pack запрещён в любой позиции
};

/// Проверка позиции pack-параметра при обходе типа. Списковость позиции определяется ВИДОМ
/// РОДИТЕЛЯ (аргументы шаблона), а не отдельным полем: перечень type-полей задан единственным
/// исчерпывающим обходчиком types/type_traversal.hpp.
class PackUsageChecker {
  public:
    PackUsageChecker(const TypeReadModel& reg, const PackParamInfo& pack_info, PackUsageMode mode, DiagnosticEngine& diag, MapperRange range)
    : m_reg(reg)
    , m_pack_info(pack_info)
    , m_mode(mode)
    , m_diag(diag)
    , m_range(range) {}

    [[nodiscard]] bool check(TypeId type) { return visit(type, /*list_context=*/false); }

  private:
    /// Аргументы шаблона - списковая позиция (pack раскрывается); остальные type-поля одиночные.
    [[nodiscard]] bool isListParent(TypeId type) const {
        if (m_reg.store().isNativeTemplateType(type)) {
            return true;
        }
        return m_reg.store().instanceOf(type).has_value();
    }

    [[nodiscard]] bool visit(TypeId raw, bool list_context);

    const TypeReadModel& m_reg;
    const PackParamInfo& m_pack_info;
    PackUsageMode m_mode;
    DiagnosticEngine& m_diag;
    MapperRange m_range;
    std::unordered_set<TypeId> m_seen;
};

bool PackUsageChecker::visit(TypeId raw, bool list_context) {
    if (raw == INVALID_TYPE_ID) {
        return true;
    }
    const TypeId type = m_reg.store().identityOf(raw, TypeIdentityScope::kCanonical);
    if (!m_seen.insert(type).second) {
        return true;
    }
    if (m_reg.store().isPackExpansionType(type)) {
        // Раскрытие `T...`: паттерн обязан быть типовым параметром, объявленным с '...'.
        const TypeId pattern = m_reg.store().desugaredTypeId(m_reg.store().packExpansionPattern(type));
        if (!m_reg.store().isTemplateParamType(pattern)) {
            m_diag.report(Severity::Error, m_range, "type parameter pack expansion requires a type parameter");
            return false;
        }
        const std::string name{m_reg.store().templateParamName(pattern)};
        if (m_pack_info.names.count(name) == 0) {
            m_diag.report(Severity::Error, m_range, "type parameter '{}' is used as a pack expansion but is not declared with '...'", name);
            return false;
        }
        return true;
    }
    if (m_reg.store().isTemplateParamType(type)) {
        const std::string name{m_reg.store().templateParamName(type)};
        if (m_pack_info.names.count(name) == 0) {
            return true;
        }
        if (m_mode == PackUsageMode::NonPackParameter) {
            m_diag.report(Severity::Error, m_range, "type parameter packs are only allowed as the trailing pack parameter ('xs: T...')");
            return false;
        }
        if (!list_context) {
            m_diag.report(Severity::Error, m_range,
                          "type parameter pack '{}' cannot be used in a single-type position; expand it in a type-argument list (e.g. StdTuple<{}...>)", name,
                          name);
            return false;
        }
        return true;
    }
    const std::optional<TypeData>& data = m_reg.store().getTypeData(type);
    if (!data.has_value()) {
        return true;
    }
    const bool children_in_list = isListParent(type);
    bool ok = true;
    forEachTypeChild(*data, [&](TypeId child) { ok = ok && visit(child, children_in_list); });
    return ok;
}

} // namespace

bool validatePackUsage(Context& ctx, const FuncDecl& func_node, TypeId func_type, const PackParamInfo& pack_info) {
    if (pack_info.count == 0) {
        return true;
    }
    const TypeReadModel types = ctx.readTypes();
    const auto* fn_data = types.store().getTypeDataAs<FunctionTypeData>(func_type);
    // Тип сигнатуры построен buildFuncType до этой проверки: нефункциональный тип невозможен.
    EXPECT(fn_data != nullptr && "pack usage check requires a function-type signature");
    const ArgNode* pack_slot = nullptr;
    forEachArgParam(func_node.m_params, [&](const ArgNode& arg, std::size_t) {
        if (arg.isTypePack) {
            pack_slot = &arg;
        }
    });
    // Форму слота проверил validatePackSlotShape (до buildFuncType): объявленный pack без слота
    // невозможен. Это внутренний инвариант, а не входные данные - fallback не предусмотрен.
    EXPECT(pack_slot != nullptr && "declared type parameter pack must have a trailing parameter slot");
    // Тип pack-слота: одиночный пакетный типовой параметр, возможно применённый через типовой
    // конструктор (zip-паттерн, напр. `AsyncTask<T>...`). В паттерне РОВНО один типовой параметр,
    // и он объявлен как `<T...>`.
    const TypeId pattern = fn_data->paramPackType;
    const TypeId pattern_canonical = pattern == INVALID_TYPE_ID ? INVALID_TYPE_ID : types.store().desugaredTypeId(pattern);
    std::vector<TypeId> pattern_params;
    if (pattern_canonical != INVALID_TYPE_ID) {
        collectTemplateParams(types, pattern_canonical, pattern_params);
    }
    bool pattern_ok = pattern_params.size() == 1;
    if (pattern_ok) {
        const TypeId pattern_param = types.store().desugaredTypeId(pattern_params.front());
        pattern_ok = types.store().isTemplateParamType(pattern_param) &&
                     pack_info.names.count(std::string(types.store().templateParamName(pattern_param))) != 0;
    }
    if (!pattern_ok) {
        ctx.diag().report(Severity::Error, pack_slot->range(),
                          "the type of pack parameter '{}' must use exactly one type parameter declared with '...' (bare 'T...' or a zip pattern such as 'Ctor<T>...')",
                          pack_slot->text());
        return false;
    }
    // Обычные параметры: pack-параметр недопустим (nested pack-паттерны не поддержаны).
    std::size_t slot_index = 0;
    bool ok = true;
    forEachArgParam(func_node.m_params, [&](const ArgNode& arg, std::size_t) {
        if (!ok || isVariadicParamMarker(&arg) || arg.isTypePack || slot_index >= fn_data->paramTypes.size()) {
            return;
        }
        PackUsageChecker checker(types, pack_info, PackUsageMode::NonPackParameter, ctx.diag(), arg.m_type ? arg.m_type->range() : arg.range());
        ok = checker.check(fn_data->paramTypes[slot_index++]);
    });
    if (!ok) {
        return false;
    }
    if (func_node.m_type && fn_data->returnType != INVALID_TYPE_ID) {
        PackUsageChecker checker(types, pack_info, PackUsageMode::ReturnType, ctx.diag(), func_node.m_type->range());
        if (!checker.check(fn_data->returnType)) {
            return false;
        }
    }
    return true;
}

bool validateCoroutineReturn(AnalysisContext& actx, const FuncDecl& func_node, TypeId func_type) {
    // Frame-тип проверяется по метке типа (`@[coroutine]`); протокол promise компилятору не известен.
    if (!func_node.has_attr(actx.ctx().attrs(), attr::Coroutine)) {
        return true;
    }
    const auto* signature = actx.ctx().readTypes().store().getTypeDataAs<FunctionTypeData>(func_type);
    EXPECT(signature != nullptr && "validateCoroutineReturn: function type data must exist for a built signature");
    const TypeId returnType = signature->returnType;
    if (returnType != INVALID_TYPE_ID && actx.registry().isCoroutineFrameType(returnType)) {
        return true;
    }
    actx.ctx().diag().report(Severity::Error, func_node.range(),
                             "coroutine function '{}' must return a coroutine frame type (a type marked @[coroutine], e.g. "
                             "AsyncTask<T>): the declared return type is emitted as the C++ coroutine return type",
                             func_node.text());
    return false;
}

} // namespace trust::semantic
