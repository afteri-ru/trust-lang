#pragma once

// Единый конвейер разрешения вызова (R65/R68): кандидаты (CallCandidate — все факты одного
// кандидата в одной записи, R14) → привязка аргументов (bind named/default как стадия) → один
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
#include "ast/value_slots.hpp"
#include "symbols/symbol_table.hpp"
#include "types/call.hpp"
#include "types/type_read.hpp"
#include "types/type_system.hpp"

#include <algorithm>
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

/// Позиционные аргументы из синтаксического списка (единая нормализация `collectCallArgSites`).
[[nodiscard]] inline CallArgs positionalCallArgs(AnalysisContext& actx, const std::vector<AstNodePtr>& raw) {
    CallArgs out;
    out.raw = &raw;
    out.args = collectCallArgSites(actx, raw);
    return out;
}

[[nodiscard]] inline CallArgs positionalCallArgs(AnalysisContext& actx, const CallExpr& call) {
    static const std::vector<AstNodePtr> kEmpty;
    return positionalCallArgs(actx, call.m_args ? *call.m_args : kEmpty);
}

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
/// уровень предпочтения — в ОДНОЙ записи (R14: без параллельных контейнеров).
struct CallCandidate {
    TypeId signature = INVALID_TYPE_ID;
    const CallableParamInfo* params = nullptr; ///< nullptr — native/builtin/синтетика без метаданных
    DeclId decl{};                             ///< идентичность объявления кандидата (R68)
    CallAxes axes{};                           ///< ортогональные оси формы выбранного кандидата (R68)
    TypeId methodOwner = INVALID_TYPE_ID;      ///< владелец member-объявления (делегат на базе)
    OverloadPreference preference = OverloadPreference::kNormal;
    ImplicitObject implicitObject; ///< неявный объект member-формы (ранжирование; НЕ bound-слот)
    bool templateAware = false;
    std::size_t sourceIndex = 0;    ///< индекс в наборе вызывающего (для проекций владельца)
    const CallArgs* args = nullptr; ///< nullptr — использовать `site.args`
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

/// Сайт вызова: общие факты разрешения (что/где/целевой тип/список аргументов диагностики).
struct CallSite {
    MapperRange range;
    std::string what;
    const CallFailureText* failureText = nullptr;
    const OperatorFailureInfo* operatorInfo = nullptr;
    std::vector<CharLiteralArgSite> charSites;
    TypeId expectedReturn = INVALID_TYPE_ID;
    CallArgs args;
    bool bindArguments = false;  ///< выполнять стадию binding (named/default/арность) по `raw`
    bool emitDiagnostics = true; ///< false — тихий режим (планировщик R67 диагностирует сам)
};

/// Результат разрешения: выбранный кандидат и производные факты (одно формирование CallResolution).
/// Единый builder `CallSite` (R2): позиционные аргументы + `charSites` + binding-политика
/// собираются в одном месте; named/default-форма не теряет fix-it-позиции Char/StrChar.
struct CallSiteSpec {
    MapperRange range{};
    std::string what;
    TypeId expectedReturn = INVALID_TYPE_ID;
    const CallFailureText* failureText = nullptr;
    const OperatorFailureInfo* operatorInfo = nullptr;
    bool bindArguments = false;
    bool emitDiagnostics = true;
};

[[nodiscard]] inline CallSite makeCallSite(AnalysisContext& actx, const std::vector<AstNodePtr>& raw, CallSiteSpec spec) {
    CallSite site;
    site.range = spec.range;
    site.what = std::move(spec.what);
    site.expectedReturn = spec.expectedReturn;
    site.failureText = spec.failureText;
    site.operatorInfo = spec.operatorInfo;
    site.bindArguments = spec.bindArguments;
    site.emitDiagnostics = spec.emitDiagnostics;
    site.charSites = callArgCharLiteralSites(actx, raw);
    if (spec.bindArguments) {
        site.args.raw = &raw;
    } else {
        site.args = positionalCallArgs(actx, raw);
    }
    return site;
}

struct CallOutcome {
    OverloadResolution resolution;
    DeclId decl{};
    CallAxes axes{};
    TypeId methodOwner = INVALID_TYPE_ID;
    std::size_t sourceIndex = 0;
    std::vector<BoundArgument> boundArguments;
    std::vector<TypeId> templateArguments;
    std::string bindingError;
    bool hasBoundArguments = false;
    bool anyCandidateBuilt = false;
    std::size_t candidateCount = 0;

    [[nodiscard]] bool chosen() const noexcept { return resolution.chosen != INVALID_TYPE_ID; }
    [[nodiscard]] bool resolved() const noexcept { return resolution.chosen != INVALID_TYPE_ID && resolution.effectiveSig != INVALID_TYPE_ID; }
    [[nodiscard]] TypeId effectiveSignature() const noexcept { return resolution.effectiveSig; }
};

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

/// Признак шаблонной сигнатуры (есть собственные типовые параметры).
[[nodiscard]] inline bool signatureHasTemplateParams(const TypeReadModel& reg, TypeId sig) {
    std::vector<TypeId> tparams;
    collectTemplateParams(reg, sig, tparams);
    return !tparams.empty();
}

/// ЕДИНЫЙ предикат «кандидат требует шаблонной унификации» (R2/R65): типовые параметры
/// сигнатуры, требующие вывода с учётом получателя, ЛИБО шаблонные binders объявления.
[[nodiscard]] inline bool callableCandidateIsTemplateAware(const TypeReadModel& reg, const CallableRegistry& callables, TypeId signature, TypeId receiverType,
                                                           CallableId id) {
    if (!templateParamsNeedingDeduction(reg, signature, receiverType).empty()) {
        return true;
    }
    const CallableOverload* record = id.isValid() ? callables.find(id) : nullptr;
    return record != nullptr && !record->binders.empty();
}

// --- Провайдеры кандидатов (единая абстракция сбора записей из владельцев, R1) -----------------

namespace call_resolver_detail {

/// ЕДИНЫЙ билдер набора кандидатов (R14): одна запись на позицию набора; `fill` заполняет
/// перегрузочно-зависимые поля (сигнатура, параметры, `DeclId`, владелец, предпочтение, template-aware).
template <typename Fill>
[[nodiscard]] inline CallCandidateSet buildCallCandidates(std::size_t count, CallAxes axes, const CallArgs* args, Fill&& fill) {
    CallCandidateSet out;
    out.entries.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        CallCandidate c;
        c.axes = axes;
        c.sourceIndex = i;
        c.args = args;
        fill(c, i);
        out.entries.push_back(std::move(c));
    }
    return out;
}

} // namespace call_resolver_detail

[[nodiscard]] inline CallCandidateSet callCandidatesFromSignatures(std::span<const TypeId> sigs, bool templateAware = false, const CallArgs* args = nullptr) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), {}, args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.templateAware = templateAware;
    });
}

/// Кандидаты свободной/статической функции из символа (сигнатуры, параметры, DeclId — из владельца).
/// `methodOwner` — владелец статического члена (INVALID — свободная функция).
[[nodiscard]] inline CallCandidateSet symbolCallCandidates(const CallableRegistry& callables, const Symbol& sym, std::span<const TypeId> sigs,
                                                           bool templateAware, CallAxes axes = {}, const CallArgs* args = nullptr,
                                                           TypeId methodOwner = INVALID_TYPE_ID) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), axes, args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.params = i < sym.overloads.size() ? overloadParamInfoAt(callables, sym, i) : nullptr;
        c.decl = i < sym.overloads.size() ? sym.overloads[i] : DeclId{};
        c.methodOwner = methodOwner;
        c.templateAware = templateAware;
    });
}

/// Кандидаты-методы из `MethodRef`: сигнатура/параметры/DeclId/владелец per-record.
template <typename TemplateAwareOf>
[[nodiscard]] inline CallCandidateSet methodCallCandidates(const MethodRef& info, std::span<const TypeId> sigs, TemplateAwareOf&& templateAwareOf,
                                                           const CallArgs* args = nullptr, ImplicitObject implicitObject = {},
                                                           CallAxes axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kFunction}) {
    return call_resolver_detail::buildCallCandidates(sigs.size(), axes, args, [&](CallCandidate& c, std::size_t i) {
        c.signature = sigs[i];
        c.params = methodParamInfoAt(info, i);
        c.decl = i < info.entries.size() ? info.entries[i].decl : DeclId{};
        c.methodOwner = info.owner;
        c.implicitObject = implicitObject;
        c.templateAware = templateAwareOf(sigs[i], i);
    });
}

/// Кандидаты free-extension (R65): syntax=dot, calleeKind=function; `kSupersede` — из записи объявления.
template <typename TemplateAwareOf>
[[nodiscard]] inline CallCandidateSet extensionCallCandidates(const ExtensionCandidateSet& set, TemplateAwareOf&& templateAwareOf,
                                                              const CallArgs* args = nullptr) {
    return call_resolver_detail::buildCallCandidates(
        set.entries.size(), CallAxes{CallSyntax::kDot, CallCalleeKind::kFunction}, args, [&](CallCandidate& c, std::size_t i) {
            const ExtensionCandidate& ec = set.entries[i];
            c.signature = ec.signature;
            c.params = ec.overload != nullptr ? &ec.overload->params : nullptr;
            c.decl = ec.overload != nullptr ? ec.overload->decl : DeclId{};
            c.preference = (ec.overload != nullptr && ec.overload->isSupersede) ? OverloadPreference::kSupersede : OverloadPreference::kNormal;
            c.templateAware = templateAwareOf(ec.signature, ec);
        });
}

/// Единый набор кандидатов member-формы `x.f(y)` (R65/R2): члены типа ∪ type-scope расширения
/// (`kSupersede` из записи объявления). Один сборщик для всех потребителей (обычный вызов,
/// closed-dispatch); `memberArgs`/`extArgs` — позиции аргументов соответствующей формы.
[[nodiscard]] inline CallCandidateSet memberUnionExtensionCandidates(const TypeReadModel& reg, const MethodRef* methodInfo, std::span<const TypeId> methodSigs,
                                                                     TypeId memberView, ImplicitObject memberIo, CallAxes memberAxes,
                                                                     const CallArgs* memberArgs, const ExtensionCandidateSet& extSet, const CallArgs* extArgs) {
    CallCandidateSet out;
    if (methodInfo != nullptr && !methodSigs.empty() && !methodInfo->entries.empty()) {
        CallCandidateSet memberCands = methodCallCandidates(
            *methodInfo, methodSigs,
            [&](TypeId sig, std::size_t i) {
                return i < methodInfo->entries.size() && callableCandidateIsTemplateAware(reg, reg.callables(), sig, memberView, methodInfo->entries[i].decl);
            },
            memberArgs, memberIo, memberAxes);
        out.entries.reserve(out.entries.size() + memberCands.entries.size());
        for (CallCandidate& c : memberCands.entries) {
            out.entries.push_back(std::move(c));
        }
    }
    if (!extSet.entries.empty()) {
        CallCandidateSet extCands = extensionCallCandidates(
            extSet,
            [&](TypeId sig, const ExtensionCandidate& ec) {
                return callableCandidateIsTemplateAware(reg, reg.callables(), sig, INVALID_TYPE_ID, ec.overload != nullptr ? ec.overload->decl : DeclId{});
            },
            extArgs);
        out.entries.reserve(out.entries.size() + extCands.entries.size());
        for (CallCandidate& c : extCands.entries) {
            out.entries.push_back(std::move(c));
        }
    }
    return out;
}

namespace call_resolver_detail {

inline void reportOperatorAmbiguous(AnalysisContext& actx, const OperatorFailureInfo& op, MapperRange range, std::span<const CallCandidate> candidates,
                                    const OverloadResolution& resolution) {
    const TypeReadModel& reg = actx.registry().read();
    const auto ambiguousSig = [&resolution](TypeId sig) {
        return std::find(resolution.ambiguous.begin(), resolution.ambiguous.end(), getUnqualifiedType(sig)) != resolution.ambiguous.end();
    };
    bool memberAmbiguous = false;
    bool freeAmbiguous = false;
    for (const CallCandidate& cand : candidates) {
        if (!ambiguousSig(cand.signature)) {
            continue;
        }
        (cand.implicitObject.present() ? memberAmbiguous : freeAmbiguous) = true;
    }
    if (memberAmbiguous && freeAmbiguous) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIs, range, op.symbol, reg.printer().typeNameOf(op.receiver));
        return;
    }
    EXPECT(op.operands.size() <= 2 && "resolveUserOperator: ambiguous diagnostic supports one or two operands");
    if (op.operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguous, range, op.symbol, reg.printer().typeNameOf(op.operands.front()));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticOperatorIsAmbiguousFor, range, op.symbol, reg.printer().typeNameOf(op.operands[0]),
                                  reg.printer().typeNameOf(op.operands[1]));
}

inline void reportOperatorNoMatch(AnalysisContext& actx, const OperatorFailureInfo& op, MapperRange range) {
    const TypeReadModel& reg = actx.registry().read();
    EXPECT(op.operands.size() <= 2 && "resolveUserOperator: no-match diagnostic supports one or two operands");
    if (op.operands.size() == 1) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNo, range, op.symbol, reg.printer().typeNameOf(op.operands.front()));
        return;
    }
    actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatching, range, op.symbol, reg.printer().typeNameOf(op.operands[0]),
                                  reg.printer().typeNameOf(op.operands[1]));
}

} // namespace call_resolver_detail

namespace call_resolver_detail {

/// Диагностика неуспеха разрешения вызова: ЕДИНЫЙ маппинг `OverloadResolution::Failure →
/// диагностика` для всех форм вызова (R65/R2). `sigs` — сигнатуры кандидатов для notes;
/// `candidates` — записи кандидатов (нужны операторной форме неоднозначности; пусто — форма
/// без операторного сайта, напр. конструкторы).
inline void reportCallFailureImpl(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const CallCandidate> candidates,
                                  std::string_view bindingError, bool bindingFailed) {
    const TypeReadModel& reg = actx.registry().read();
    std::vector<TypeId> sigs;
    sigs.reserve(candidates.size());
    for (const CallCandidate& c : candidates) {
        if (c.signature != INVALID_TYPE_ID) {
            sigs.push_back(c.signature);
        }
    }
    const OperatorFailureInfo* op = site.operatorInfo;
    const std::string what = (site.what.empty() && op != nullptr) ? std::format("operator '{}'", op->symbol) : site.what;
    // Формы различаются только ключом строки диагностики (R2: одно правило `Failure → ErrorId`).
    const bool operatorForm = op != nullptr && site.failureText == nullptr;
    const std::string subject = operatorForm ? std::string(op->symbol) : what;
    const auto failedParamName = [&]() -> std::string {
        return r.failedParam != INVALID_TYPE_ID ? std::string(reg.store().templateParamName(r.failedParam)) : std::string{};
    };
    const auto reportNoMatch = [&]() {
        if (operatorForm) {
            call_resolver_detail::reportOperatorNoMatch(actx, *op, site.range);
        } else if (site.failureText != nullptr && !site.failureText->noMatch.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError2, site.range, site.failureText->noMatch);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverloadForWith, site.range, what, site.args.args.size());
        }
    };

    if (!r.ambiguous.empty()) {
        DiagnosticEntry* entry = nullptr;
        if (site.failureText != nullptr && !site.failureText->ambiguous.empty()) {
            if (site.failureText->ambiguousCount) {
                entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticMatching, site.range, site.failureText->ambiguous, r.ambiguous.size());
            } else {
                entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticError1, site.range, site.failureText->ambiguous);
            }
        } else if (op != nullptr) {
            call_resolver_detail::reportOperatorAmbiguous(actx, *op, site.range, candidates, r);
        } else {
            entry = actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallTo, site.range, what, r.ambiguous.size());
        }
        attachCharLiteralAmbiguityFixits(actx, entry, sigs, r.ambiguous, site.charSites);
        reportOverloadCandidates(actx, site.range, sigs, what, r.ambiguous);
        return;
    }
    if (bindingFailed) {
        actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticNoMatchingOverload, site.range, what, std::string(bindingError));
        reportOverloadCandidates(actx, site.range, sigs, what);
        return;
    }
    // Единый маппинг `Failure → диагностика` (R2): операторная форма различается только
    // ключом строки (`subject`/`failedParam`), а не отдельной веткой правил.
    switch (r.failure) {
    case OverloadResolution::Failure::Conflict:
        if (operatorForm) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduce, site.range, subject);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameter, site.range, what);
        }
        break;
    case OverloadResolution::Failure::Unbound: {
        const std::string param = failedParamName();
        if (operatorForm) {
            if (!param.empty()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplate, site.range, param, subject);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameters, site.range, subject);
            }
        } else if (semantic::isTypeSetParam(reg, r.failedParam)) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceThe, site.range, what);
        } else if (!param.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParameterFor, site.range, param, what);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotDeduceTemplateParametersFor, site.range, what);
        }
        break;
    }
    case OverloadResolution::Failure::BoundViolation: {
        const std::string param = failedParamName();
        if (operatorForm) {
            if (!r.failureDetail.empty()) {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNot, site.range, subject, r.failureDetail);
            } else {
                actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoes, site.range, subject);
            }
        } else if (!r.failureDetail.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentDoesNotSatisfy, site.range, what, r.failureDetail);
        } else if (semantic::isTypeSetParam(reg, r.failedParam)) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticArgumentType, site.range, what);
        } else if (!param.empty()) {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgumentDoes, site.range, param, what);
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticTemplateArgument, site.range, what);
        }
        break;
    }
    case OverloadResolution::Failure::ReturnPack:
        if (operatorForm) {
            reportNoMatch();
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCannotInstantiate, site.range, what);
        }
        break;
    case OverloadResolution::Failure::PackWithoutTemplate:
        if (operatorForm) {
            reportNoMatch();
        } else {
            actx.ctx().diag().reportError(trust::semantic::ErrorId::SemanticCallToRequires, site.range, what);
        }
        break;
    case OverloadResolution::Failure::None:
    case OverloadResolution::Failure::NoMatch:
        reportNoMatch();
        break;
    }
    reportOverloadCandidates(actx, site.range, sigs, what, r.ambiguous);
}

} // namespace call_resolver_detail

/// ЕДИНЫЙ маппинг `OverloadResolution::Failure → диагностика` для всех форм вызова (R65/R2).
inline void reportCallFailure(AnalysisContext& actx, const CallSite& site, const OverloadResolution& r, std::span<const CallCandidate> candidates,
                              std::string_view bindingError = {}, bool bindingFailed = false) {
    call_resolver_detail::reportCallFailureImpl(actx, site, r, candidates, bindingError, bindingFailed);
}

/// Политика записи аргументных фактов `CallResolution`, выведенная из выбранной сущности
/// (`Callable`) и результата конвейера (R68): типовые аргументы пишутся для шаблонной
/// сущности; явные типовые аргументы требуются native-импорту/шаблонной сущности при
/// привязке из цели; `nativeOverloadResolved` — выбор среди нескольких сигнатур без
/// собственных типовых параметров (C++-дедукция не применяется).
struct CallResolutionFactsPolicy {
    bool writeTemplateArguments = false;
    bool explicitTemplateArgsRequiredOnTargetDirected = false;
    bool nativeOverloadResolved = false;
};

[[nodiscard]] inline CallResolutionFactsPolicy callResolutionFactPolicy(const TypeReadModel& reg, const CallableRegistry& callables, const CallOutcome& out) {
    CallResolutionFactsPolicy policy;
    const CallableOverload* record = out.decl.isValid() ? callables.find(out.decl) : nullptr;
    if (record == nullptr) {
        return policy;
    }
    const bool hasTemplateParams = signatureHasTemplateParams(reg, record->signature);
    policy.writeTemplateArguments = hasTemplateParams;
    policy.explicitTemplateArgsRequiredOnTargetDirected = record->nativeCpp || hasTemplateParams;
    policy.nativeOverloadResolved = out.candidateCount > 1 && !hasTemplateParams;
    return policy;
}

/// ЕДИНЫЙ формирователь фактов `CallResolution` по результату конвейера (R1/R2/R68).
inline void writeCallResolutionFacts(CallResolution& resolution, const CallOutcome& out, const CallResolutionFactsPolicy& policy) {
    if (out.hasBoundArguments) {
        resolution.setBoundArguments(out.boundArguments);
    }
    if (policy.writeTemplateArguments) {
        resolution.setTemplateArguments(out.templateArguments);
    }
    resolution.setExplicitTemplateArgsRequired(policy.explicitTemplateArgsRequiredOnTargetDirected && out.resolution.targetDirected);
    resolution.setNativeOverloadResolved(policy.nativeOverloadResolved);
}

/// Производные факты применённого к узлу результата разрешения: эффективная сигнатура и тип возврата.
struct FinalizedCall {
    TypeId effectiveSignature{INVALID_TYPE_ID};
    TypeId returnType{INVALID_TYPE_ID};
};

/// Перепривязка `IdentName::resolvedDecl`/`moduleRef` именуемой формы callee к выбранному
/// объявлению (R68); не именуемая форма — no-op.
inline void bindResolvedCalleeIdent(AnalysisContext& actx, CallExpr& call, DeclId decl, const AstNodeBase* declNodeHint = nullptr) {
    if (call.m_callee == nullptr || !call.m_callee->is<IdentName>()) {
        return;
    }
    auto* ident = call.m_callee->as<IdentName>();
    const AstNodeBase* declNode = actx.ctx().declNodes().find(decl);
    if (declNode == nullptr) {
        declNode = declNodeHint;
    }
    if (declNode != nullptr) {
        ident->resolvedDecl = declNode;
        if (declNode->module.isValid() && declNode->module != actx.symbols().currentModule()) {
            ident->moduleRef = declNode->module;
        }
    }
}

/// ЕДИНЫЙ финиш разрешённого вызова на узле-носителе `CallSelection`/`CallResolution`
/// (`CallExpr`/`Binary`/`DictLiteralNode`, R1/R2/R68): запись `CallSelection` (форма и владелец —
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
    EXPECT(out.decl.isValid() && "finalizeResolvedCall: resolved call must carry a DeclId (R68)");
    if (!out.decl.isValid()) {
        return result;
    }
    applyCallSelection(node, out.decl, effective, out.axes, out.methodOwner);
    if constexpr (std::is_same_v<Node, CallExpr>) {
        if (out.axes.calleeKind == CallCalleeKind::kFunction || out.axes.calleeKind == CallCalleeKind::kConstructor) {
            bindResolvedCalleeIdent(actx, node, out.decl, declNodeHint);
        }
    }
    const TypeReadModel& reg = actx.registry().read();
    writeCallResolutionFacts(node.callResolution, out, callResolutionFactPolicy(reg, reg.callables(), out));
    const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(effective);
    EXPECT(fd != nullptr && "finalizeResolvedCall: effective signature must be a function type");
    result.effectiveSignature = effective;
    result.returnType = fd != nullptr ? fd->returnType : INVALID_TYPE_ID;
    return result;
}

/// ЕДИНЫЙ конвейер разрешения вызова: bind-стадия + один билдер + resolveCall + диагностика.
inline CallOutcome resolveCallSite(AnalysisContext& actx, const CallSite& site, std::span<const CallCandidate> candidates,
                                   const BoundFreeExtensionProvider& freeExtensions) {
    CallOutcome out;
    const TypeReadModel& reg = actx.registry().read();
    std::vector<OverloadCandidate> built;
    built.reserve(candidates.size());
    std::vector<std::optional<BoundCallArguments>> boundByRecord(candidates.size());
    for (std::size_t ri = 0; ri < candidates.size(); ++ri) {
        const CallCandidate& rec = candidates[ri];
        const TypeId sigCanon = rec.signature == INVALID_TYPE_ID ? INVALID_TYPE_ID : reg.store().desugaredTypeId(rec.signature);
        const auto* fd = sigCanon == INVALID_TYPE_ID ? nullptr : reg.store().getTypeDataAs<FunctionTypeData>(sigCanon);
        if (fd == nullptr) {
            continue;
        }
        const CallArgs& ca = rec.args != nullptr ? *rec.args : site.args;
        bool hasBound = false;
        std::vector<BoundArg> bound;
        if (site.bindArguments) {
            const std::vector<AstNodePtr>* raw = ca.raw;
            EXPECT(raw != nullptr && "resolveCallSite: bound call site requires raw arguments");
            if (raw == nullptr) {
                continue;
            }
            if (rec.params != nullptr) {
                std::string err;
                std::optional<BoundCallArguments> b = bindCallArguments(actx, *raw, *rec.params, fd->variadicType != INVALID_TYPE_ID, site.what, &err);
                if (!b) {
                    if (out.bindingError.empty()) {
                        out.bindingError = std::move(err);
                    }
                    continue;
                }
                bound = std::move(b->args);
            } else {
                bool hasNamed = false;
                for (const auto& a : *raw) {
                    if (a && a->is<CallArgument>() && !static_cast<const CallArgument&>(*a).text().empty()) {
                        hasNamed = true;
                        break;
                    }
                }
                if (hasNamed) {
                    if (out.bindingError.empty()) {
                        out.bindingError = "named arguments require parameter metadata for a callable candidate";
                    }
                    continue;
                }
                const std::size_t fixed = fd->paramTypes.size();
                const bool variadic = fd->variadicType != INVALID_TYPE_ID;
                if ((!variadic && raw->size() != fixed) || (variadic && raw->size() < fixed)) {
                    if (out.bindingError.empty()) {
                        out.bindingError = "argument count does not match a callable candidate without parameter metadata";
                    }
                    continue;
                }
                bool ok = true;
                for (const auto& arg : *raw) {
                    if (!arg) {
                        ok = false;
                        break;
                    }
                    const AstNodeBase* value = arg.get();
                    if (arg->is<CallArgument>()) {
                        value = static_cast<const CallArgument&>(*arg).m_value.get();
                        if (value == nullptr) {
                            ok = false;
                            break;
                        }
                    }
                    bound.push_back(BoundArg{value, nativeRefOperandValue(actx.registry(), actx.facts().exprType(*value))});
                }
                if (!ok) {
                    if (out.bindingError.empty()) {
                        out.bindingError = "null argument node for " + site.what;
                    }
                    continue;
                }
            }
            hasBound = true;
        }
        OverloadCandidate cand;
        cand.declaredSig = rec.signature;
        cand.templateAware = rec.templateAware;
        cand.expectedReturn = site.expectedReturn;
        cand.implicitObject = rec.implicitObject;
        cand.preference = rec.preference;
        cand.sourceIndex = ri; // индекс записи-кандидата (для обратного маппинга выбора)
        if (hasBound) {
            cand.allowDefaults = true;
            cand.requiredCount = rec.params != nullptr ? rec.params->requiredCount() : fd->paramTypes.size();
            for (std::size_t slot = 0; slot < bound.size(); ++slot) {
                const BoundArg& arg = bound[slot];
                const TypeId target = slot < fd->paramTypes.size() ? fd->paramTypes[slot] : fd->variadicType;
                TypeId argType = arg.type;
                if (arg.node != nullptr && arg.node->kind() == ParserToken::Kind::ArrayInit && target != INVALID_TYPE_ID &&
                    reg.store().isArrayType(getUnqualifiedType(target)) &&
                    semantic::arrayLiteralTargetCompatible(reg, static_cast<const DictLiteralNode&>(*arg.node), target)) {
                    argType = target;
                }
                cand.arguments.push_back(OverloadArgument{argType, target, !arg.defaultDecl.isValid(), singleCharLiteralElementOfArg(actx, arg.node)});
            }
            boundByRecord[ri] = BoundCallArguments{std::move(bound)};
        } else {
            cand.allowDefaults = false;
            cand.requiredCount = 0;
            const std::vector<TypeId> types = adaptedCandidateArgTypes(reg, rec.signature, ca.args);
            for (std::size_t i = 0; i < types.size(); ++i) {
                const TypeId ch = i < ca.args.size() ? ca.args[i].charLiteral : INVALID_TYPE_ID;
                cand.arguments.push_back(OverloadArgument{types[i], INVALID_TYPE_ID, true, ch});
            }
        }
        built.push_back(std::move(cand));
    }
    out.anyCandidateBuilt = !built.empty();
    out.candidateCount = candidates.size();
    out.resolution = resolveCall({actx.registry().read(), actx.registry().interner()}, built, freeExtensions);
    if (out.resolution.chosen != INVALID_TYPE_ID) {
        EXPECT(out.resolution.chosenIndex < built.size() && "resolveCallSite: chosen index out of range");
        const std::size_t ri = out.resolution.chosenIndex < built.size() ? built[out.resolution.chosenIndex].sourceIndex : candidates.size();
        EXPECT(ri < candidates.size() && "resolveCallSite: record index out of range");
        if (ri < candidates.size()) {
            const CallCandidate& chosenRec = candidates[ri];
            out.decl = chosenRec.decl;
            out.axes = chosenRec.axes;
            out.methodOwner = chosenRec.methodOwner;
            out.sourceIndex = chosenRec.sourceIndex;
            if (boundByRecord[ri].has_value()) {
                out.boundArguments = boundArgumentNodes(*boundByRecord[ri]);
                out.hasBoundArguments = true;
            }
            if (chosenRec.templateAware) {
                out.templateArguments = resolvedTemplateArguments(actx, chosenRec.decl, out.resolution.chosen, out.resolution.bindings);
            }
        }
    }
    const bool bindingFailed = site.bindArguments && !out.anyCandidateBuilt;
    if (site.emitDiagnostics && !out.resolved()) {
        reportCallFailure(actx, site, out.resolution, candidates, out.bindingError, bindingFailed);
    }
    return out;
}

/// Результат bound-разрешения конструктора record/native-класса. Факты выбора — в `outcome`
/// (единственный источник, R1); `range`/`what`/`charSites` — сайт для единой диагностики.
struct ResolvedBoundConstructor {
    CallOutcome outcome;
    std::vector<TypeId> candidateSignatures;
    MapperRange range;
    std::string what;
    std::vector<CharLiteralArgSite> charSites;
    std::string error; ///< причина отказа binding/применимости (непусто ⟺ не разрешён и не ambiguous)

    [[nodiscard]] bool resolved() const noexcept { return outcome.resolved(); }
    [[nodiscard]] TypeId signature() const noexcept { return outcome.effectiveSignature(); }
    [[nodiscard]] DeclId decl() const noexcept { return outcome.decl; }
    [[nodiscard]] const std::vector<BoundArgument>& boundArguments() const noexcept { return outcome.boundArguments; }
    [[nodiscard]] bool ambiguous() const noexcept { return !outcome.resolution.ambiguous.empty(); }
};

/// ЕДИНЫЙ финиш bound-резолвера конструктора: результат конвейера → `ResolvedBoundConstructor`.
/// Причина отказа сохраняется — диагностика строится без повторного разрешения (R2).
[[nodiscard]] inline ResolvedBoundConstructor finishConstructorResolution(CallOutcome out, const CallSite& site, std::vector<TypeId> candidateSignatures) {
    ResolvedBoundConstructor result;
    result.range = site.range;
    result.what = site.what;
    result.charSites = site.charSites;
    result.candidateSignatures = std::move(candidateSignatures);
    result.outcome = std::move(out);
    if (result.outcome.resolved()) {
        EXPECT(result.outcome.decl.isValid() && "resolveConstructorBound: chosen constructor has no DeclId (R68)");
        return result;
    }
    if (result.ambiguous()) {
        return result;
    }
    result.error = !result.outcome.anyCandidateBuilt ? result.outcome.bindingError : "arguments do not match constructor parameters";
    return result;
}

/// ЕДИНЫЙ писатель фактов выбранного конструктора на узел-носитель (`CallExpr`/`DictLiteralNode`, R1/R68).
template <typename Node>
inline void applyResolvedConstructor(AnalysisContext& actx, Node& node, const ResolvedBoundConstructor& resolved) {
    EXPECT(resolved.decl().isValid() && resolved.signature() != INVALID_TYPE_ID &&
           "applyResolvedConstructor: chosen constructor must carry DeclId and effective signature (R68)");
    applyCallSelection(node, resolved.decl(), resolved.signature(), CallAxes{CallSyntax::kDirect, CallCalleeKind::kConstructor});
    const TypeReadModel& reg = actx.registry().read();
    writeCallResolutionFacts(node.callResolution, resolved.outcome, callResolutionFactPolicy(reg, reg.callables(), resolved.outcome));
    if (!resolved.outcome.hasBoundArguments && !resolved.boundArguments().empty()) {
        node.callResolution.setBoundArguments(resolved.boundArguments());
    }
}

/// Единая диагностика неуспеха bound-конструктора (`reportCallFailure`): без повторного разрешения (R2).
inline void reportConstructorFailure(AnalysisContext& actx, const ResolvedBoundConstructor& resolved) {
    if (resolved.error.empty() && !resolved.ambiguous()) {
        return;
    }
    CallSite site;
    site.range = resolved.range;
    site.what = resolved.what;
    site.charSites = resolved.charSites;
    std::vector<CallCandidate> candidates;
    candidates.reserve(resolved.candidateSignatures.size());
    for (const TypeId sig : resolved.candidateSignatures) {
        CallCandidate c;
        c.signature = sig;
        c.axes = CallAxes{CallSyntax::kDirect, CallCalleeKind::kConstructor};
        candidates.push_back(std::move(c));
    }
    reportCallFailure(actx, site, resolved.outcome.resolution, candidates, resolved.error, !resolved.error.empty());
}

/// ЕДИНЫЙ резолвер конструкторов record/class (через общий конвейер `resolveCallSite`).
[[nodiscard]] inline ResolvedBoundConstructor resolveRecordConstructorBound(AnalysisContext& actx, const RecordDecl& rec,
                                                                            const std::vector<AstNodePtr>& rawArgs, MapperRange range,
                                                                            TypeId targetType = INVALID_TYPE_ID, TypeId expectedReturn = INVALID_TYPE_ID) {
    const std::vector<AstNodePtr>* members = rec.body();
    if (members == nullptr) {
        return {};
    }
    TypeSystem& reg = actx.registry();
    const std::string_view recName = rec.text();
    TemplateBindings recordBindings;
    if (targetType != INVALID_TYPE_ID) {
        const TypeId targetCanon = reg.read().store().desugaredTypeId(targetType);
        if (const auto inst = reg.read().store().instanceOf(targetCanon); inst.has_value()) {
            const std::vector<TypeId> params = reg.read().store().templateParamsOf(inst->templateOf);
            if (params.size() == inst->templateArgs.size()) {
                recordBindings.reserve(params.size());
                for (std::size_t i = 0; i < params.size(); ++i) {
                    recordBindings.push_back(TemplateBinding{params[i], false, {inst->templateArgs[i]}});
                }
            }
        }
    }
    std::vector<CallableParamInfo> infos;
    infos.reserve(members->size()); // стабильные адреса `params` записей кандидатов
    std::vector<const AstNodeBase*> constructorDecls;
    std::vector<TypeId> candidateSignatures;
    CallCandidateSet set;
    for (const auto& member : *members) {
        if (!member || member->kind() != ParserToken::Kind::FuncDecl) {
            continue;
        }
        const auto& fn = static_cast<const FuncDecl&>(*member);
        if (fn.text() != recName) {
            continue;
        }
        TypeId sig = actx.types().buildFuncType(fn);
        if (sig == INVALID_TYPE_ID) {
            continue;
        }
        if (!recordBindings.empty()) {
            sig = instantiateDeclaredSignature(TypeWriteContext{reg.read(), reg.interner()}, sig, recordBindings);
            if (sig == INVALID_TYPE_ID) {
                continue;
            }
        }
        infos.push_back(callableParamInfo(fn));
        CallCandidate c;
        c.signature = sig;
        c.params = &infos.back();
        c.decl = declarationIdOf(fn);
        c.sourceIndex = candidateSignatures.size();
        set.entries.push_back(c);
        constructorDecls.push_back(&fn);
        candidateSignatures.push_back(sig);
    }
    if (set.empty()) {
        return {};
    }
    const std::string what = std::format("constructor of '{}'", recName);
    BoundExtensionScope boundScope(actx, constructorDecls);
    CallSite site = makeCallSite(actx, rawArgs, CallSiteSpec{range, what, expectedReturn, nullptr, nullptr, /*bindArguments=*/true, /*emitDiagnostics=*/false});
    CallOutcome out = resolveCallSite(actx, site, set.entries, boundScope.provider());
    return finishConstructorResolution(std::move(out), site, std::move(candidateSignatures));
}

/// Bound-разрешение конструктора native-класса/шаблона (член-метод с именем типа, MethodTable).
[[nodiscard]] inline ResolvedBoundConstructor resolveNativeConstructorBound(AnalysisContext& actx, TypeId target, const std::vector<AstNodePtr>& rawArgs,
                                                                            MapperRange range) {
    const TypeReadModel& reg = actx.registry().read();
    std::vector<std::string> candidateNames;
    const auto addName = [&](TypeId id) {
        std::string name(reg.store().nameOf(id));
        if (name.empty()) {
            name = std::string(reg.printer().typeNameOf(id));
        }
        if (!name.empty() && name.front() == ':') {
            name.erase(0, 1);
        }
        if (const std::size_t sep = name.rfind("::"); sep != std::string::npos) {
            name.erase(0, sep + 2);
        }
        if (!name.empty() && std::find(candidateNames.begin(), candidateNames.end(), name) == candidateNames.end()) {
            candidateNames.push_back(std::move(name));
        }
    };
    addName(reg.store().desugaredTypeId(target));
    if (const TypeId owner = reg.store().nativeTemplateOwner(target); owner != INVALID_TYPE_ID) {
        addName(owner);
    }
    if (const TypeId abstractId = reg.builtins().abstractBuiltinOf(target); abstractId != INVALID_TYPE_ID) {
        addName(abstractId);
    }
    std::optional<MethodRef> info;
    for (const std::string& candidateName : candidateNames) {
        if (auto found = reg.methods().findMethodInfo(target, candidateName); found.has_value() && !found->entries.empty()) {
            info = std::move(found);
            break;
        }
    }
    if (!info.has_value()) {
        return {};
    }
    const std::vector<TypeId> sigs = effectiveMethodSignatures(actx.registry(), target, *info);
    const std::string what = std::format("constructor of '{}'", reg.printer().typeNameOf(target));
    if (std::find(sigs.begin(), sigs.end(), INVALID_TYPE_ID) != sigs.end()) {
        ResolvedBoundConstructor failed;
        failed.range = range;
        failed.what = what;
        failed.charSites = callArgCharLiteralSites(actx, rawArgs);
        failed.candidateSignatures = sigs;
        failed.error = "constructor signature cannot be instantiated";
        return failed;
    }
    CallSite site =
        makeCallSite(actx, rawArgs, CallSiteSpec{range, what, INVALID_TYPE_ID, nullptr, nullptr, /*bindArguments=*/true, /*emitDiagnostics=*/false});
    BoundExtensionScope boundScope = BoundExtensionScope::forMethod(actx, *info);
    const CallCandidateSet set = methodCallCandidates(*info, sigs, [](TypeId, std::size_t) { return false; });
    CallOutcome out = resolveCallSite(actx, site, set.entries, boundScope.provider());
    return finishConstructorResolution(std::move(out), site, sigs);
}

} // namespace trust
