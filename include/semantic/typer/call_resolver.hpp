#pragma once

// Единый конвейер разрешения вызова ([call.single-resolver]/[call.single-entity-and-axes]): кандидаты (CallCandidate — все факты одного
// кандидата в одной записи, [fact.no-ordinal-coupling]) → привязка аргументов (bind named/default как стадия) → один
// билдер `OverloadCandidate` → единственный выбор (`types/call::resolveCall`) → один маппинг
// `OverloadResolution::Failure → диагностика` → единый формирователь фактов `CallResolution`.
// Второго входа/резолвера вызова нет.

#include "semantic/typer/bound_extensions.hpp"
#include "semantic/typer/call_binding.hpp"
#include "semantic/typer/extension_lookup.hpp"
#include "semantic/typer/overload_call.hpp"
#include "semantic/typer/template_param.hpp"
#include "semantic/diag.hpp"
#include "ast/ident_name.hpp"
#include "ast/nodes/expr_nodes.hpp"
#include "ast/value_slots.hpp"
#include "symbols/symbol_table.hpp"
#include "types/call.hpp"
#include "types/call/method_signatures.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"
#include "utils/strings.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace trust {

/// Позиционные аргументы сайта вызова (кандидаты разделяют один список; `raw` — для стадии binding).
struct CallArgs {
    const std::vector<AstNodePtr>* raw = nullptr;
    std::vector<CallArgSite> args;
};

/// Позиционные аргументы по готовым типам (операторные/синтетические формы без узлов).
[[nodiscard]] inline CallArgs positionalCallArgs(std::span<const TypeId> argTypes) {
    CallArgs out;
    out.args.reserve(argTypes.size());
    for (const TypeId type : argTypes) {
        out.args.push_back(CallArgSite{type, nullptr, INVALID_TYPE_ID});
    }
    return out;
}

/// Неявный объект member-вызова (`owner` — объявивший владелец из `MethodRef`, `receiverType` —
/// фактический/поверхностный тип получателя). Номинальный Record — объявивший класс (derived→base
/// как C++ implicit object parameter); структурный builtin-контейнер / native-template-маркер /
/// отсутствие владельца (`owner` INVALID) — поверхность получателя точно.
[[nodiscard]] inline ImplicitObject methodImplicitObject(const TypeReadModel& reg, TypeId owner, TypeId receiverType) {
    ImplicitObject io;
    io.receiver = receiverType;
    if (owner == INVALID_TYPE_ID) {
        io.parameter = receiverType;
        return io;
    }
    const TypeId ownerCanon = reg.store().desugaredTypeId(owner);
    io.parameter = (ownerCanon != INVALID_TYPE_ID && reg.store().isRecordType(ownerCanon)) ? owner : receiverType;
    return io;
}

/// Один кандидат вызова: сигнатура, метаданные параметров, идентичность, форма, владелец и
/// уровень предпочтения — в ОДНОЙ записи ([fact.no-ordinal-coupling]: без параллельных контейнеров).
struct CallCandidate {
    TypeId signature = INVALID_TYPE_ID;
    DeclId decl{}; ///< идентичность объявления кандидата ([call.single-entity-and-axes]); метаданные параметров читаются по нему из `CallableRegistry`
    CallAxes axes = directFunctionAxes(); ///< ортогональные оси формы выбранного кандидата ([call.single-entity-and-axes])
    TypeId methodOwner = INVALID_TYPE_ID; ///< владелец member-объявления (делегат на базе)
    OverloadPreference preference = OverloadPreference::kNormal;
    ImplicitObject implicitObject; ///< неявный объект member-формы (ранжирование; НЕ bound-слот)
    bool templateAware = false;
    /// Политика арности формы для кандидата БЕЗ binding-стадии: форма допускает меньше явных
    /// аргументов, чем объявлено (`requiredCount` — минимум явных). Владелец — вызов значения
    /// функционального типа с немедленной inline-лямбдой (её defaults доступны без binding).
    /// По умолчанию — полная арность сигнатуры.
    bool allowDefaults = false;
    std::size_t requiredCount = 0;
    /// Невладеющий указатель на аргументы сайта; ОБЯЗАН переживать вызов `resolveCallSite` (набор
    /// кандидатов собирается и потребляется синхронно; nullptr — использовать `site.args()`).
    const CallArgs* args = nullptr;
};

/// Единый набор кандидатов сайта вызова.
struct CallCandidateSet {
    std::vector<CallCandidate> entries;

    [[nodiscard]] bool empty() const noexcept { return entries.empty(); }
};

/// Операторная форма диагностики: символ/операнды для оператор-специфичных сообщений.
struct OperatorFailureInfo {
    std::string_view symbol;
    std::span<const TypeId> operands;
    TypeId receiver = INVALID_TYPE_ID;
};

/// Результат разрешения: выбранный кандидат и производные факты (одно формирование CallResolution).
/// Поля сайта вызова задаются ЕДИНЫМ builder'ом `makeCallSite` ([fact.single-derivation]): прямые присваивания полей
/// невозможны (приватные поля + чтение через аксессоры), поэтому `charSites`/аргументы не теряются
/// в формах, где сайт собирается из готовых `CallArgs`.
struct CallSiteSpec {
    MapperRange range{};
    CallSubject subject;
    TypeId expectedReturn = INVALID_TYPE_ID;
    const OperatorFailureInfo* operatorInfo = nullptr;
    bool bindArguments = false;
    bool emitDiagnostics = true;
    /// Явное число аргументов для диагностики (0 — выводится из аргументов сайта).
    std::size_t diagnosticArgCount = 0;
};

/// Сайт вызова: общие факты разрешения (что/где/целевой тип/список аргументов диагностики).
/// Builder-only ([fact.single-derivation]): мутирующая сборка — только `makeCallSite`; потребители читают аксессорами.
class CallSite {
  public:
    [[nodiscard]] MapperRange range() const noexcept { return m_range; }
    [[nodiscard]] const CallSubject& subject() const noexcept { return m_subject; }
    [[nodiscard]] TypeId expectedReturn() const noexcept { return m_expectedReturn; }
    [[nodiscard]] const OperatorFailureInfo* operatorInfo() const noexcept { return m_operatorInfo; }
    [[nodiscard]] bool bindArguments() const noexcept { return m_bindArguments; }
    [[nodiscard]] bool emitDiagnostics() const noexcept { return m_emitDiagnostics; }
    [[nodiscard]] const std::vector<CharLiteralArgSite>& charSites() const noexcept { return m_charSites; }
    [[nodiscard]] const CallArgs& args() const noexcept { return m_args; }
    /// Число синтаксических аргументов сайта (сырые позиции при bind-режиме либо готовые записи;
    /// явное значение из спецификации — для диагностик по сохранённым фактам без пересборки аргументов).
    [[nodiscard]] std::size_t argCount() const noexcept {
        return m_argCount != 0 ? m_argCount : (m_args.raw != nullptr ? m_args.raw->size() : m_args.args.size());
    }

  private:
    friend CallSite makeCallSite(CallSiteSpec spec, CallArgs args, std::vector<CharLiteralArgSite> charSites);

    MapperRange m_range;
    CallSubject m_subject;
    TypeId m_expectedReturn = INVALID_TYPE_ID;
    const OperatorFailureInfo* m_operatorInfo = nullptr;
    bool m_bindArguments = false;  ///< выполнять стадию binding (named/default/арность) по `raw`
    bool m_emitDiagnostics = true; ///< false — тихий режим (планировщик [call.runtime-dispatch] диагностирует сам)
    std::size_t m_argCount = 0;    ///< явное число аргументов для диагностики (0 — из `m_args`)
    std::vector<CharLiteralArgSite> m_charSites;
    CallArgs m_args;
};

/// ЕДИНЫЙ (низкоуровневый) builder `CallSite` ([fact.single-derivation]): все поля задаются ТОЛЬКО здесь.
[[nodiscard]] inline CallSite makeCallSite(CallSiteSpec spec, CallArgs args, std::vector<CharLiteralArgSite> charSites) {
    CallSite site;
    site.m_range = spec.range;
    site.m_subject = std::move(spec.subject);
    site.m_expectedReturn = spec.expectedReturn;
    site.m_operatorInfo = spec.operatorInfo;
    site.m_bindArguments = spec.bindArguments;
    site.m_emitDiagnostics = spec.emitDiagnostics;
    site.m_argCount = spec.diagnosticArgCount;
    site.m_charSites = std::move(charSites);
    site.m_args = std::move(args);
    return site;
}

/// Builder для сайтов с готовыми `CallArgs` (операторы/типы/closed-dispatch): `charSites`
/// выводятся из записей аргументов единым проектором, поэтому fix-it не теряются независимо от формы вызова.
[[nodiscard]] inline CallSite makeCallSite(CallArgs args, CallSiteSpec spec) {
    std::vector<CharLiteralArgSite> charSites = charLiteralSitesOfCallSites(args.args);
    return makeCallSite(std::move(spec), std::move(args), std::move(charSites));
}

/// Builder для синтаксического списка аргументов: позиционные аргументы + `charSites` + binding-политика.
/// Записи аргументов собираются ОДИН раз (`collectCallArgSites`); char-сайты — проекция этих же записей.
[[nodiscard]] inline CallSite makeCallSite(AnalysisContext& actx, const std::vector<AstNodePtr>& raw, CallSiteSpec spec) {
    CallArgs args;
    std::vector<CharLiteralArgSite> charSites;
    if (spec.bindArguments) {
        args.raw = &raw;
        charSites = callArgCharLiteralSites(actx, raw);
    } else {
        args.args = collectCallArgSites(actx, raw);
        charSites = charLiteralSitesOfCallSites(args.args);
    }
    return makeCallSite(std::move(spec), std::move(args), std::move(charSites));
}

/// Builder для узла вызова (синтаксический список аргументов `CallExpr::m_args`).
[[nodiscard]] inline CallSite makeCallSite(AnalysisContext& actx, const CallExpr& call, CallSiteSpec spec) {
    static const std::vector<AstNodePtr> kEmpty;
    return makeCallSite(actx, call.m_args ? *call.m_args : kEmpty, std::move(spec));
}

/// Единственное ВЛАДЕЮЩЕЕ представление сайта для отложенной диагностики ([fact.owner]): снимок фактов
/// `CallSite` без висячих `string_view`; преобразуется обратно в `CallSite` одной функцией.
struct CallSiteData {
    MapperRange range{};
    CallDiagnosticForm form = CallDiagnosticForm::kFunction;
    std::string name;
    std::string owner;
    CallOwnerStyle ownerStyle = CallOwnerStyle::kOfType;
    std::vector<CharLiteralArgSite> charSites;
    std::size_t argCount = 0;
};

[[nodiscard]] inline CallSiteData snapshotCallSite(const CallSite& site) {
    CallSiteData data;
    data.range = site.range();
    data.form = site.subject().form;
    data.name = std::string(site.subject().name);
    data.owner = std::string(site.subject().owner);
    data.ownerStyle = site.subject().ownerStyle;
    data.charSites = site.charSites();
    data.argCount = site.argCount();
    return data;
}

[[nodiscard]] inline CallSite callSiteOfData(const CallSiteData& data) {
    const CallSubject subject{data.form, data.name, data.owner, data.ownerStyle};
    return makeCallSite(CallSiteSpec{data.range, subject, INVALID_TYPE_ID, nullptr, false, true, data.argCount}, CallArgs{}, data.charSites);
}

struct CallOutcome {
    OverloadResolution resolution;
    CallAxes axes = directFunctionAxes();
    TypeId methodOwner = INVALID_TYPE_ID;
    /// Привязанные аргументы (binding-стадия); `nullopt` — binding не применялся
    /// (отсутствие binding отличается от пустого списка — одна запись, без флага).
    std::optional<std::vector<BoundArgument>> boundBinding;
    std::vector<TypeId> templateArguments;
    /// Типизированная причина отказа binding-стадии ([call.single-entity-and-axes]: без готового текста в пути вызова).
    ArgumentBindingFailure bindingFailure;
    std::size_t candidateCount = 0;

    [[nodiscard]] bool chosen() const noexcept { return resolution.chosen != INVALID_TYPE_ID; }
    [[nodiscard]] bool resolved() const noexcept { return resolution.chosen != INVALID_TYPE_ID && resolution.effectiveSig != INVALID_TYPE_ID; }
    [[nodiscard]] TypeId effectiveSignature() const noexcept { return resolution.effectiveSig; }
    /// Идентичность выбранной сущности — производная от единственного владельца
    /// `resolution.chosenIdentity` ([fact.owner]): отдельного поля нет.
    [[nodiscard]] DeclId decl() const noexcept { return resolution.chosenIdentity; }
    [[nodiscard]] bool hasBoundArguments() const noexcept { return boundBinding.has_value(); }
    [[nodiscard]] bool anyCandidateBuilt() const noexcept { return candidateCount > 0; }
};

/// Единый результат выбора единственного кандидата (вырожденный набор: ellipsis/одиночная
/// сигнатура/native single/вызов значения): одна точка заполнения `CallOutcome` ([fact.owner]/[fact.single-derivation]) вместо
/// ручной сборки в точках вызова (идентичность/сигнатура/форма/владелец задаются вместе).
/// ⚠ Выбор — единым алгоритмом `resolveCall` над набором из ОДНОГО кандидата ([call.single-resolver]:
/// одна сигнатура — вырожденный случай того же алгоритма, а не отдельный путь): аргументы набора —
/// объявленные параметры сигнатуры (exact-совпадение с собственным параметром), поэтому
/// `OverloadResolution` — произведение алгоритма, а не второе хранилище результата. `effectiveSignature`
/// уже объявленная/инстанцированная сигнатура: кандидат не требует шаблонной унификации (`templateAware == false`).
[[nodiscard]] inline CallOutcome makeSoleOutcome(TypeSystem& reg, DeclId decl, TypeId effectiveSignature, CallAxes axes = directFunctionAxes(),
                                                 TypeId methodOwner = INVALID_TYPE_ID) {
    // Инварианты вырожденного набора: идентичность/оси заданы валидно ([call.single-entity-and-axes]),
    // сигнатура — интернированный функциональный тип (иначе вырожденный кандидат нежизнеспособен).
    EXPECT(decl.isValid() && "makeSoleOutcome: sole candidate must carry DeclId ([call.single-entity-and-axes])");
    EXPECT(isValidCallAxes(axes) && "makeSoleOutcome: invalid call axes combination ([call.single-entity-and-axes])");
    const TypeId sig = getUnqualifiedType(effectiveSignature);
    EXPECT(sig != INVALID_TYPE_ID && "makeSoleOutcome: sole candidate must carry an effective signature");
    const TypeReadModel& read = reg.read();
    const auto* fd = candidateFunctionType(read, sig);
    OverloadCandidate candidate;
    candidate.declaredSig = sig;
    candidate.identity = decl;
    candidate.templateAware = false;
    candidate.allowDefaults = false;
    if (fd != nullptr) {
        candidate.requiredCount = fd->paramTypes.size();
        candidate.arguments.reserve(fd->paramTypes.size());
        for (const TypeId parameter : fd->paramTypes) {
            candidate.arguments.push_back(OverloadArgument{parameter, INVALID_TYPE_ID, true});
        }
    }
    // Провайдер свободных расширений не участвует: вырожденный кандидат не template-aware
    // (границы типовых параметров проверяются только шаблонной унификацией — её здесь нет).
    const std::array<OverloadCandidate, 1> candidates{candidate};
    CallOutcome out;
    out.resolution = resolveCall(TypeWriteContext{read, reg.interner()}, candidates, BoundFreeExtensionProvider{});
    EXPECT(out.resolution.chosen != INVALID_TYPE_ID && out.resolution.effectiveSig != INVALID_TYPE_ID &&
           "makeSoleOutcome: sole candidate must be viable by the unified selection algorithm ([call.single-resolver])");
    out.axes = axes;
    out.methodOwner = methodOwner;
    out.candidateCount = 1;
    return out;
}

/// Единый проектор типовых аргументов вызова из привязок унификации (порядок объявления
/// шаблона; fallback — по типовым параметрам выбранной сигнатуры, если узел объявления недоступен).
[[nodiscard]] inline std::vector<TypeId> resolvedTemplateArguments(AnalysisContext& actx, DeclId decl, TypeId chosenSignature,
                                                                   const TemplateBindings& bindings) {
    std::vector<TypeId> templateArgs;
    if (bindings.empty()) {
        return templateArgs;
    }
    const AstNodeBase* declNode = decl.isValid() ? actx.ctx().declNodes().find(decl) : nullptr;
    if (declNode != nullptr && declNode->is<FuncDecl>()) {
        semantic::appendResolvedTemplateArgs(actx.types(), actx.registry(), *declNode->as<FuncDecl>(), bindings, templateArgs);
        return templateArgs;
    }
    std::vector<TypeId> tparams;
    collectTemplateParams(actx.registry().read(), chosenSignature, tparams);
    for (const TypeId p : tparams) {
        for (const TemplateBinding& binding : bindings) {
            if (binding.param != p) {
                continue;
            }
            if (binding.isPack) {
                templateArgs.insert(templateArgs.end(), binding.types.begin(), binding.types.end());
            } else if (!binding.types.empty()) {
                templateArgs.push_back(binding.types.front());
            }
            break;
        }
    }
    return templateArgs;
}

/// ЕДИНЫЙ предикат «кандидат требует шаблонной унификации» ([fact.single-derivation]/[call.single-resolver]): типовые параметры
/// сигнатуры, требующие вывода с учётом получателя, ЛИБО шаблонные binders объявления.
[[nodiscard]] inline bool callableCandidateIsTemplateAware(const TypeReadModel& reg, const CallableRegistry& callables, TypeId signature, TypeId receiverType,
                                                           CallableId id) {
    if (!templateParamsNeedingDeduction(reg, signature, receiverType).empty()) {
        return true;
    }
    const CallableOverload* record = id.isValid() ? callables.find(id) : nullptr;
    return record != nullptr && !record->binders.empty();
}

// --- Провайдеры кандидатов (единая абстракция сбора записей из владельцев, [fact.owner]) -----------------

namespace call_resolver_detail {

/// ЕДИНЫЙ билдер набора кандидатов ([fact.no-ordinal-coupling]): одна запись на позицию набора; `fill` заполняет
/// перегрузочно-зависимые поля (сигнатура, параметры, `DeclId`, владелец, предпочтение, template-aware).
template <typename Fill>
[[nodiscard]] inline CallCandidateSet buildCallCandidates(std::size_t count, CallAxes axes, const CallArgs* args, Fill&& fill) {
    CallCandidateSet out;
    out.entries.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        CallCandidate c;
        c.axes = axes;
        c.args = args;
        fill(c, i);
        out.entries.push_back(std::move(c));
    }
    return out;
}

} // namespace call_resolver_detail

[[nodiscard]] inline CallCandidateSet callCandidatesFromSignatures(std::span<const TypeId> sigs, bool templateAware = false, const CallArgs* args = nullptr) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), directFunctionAxes(), args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.templateAware = templateAware;
    });
}

/// Кандидаты свободной/статической функции из символа (сигнатуры, параметры, DeclId — из владельца).
/// `methodOwner` — владелец статического члена (INVALID — свободная функция). Признак template-aware
/// вычисляется ПРЕДИКАТОМ по кандидату (единый `callableCandidateIsTemplateAware`), не по форме вызова:
/// набор сигнатур может смешивать шаблонные и не-шаблонные перегрузки ([fact.single-derivation]).
template <typename TemplateAwareOf>
[[nodiscard]] inline CallCandidateSet symbolCallCandidates(const Symbol& sym, std::span<const TypeId> sigs, TemplateAwareOf&& templateAwareOf,
                                                           CallAxes axes = directFunctionAxes(), const CallArgs* args = nullptr,
                                                           TypeId methodOwner = INVALID_TYPE_ID) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), axes, args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.decl = i < sym.overloads.size() ? sym.overloads[i] : DeclId{};
        c.methodOwner = methodOwner;
        c.templateAware = templateAwareOf(sigs[i], i);
    });
}

/// Единый сборщик кандидатов символа: template-aware по ЕДИНОМУ предикату кандидата (без скалярного
/// флага от точки вызова — иначе признак зависел бы от синтаксиса вызова).
[[nodiscard]] inline CallCandidateSet symbolCallCandidates(const TypeReadModel& reg, const CallableRegistry& callables, const Symbol& sym,
                                                           std::span<const TypeId> sigs, CallAxes axes = directFunctionAxes(), const CallArgs* args = nullptr,
                                                           TypeId methodOwner = INVALID_TYPE_ID) {
    return symbolCallCandidates(
        sym, sigs,
        [&](TypeId sig, std::size_t i) {
            return i < sym.overloads.size() && callableCandidateIsTemplateAware(reg, callables, sig, INVALID_TYPE_ID, sym.overloads[i]);
        },
        axes, args, methodOwner);
}

/// Кандидаты-методы из `MethodRef`: сигнатура/параметры/DeclId/владелец per-record.
template <typename TemplateAwareOf>
[[nodiscard]] inline CallCandidateSet methodCallCandidates(const MethodRef& info, std::span<const TypeId> sigs, TemplateAwareOf&& templateAwareOf,
                                                           const CallArgs* args = nullptr, ImplicitObject implicitObject = {},
                                                           CallAxes axes = directFunctionAxes()) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), axes, args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.decl = i < info.entries.size() ? info.entries[i].decl : DeclId{};
        c.methodOwner = info.owner;
        c.implicitObject = implicitObject;
        c.templateAware = templateAwareOf(sigs[i], i);
    });
}

/// Кандидаты-методы из `MethodRef` с ЕДИНЫМ предикатом template-aware ([fact.single-derivation]):
/// без повтора лямбды в точках вызова (симметрично `symbolCallCandidates(reg, callables, ...)`).
[[nodiscard]] inline CallCandidateSet methodCallCandidates(const TypeReadModel& reg, const CallableRegistry& callables, const MethodRef& info,
                                                           std::span<const TypeId> sigs, TypeId receiverType, const CallArgs* args = nullptr,
                                                           ImplicitObject implicitObject = {}, CallAxes axes = directFunctionAxes()) {
    return methodCallCandidates(
        info, sigs,
        [&](TypeId sig, std::size_t i) {
            return i < info.entries.size() && callableCandidateIsTemplateAware(reg, callables, sig, receiverType, info.entries[i].decl);
        },
        args, implicitObject, axes);
}

/// Кандидаты free-extension ([call.single-resolver]): syntax=dot, calleeKind=function; `kSupersede` — из записи объявления.
template <typename TemplateAwareOf>
[[nodiscard]] inline CallCandidateSet extensionCallCandidates(const ExtensionCandidateSet& set, TemplateAwareOf&& templateAwareOf,
                                                              const CallArgs* args = nullptr) {
    return call_resolver_detail::buildCallCandidates(set.entries.size(), dotFunctionAxes(), args, [&](CallCandidate& c, std::size_t i) {
        const ExtensionCandidate& ec = set.entries[i];
        c.signature = ec.signature;
        c.decl = ec.overload != nullptr ? ec.overload->decl : DeclId{};
        c.preference = (ec.overload != nullptr && ec.overload->isSupersede) ? OverloadPreference::kSupersede : OverloadPreference::kNormal;
        c.templateAware = templateAwareOf(ec.signature, ec);
    });
}

/// Кандидаты free-extension с ЕДИНЫМ предикатом template-aware ([fact.single-derivation]): без повтора лямбды в точках вызова.
[[nodiscard]] inline CallCandidateSet extensionCallCandidates(const TypeReadModel& reg, const CallableRegistry& callables, const ExtensionCandidateSet& set,
                                                              const CallArgs* args = nullptr) {
    return extensionCallCandidates(
        set,
        [&](TypeId sig, const ExtensionCandidate& ec) {
            return callableCandidateIsTemplateAware(reg, callables, sig, INVALID_TYPE_ID, ec.overload != nullptr ? ec.overload->decl : DeclId{});
        },
        args);
}

/// Единый набор кандидатов member-формы `x.f(y)` ([call.single-resolver]/[fact.single-derivation]): члены типа ∪ type-scope расширения
/// (`kSupersede` из записи объявления). Один сборщик для всех потребителей (обычный вызов,
/// closed-dispatch); `memberArgs`/`extArgs` — позиции аргументов соответствующей формы.
[[nodiscard]] inline CallCandidateSet memberUnionExtensionCandidates(const TypeReadModel& reg, const MethodRef* methodInfo, std::span<const TypeId> methodSigs,
                                                                     TypeId memberView, ImplicitObject memberIo, CallAxes memberAxes,
                                                                     const CallArgs* memberArgs, const ExtensionCandidateSet& extSet, const CallArgs* extArgs) {
    CallCandidateSet out;
    if (methodInfo != nullptr && !methodSigs.empty() && !methodInfo->entries.empty()) {
        CallCandidateSet memberCands = methodCallCandidates(reg, reg.callables(), *methodInfo, methodSigs, memberView,
                                                            /*args=*/memberArgs, memberIo, memberAxes);
        out.entries.reserve(out.entries.size() + memberCands.entries.size());
        for (CallCandidate& c : memberCands.entries) {
            out.entries.push_back(std::move(c));
        }
    }
    if (!extSet.entries.empty()) {
        CallCandidateSet extCands = extensionCallCandidates(reg, reg.callables(), extSet, extArgs);
        out.entries.reserve(out.entries.size() + extCands.entries.size());
        for (CallCandidate& c : extCands.entries) {
            out.entries.push_back(std::move(c));
        }
    }
    return out;
}

/// ЕДИНЫЙ маппинг `OverloadResolution::Failure → диагностика` для всех форм вызова ([call.single-resolver]/[fact.single-derivation]).
void reportCallFailure(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const CallCandidate> candidates,
                       const ArgumentBindingFailure& bindingFailure = {});

/// Тот же маппинг по готовому списку сигнатур кандидатов (без CallCandidate-записей): форма хранит
/// только сигнатуры своих кандидатов (конструкторы) — пересборка записей не требуется ([fact.single-derivation]).
void reportCallFailureForSignatures(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const TypeId> sigs,
                                    const ArgumentBindingFailure& bindingFailure = {});

/// Политика записи аргументных фактов `CallResolution`, выведенная из выбранной сущности
/// (`Callable`) и результата конвейера ([call.single-entity-and-axes]): типовые аргументы пишутся для шаблонной
/// сущности; явные типовые аргументы требуются native-импорту/шаблонной сущности при
/// привязке из цели; `nativeOverloadResolved` — выбор среди нескольких сигнатур без
/// собственных типовых параметров (C++-дедукция не применяется).
struct CallResolutionFactsPolicy {
    bool writeTemplateArguments = false;
    bool explicitTemplateArgsRequiredOnTargetDirected = false;
    bool nativeOverloadResolved = false;
};

[[nodiscard]] CallResolutionFactsPolicy callResolutionFactPolicy(const TypeReadModel& reg, const CallOutcome& out);
/// ЕДИНЫЙ формирователь фактов `CallResolution` по результату конвейера ([fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]).
void writeCallResolutionFacts(CallResolution& resolution, const CallOutcome& out, const CallResolutionFactsPolicy& policy);

/// Производные факты применённого к узлу результата разрешения: эффективная сигнатура и тип возврата.
struct FinalizedCall {
    TypeId effectiveSignature{INVALID_TYPE_ID};
    TypeId returnType{INVALID_TYPE_ID};
};

/// Перепривязка `IdentName::resolvedDecl`/`moduleRef` именуемой формы callee к выбранному
/// объявлению ([call.single-entity-and-axes]); не именуемая форма — no-op.
void bindResolvedCalleeIdent(AnalysisContext& actx, CallExpr& call, DeclId decl, const AstNodeBase* declNodeHint = nullptr);

/// ЕДИНЫЙ финиш разрешённого вызова на узле-носителе `CallSelection`/`CallResolution`
/// (`CallExpr`/`Binary`/`DictLiteralNode`, [fact.owner]/[fact.single-derivation]/[call.single-entity-and-axes]): запись `CallSelection` (форма и владелец —
/// из результата конвейера: единственный источник), аргументных фактов `CallResolution`, привязка
/// `IdentName::resolvedDecl` (для именуемой формы callee) и возврат типа результата по эффективной
/// сигнатуре. Инвариант «resolved ⇒ `decl` валиден» проверяется `EXPECT`; нерезолвленный `out` — no-op.
template <typename Node>
inline FinalizedCall finalizeResolvedCall(AnalysisContext& actx, Node& node, const CallOutcome& out, const AstNodeBase* declNodeHint = nullptr) {
    FinalizedCall result;
    if (!out.resolved()) {
        return result;
    }
    const TypeId effective = out.effectiveSignature();
    const DeclId chosen = out.decl();
    EXPECT(chosen.isValid() && "finalizeResolvedCall: resolved call must carry a DeclId ([call.single-entity-and-axes])");
    if (!chosen.isValid()) {
        return result;
    }
    applyCallSelection(node, chosen, effective, out.axes, out.methodOwner);
    if constexpr (std::is_same_v<Node, CallExpr>) {
        if (out.axes.calleeKind == CallCalleeKind::kFunction || out.axes.calleeKind == CallCalleeKind::kConstructor) {
            bindResolvedCalleeIdent(actx, node, chosen, declNodeHint);
        }
    }
    const TypeReadModel& reg = actx.registry().read();
    writeCallResolutionFacts(node.callResolution, out, callResolutionFactPolicy(reg, out));
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(effective);
    EXPECT(fd != nullptr && "finalizeResolvedCall: effective signature must be a function type");
    result.effectiveSignature = effective;
    result.returnType = fd != nullptr ? fd->returnType : INVALID_TYPE_ID;
    return result;
}

/// Спецификация единого финиша разрешённого вызова ([fact.identity]): подсказка узла-объявления для перепривязки
/// `IdentName::resolvedDecl`, запись bound-аргументов (если binding не применялся) и проверка
/// привязки не-const нативной ссылки по выбранной сигнатуре.
struct CallFinishingSpec {
    const AstNodeBase* declNodeHint = nullptr;
    /// Применённые bound-аргументы: `engaged` означает «binding применён» (в т.ч. пустой список —
    /// для формы с явным получателем), `nullopt` — binding не выполнялся.
    std::optional<std::vector<BoundArgument>> boundBinding;
    bool checkNativeRefs = true;
};

/// ЕДИНАЯ финализация разрешённого вызова на любом узле-носителе `CallSelection`/`CallResolution`
/// ([fact.identity]/[call.single-entity-and-axes]): `finalizeResolvedCall` + запись bound-аргументов + проверка не-const нативной ссылки.
/// `finalizeResolvedCall` остаётся низкоуровневым писателем фактов; формы идут через этот вход.
template <typename Node>
inline FinalizedCall finalizeCallSite(AnalysisContext& actx, Node& node, const CallOutcome& out, CallFinishingSpec spec = {}) {
    FinalizedCall finalized = finalizeResolvedCall(actx, node, out, spec.declNodeHint);
    if (finalized.effectiveSignature == INVALID_TYPE_ID) {
        return finalized;
    }
    if (!out.hasBoundArguments() && spec.boundBinding.has_value()) {
        node.callResolution.setBoundArguments(std::move(*spec.boundBinding));
    }
    if (spec.checkNativeRefs) {
        checkNonConstNativeRefArguments(actx, node, finalized.effectiveSignature);
    }
    return finalized;
}

/// ЕДИНЫЙ конвейер разрешения вызова: bind-стадия + один билдер + resolveCall + диагностика.
CallOutcome resolveCallSite(AnalysisContext& actx, const CallSite& site, std::span<const CallCandidate> candidates,
                            const BoundFreeExtensionProvider& freeExtensions);

/// Результат bound-разрешения конструктора record/native-класса. Факты выбора — в `outcome`
/// (единственный источник, [fact.owner]); `range`/`what`/`charSites` — сайт для единой диагностики.
struct ResolvedBoundConstructor {
    CallOutcome outcome;
    std::vector<TypeId> candidateSignatures;
    /// Сайт диагностики в единственном владеющем представлении ([fact.owner]): без shadow-копий полей.
    CallSiteData site;

    [[nodiscard]] bool resolved() const noexcept { return outcome.resolved(); }
    [[nodiscard]] TypeId signature() const noexcept { return outcome.effectiveSignature(); }
    [[nodiscard]] DeclId decl() const noexcept { return outcome.decl(); }
    [[nodiscard]] bool ambiguous() const noexcept { return !outcome.resolution.ambiguous.empty(); }
    /// Причина отказа (binding/применимость) — производное от `outcome`, не хранится текстом ([fact.owner]);
    /// false ⟺ разрешён или ambiguous.
    [[nodiscard]] bool hasFailureReason() const noexcept {
        if (outcome.resolved() || ambiguous()) {
            return false;
        }
        return !outcome.anyCandidateBuilt() ? outcome.bindingFailure.failed() : true;
    }
};

/// ЕДИНЫЙ финиш bound-резолвера конструктора: результат конвейера → `ResolvedBoundConstructor`.
/// ЕДИНЫЙ путь разрешения member-формы `x.f(y)` ([call.single-resolver]/[fact.single-derivation]): набор `member ∪ type-scope extension`
/// (один сборщик), definition-site провайдер объединённого набора и один `resolveCallSite`.
/// Общий для обычного вызова метода и рантайм-плана [call.runtime-dispatch] (`closed_dispatch`). `candidateSetEmpty`
/// (out) — набор оказался пуст (диагностика при этом не выдаётся: решение за вызывающим).
[[nodiscard]] inline CallOutcome resolveMemberExtensionCallSite(AnalysisContext& actx, const CallSite& site, const MethodRef* methodInfo,
                                                                std::span<const TypeId> methodSigs, TypeId memberView, ImplicitObject memberIo,
                                                                CallAxes memberAxes, const CallArgs* memberArgs, const ExtensionCandidateSet& extSet,
                                                                const CallArgs* extArgs, bool* candidateSetEmpty = nullptr) {
    const TypeReadModel& reg = actx.registry().read();
    CallCandidateSet candidates = memberUnionExtensionCandidates(reg, methodInfo, methodSigs, memberView, memberIo, memberAxes, memberArgs, extSet, extArgs);
    if (candidates.empty()) {
        if (candidateSetEmpty != nullptr) {
            *candidateSetEmpty = true;
        }
        return {};
    }
    BoundExtensionScope scope = BoundExtensionScope::forMemberAndExtensions(actx, methodInfo, extSet);
    return resolveCallSite(actx, site, candidates.entries, scope.provider());
}

[[nodiscard]] ResolvedBoundConstructor finishConstructorResolution(CallOutcome out, const CallSite& site, std::vector<TypeId> candidateSignatures);

/// ЕДИНЫЙ писатель фактов выбранного конструктора на узел-носитель (`CallExpr`/`DictLiteralNode`, [fact.owner]/[call.single-entity-and-axes]).
template <typename Node>
inline void applyResolvedConstructor(AnalysisContext& actx, Node& node, const ResolvedBoundConstructor& resolved) {
    EXPECT(resolved.decl().isValid() && resolved.signature() != INVALID_TYPE_ID &&
           "applyResolvedConstructor: chosen constructor must carry DeclId and effective signature ([call.single-entity-and-axes])");
    applyCallSelection(node, resolved.decl(), resolved.signature(), constructorCallAxes());
    const TypeReadModel& reg = actx.registry().read();
    writeCallResolutionFacts(node.callResolution, resolved.outcome, callResolutionFactPolicy(reg, resolved.outcome));
}

/// Агрегатная инициализация без объявленного конструктора (named-аргументы → поля): оси выбора
/// `kAggregate` и привязанные аргументы пишутся ОДНИМ writer'ом ([fact.owner]/[call.single-entity-and-axes]).
template <typename Node>
inline void applyAggregateInitialization(Node& node, std::vector<BoundArgument> boundArguments) {
    applyAggregateSelection(node);
    if (!boundArguments.empty()) {
        node.callResolution.setBoundArguments(std::move(boundArguments));
    }
}

/// Единая диагностика неуспеха bound-конструктора (`reportCallFailure`): без повторного разрешения ([fact.single-derivation]).
void reportConstructorFailure(AnalysisContext& actx, const ResolvedBoundConstructor& resolved);

/// ЕДИНЫЙ резолвер конструкторов record/class (через общий конвейер `resolveCallSite`).
[[nodiscard]] ResolvedBoundConstructor resolveRecordConstructorBound(AnalysisContext& actx, TypeId ownerType, const std::vector<AstNodePtr>& rawArgs,
                                                                     MapperRange range, TypeId targetType = INVALID_TYPE_ID,
                                                                     TypeId expectedReturn = INVALID_TYPE_ID);
/// Bound-разрешение конструктора native-класса/шаблона: набор из индекса владельца по `TypeId`.
[[nodiscard]] ResolvedBoundConstructor resolveNativeConstructorBound(AnalysisContext& actx, TypeId target, const std::vector<AstNodePtr>& rawArgs,
                                                                     MapperRange range);

} // namespace trust
