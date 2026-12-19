#pragma once

// Разрешение ПЕРЕГРУЗКИ: выбор сигнатуры из НАБОРА по типам аргументов.
// ЕДИНЫЙ путь для всех вызовов (функции/методы/операторы): OverloadCandidate + resolveCall.
// Имя с одной сигнатурой - вырожденный случай того же алгоритма (набор из 1), а НЕ отдельный
// fallback-API.
// Ранжирование (C++-модель):
//   exact (каноническое C++-равенство) > numeric promotion > numeric conversion > int->float >
//   Any-подобный параметр/аргумент (низший приоритет). Нежизнеспособные кандидаты (нечисловое
//   несовпадение, AP -> машинный) отбрасываются. Лучший - покомпонентно не хуже остальных и хотя
//   бы по одному аргументу строго лучше; при равенстве конверсий не-вариадик предпочтительнее
//   вариадика (C++), несколько несравнимых лучших - ambiguous.
// C++-ИДЕНТИЧНОСТЬ сигнатуры (дубли/суффикс/exact) - ЕДИНСТВЕННАЯ реализация:
// types/fn_identity.hpp (FunctionIdentity). Локальных канонизаторов здесь нет.

#include "types/type_read.hpp"
#include "types/func/fn_identity.hpp"
#include "types/subst/template_subst.hpp"
#include "types/group.hpp"
#include "types/type_system.hpp"
#include "types/call/argument_rank.hpp"
#include "types/call/template_unify.hpp"
#include "types/call/function_type_match.hpp"
#include "types/type_id.hpp"
#include "types/type_data.hpp"
#include "types/type/ref_conversion.hpp"
#include "utils/error.hpp"
#include "types/names/type_names.hpp"
#include "types/typekind.hpp"
#include "types/type_subtype.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Уровень предпочтения кандидата в едином наборе вызова (R65): `kSupersede` — член типа,
/// явно заменяющий существующее определение члена (`@[supersede@]`); он побеждает заменяемый
/// член, если жизнеспособен. `kNormal` — прочие кандидаты (члены типа и type-scope расширения
/// ранжируются обычным overload resolution). Кандидаты более низкого уровня ранжируются только
/// при отсутствии жизнеспособных кандидатов более высокого уровня.
enum class OverloadPreference : std::uint8_t {
    kNormal = 0,
    kSupersede = 1,
};

/// Результат разрешения перегрузки (один тип для всех форм вызова).
struct OverloadResolution {
    TypeId chosen = INVALID_TYPE_ID; ///< Выбранная ОБЪЯВЛЕННАЯ сигнатура; INVALID - выбора нет.
    /// Индекс выбранного кандидата во ВХОДНОМ наборе (порядок `sigs`, переданных вызывающим).
    /// Нужен потому, что два разных объявления могут делить один `TypeId` (позиционная
    /// идентичность: `<T,U> f(T,U)` и `<U,T> f(T,U)`); суффикс имени выбирается по индексу.
    std::size_t chosenIndex = 0;
    /// ЭФФЕКТИВНАЯ (инстанцированная) сигнатура вызова: подставленные параметры/возврат, пак
    /// развёрнут. Для non-generic совпадает с `chosen`. INVALID — инстанциация невозможна.
    TypeId effectiveSig = INVALID_TYPE_ID;
    TemplateBindings bindings;
    /// Привязка хотя бы одного типового параметра получена из ЦЕЛЕВОГО типа возврата
    /// (`OverloadCandidate::expectedReturn`): C++-вывод из аргументов такие случаи не покрывает.
    bool targetDirected = false;
    std::vector<TypeId> ambiguous; ///< Несравнимые ЛУЧШИЕ кандидаты (непусто ⟺ ambiguous).
    enum class Failure {
        None,
        NoMatch,
        Conflict,
        Unbound,
        /// A candidate has a type-pack slot but the caller did not enable template-aware
        /// resolution (a pack signature cannot be ranked without unification).
        PackWithoutTemplate,
        /// The return type contains a type-pack in a single-type position: an effective call
        /// signature cannot be built.
        ReturnPack,
        /// A concrete argument does not satisfy a template parameter's bound (`T:Bound`).
        BoundViolation
    } failure = Failure::None;
    /// Параметр, из-за которого вызов отклонён (Unbound — не выведен; BoundViolation — граница нарушена).
    TypeId failedParam = INVALID_TYPE_ID;
    /// Детализация отказа (для BoundViolation — какого члена/типа не хватает); пусто — без деталей.
    std::string failureDetail;
    /// Уровень предпочтения, из которого сделан выбор/обнаружена неоднозначность: `kSupersede` —
    /// ранжировались кандидаты с явной заменой члена (`@[supersede@]`), `kNormal` — прочие.
    OverloadPreference resolvedPreference = OverloadPreference::kNormal;
    /// Были жизнеспособные кандидаты более низкого уровня, подавленные выбором более высокого
    /// (явная замена члена подавила заменяемый член).
    bool suppressedLowerTier = false;
};

/// Неявный объект member-формы (C++ [over.match.oper]): самостоятельный компонент ранжирования,
/// НЕ является позиционным аргументом `arguments`. `receiver` — фактический тип получателя;
/// `parameter` — объявленный тип неявного объекта (номинальный владелец-класс либо поверхность
/// структурного builtin-контейнера; INVALID ⇒ точный получатель).
struct ImplicitObject {
    TypeId receiver = INVALID_TYPE_ID;
    TypeId parameter = INVALID_TYPE_ID;

    [[nodiscard]] bool present() const noexcept { return receiver != INVALID_TYPE_ID; }
    [[nodiscard]] TypeId rankedParameter() const noexcept { return parameter != INVALID_TYPE_ID ? parameter : receiver; }
};

struct OverloadCandidate {
    TypeId declaredSig = INVALID_TYPE_ID;
    /// Аргументы в каноническом порядке параметров (после binding, если он применялся).
    /// Неявный объект member-формы хранится отдельно (`implicitObject`), НЕ в `arguments`.
    std::vector<OverloadArgument> arguments;
    /// Минимум явно переданных позиций (для defaults; 0 = полная арность).
    std::size_t requiredCount = 0;
    /// Унифицировать типовые параметры и инстанцировать эффективную сигнатуру.
    bool templateAware = false;
    /// Разрешить хвостовые default-параметры (bound-путь).
    bool allowDefaults = false;
    /// Исходный индекс объявления в наборе вызывающего (до фильтрации кандидатов binding'ом):
    /// `OverloadResolution::chosenIndex` индексирует поданный массив кандидатов, а не владельца.
    std::size_t sourceIndex = 0;
    /// Неявный объект member-формы: отдельный компонент ранжирования (не `arguments[0]`).
    /// INVALID(receiver)/`present()==false` — кандидат без неявного объекта (free-форма).
    ImplicitObject implicitObject;
    /// Целевой (ожидаемый) тип выражения вызова: если задан, объявленный возврат унифицируется с
    /// ним и параметры, встречающиеся в возврате, выводятся из цели (в т.ч. «только в возврате»).
    TypeId expectedReturn = INVALID_TYPE_ID;
    /// Уровень предпочтения кандидата (`OverloadPreference`): явная замена члена (`@[supersede@]`)
    /// побеждает заменяемый член; прочие кандидаты ранжируются обычным overload resolution.
    OverloadPreference preference = OverloadPreference::kNormal;

    OverloadCandidate() = default;
    /// Позиционный кандидат: все аргументы переданы явно (ranked=true), цели — из сигнатуры.
    OverloadCandidate(TypeId sig, std::vector<TypeId> types, std::size_t required, bool templateAware_, bool allowDefaults_,
                      ImplicitObject implicitObject_ = {})
    : declaredSig(sig)
    , requiredCount(required)
    , templateAware(templateAware_)
    , allowDefaults(allowDefaults_)
    , implicitObject(implicitObject_) {
        arguments.reserve(types.size());
        for (const TypeId type : types) {
            arguments.push_back(OverloadArgument{type, INVALID_TYPE_ID, true});
        }
    }
};

/// Типы аргументов кандидата в порядке объявленных параметров. Для template-унификации и
/// инстанцирования нужна полная арность, поэтому подставленные defaults входят, хотя в
/// ранжировании (`ranked`) не участвуют. Неявный объект сюда не входит (он отдельный компонент).
[[nodiscard]] inline std::vector<TypeId> rankedDeclaredArgTypes(const OverloadCandidate& cand) {
    std::vector<TypeId> types;
    types.reserve(cand.arguments.size());
    for (const OverloadArgument& argument : cand.arguments) {
        types.push_back(argument.type);
    }
    return types;
}

/// Кандидат с уже вычисленными рангами аргументов (общая часть всех путей).
struct OverloadRankedCandidate {
    TypeId sig;
    std::vector<int> ranks;
    /// C++ tie-break: at equal conversion sequences a more specialized (fixed-arity) candidate
    /// wins. Non-zero for a C-variadic slot AND for a type-pack slot - C++ partial ordering
    /// prefers `f(T)` over `f(T...)` / `f(T, ...)` when the conversion sequences are equal.
    int nonFixedPenalty = 0;
    /// C++ rule: at equal rank a non-template function is preferred over a template.
    bool generic = false;
    /// Index of the candidate in the caller's declared set (suffix/param metadata are per index,
    /// because two declarations may share one `TypeId`).
    std::size_t declIndex = 0;
};

/// Выбрать лучший кандидат: покомпонентное «не хуже» по рангам, затем variadic tie-break,
/// затем C++-правило «не-шаблонная перегрузка предпочтительнее шаблонной».
inline OverloadResolution chooseBestOverload(std::vector<OverloadRankedCandidate> cands) {
    OverloadResolution res;
    if (cands.empty()) {
        return res;
    }
    // Инвариант: все кандидаты одного вызова имеют одинаковое число РАНЖИРУЕМЫХ компонент
    // (явно переданные аргументы; подставленные defaults не ранжируются).
    const std::size_t rankCount = cands.front().ranks.size();
    for (const auto& c : cands) {
        EXPECT(c.ranks.size() == rankCount && "chooseBestOverload: all candidates must have the same number of rank components");
    }
    // Лексикографический порядок: СНАЧАЛА ранги по аргументам (strict better ANYWHERE wins),
    // non-fixed penalty применяется ТОЛЬКО при полном равенстве рангов. Иначе точное совпадение
    // с вариадиком/паком ошибочно проигрывало бы/становилось ambiguous относительно худшей конверсии.
    const auto notWorse = [](const OverloadRankedCandidate& a, const OverloadRankedCandidate& b) {
        bool anyBetter = false;
        for (std::size_t i = 0; i < a.ranks.size(); ++i) {
            if (a.ranks[i] > b.ranks[i]) {
                return false;
            }
            if (a.ranks[i] < b.ranks[i]) {
                anyBetter = true;
            }
        }
        if (anyBetter) {
            return true;
        }
        return a.nonFixedPenalty <= b.nonFixedPenalty;
    };
    std::vector<std::size_t> best;
    for (std::size_t i = 0; i < cands.size(); ++i) {
        bool dominated = false;
        for (std::size_t j = 0; j < cands.size() && !dominated; ++j) {
            if (i == j) {
                continue;
            }
            const bool jNum = notWorse(cands[j], cands[i]);
            const bool iNum = notWorse(cands[i], cands[j]);
            if (jNum && !iNum) {
                dominated = true; // j строго лучше i
            }
        }
        if (!dominated) {
            best.push_back(i);
        }
    }
    // C++-правило: не-шаблонная перегрузка предпочтительнее шаблонной, НО только если её
    // последовательности конверсий не хуже КАЖДОГО из лучших кандидатов (C++ [over.match.best]).
    // Если не-шаблон и шаблон несравнимы (лучше по разным аргументам) — ambiguous, а не тихое
    // предпочтение не-шаблона.
    std::vector<std::size_t> nonGeneric;
    for (const std::size_t i : best) {
        if (!cands[i].generic) {
            nonGeneric.push_back(i);
        }
    }
    std::vector<std::size_t> finalists = best;
    if (!nonGeneric.empty()) {
        bool allNotWorse = true;
        for (const std::size_t g : nonGeneric) {
            for (const std::size_t b : best) {
                if (!notWorse(cands[g], cands[b])) {
                    allNotWorse = false;
                    break;
                }
            }
            if (!allNotWorse) {
                break;
            }
        }
        if (allNotWorse) {
            finalists = nonGeneric;
        }
    }
    if (finalists.size() == 1) {
        res.chosen = cands[finalists.front()].sig;
        res.chosenIndex = cands[finalists.front()].declIndex;
        return res;
    }
    res.ambiguous.reserve(finalists.size());
    for (const std::size_t i : finalists) {
        res.ambiguous.push_back(cands[i].sig);
    }
    return res;
}

/// ЕДИНЫЙ путь РАНЖИРОВАНИЯ/ВЫБОРА кандидата для всех форм вызова (free/method/operator/[]/()).
/// Кандидаты отличаются только заполнением `arguments` (позиционно/после binding), флагом
/// `templateAware` и неявным объектом member-формы (`implicitObject`); алгоритм один.
/// ⚠ READ-ONLY: унификация и ранги БЕЗ подстановки и БЕЗ интернирования (StructuralInterner сюда
/// не передаётся — DoD). Шаблонная позиция после успешной унификации ранжируется `kExact`;
/// конкретная (без TemplateParam) — напрямую через `overloadConversionRank`. `effectiveSig` здесь
/// НЕ строится; инстанцирование — отдельный шаг (`resolveCall`).
inline OverloadResolution selectCallCandidate(const TypeReadModel& reg, std::span<const OverloadCandidate> candidates,
                                              const BoundFreeExtensionProvider& freeExtensions) {
    OverloadResolution res;
    struct Prepared {
        OverloadCandidate cand;
        TemplateDeduction ded;
        std::vector<int> ranks;
        bool generic = false;
        std::size_t declIndex = 0;
    };
    std::vector<Prepared> prepared;
    bool sawConflict = false;
    bool sawUnbound = false;
    bool sawBoundViolation = false;
    bool sawPackWithoutTemplate = false;
    bool sawNonPackMismatch = false;
    TypeId firstUnbound = INVALID_TYPE_ID;
    TypeId firstBoundParam = INVALID_TYPE_ID;
    std::string firstBoundDetail;

    for (std::size_t ci = 0; ci < candidates.size(); ++ci) {
        const OverloadCandidate& cand = candidates[ci];
        const TypeId sig = getUnqualifiedType(cand.declaredSig);
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(sig);
        EXPECT(fd != nullptr && "selectCallCandidate: candidate signature must be a function type");
        const bool variadic = (fd->variadicType != INVALID_TYPE_ID);
        const std::size_t nargs = std::count_if(cand.arguments.begin(), cand.arguments.end(), [](const OverloadArgument& a) { return a.ranked; });
        TemplateDeduction ded;
        ded.freeExtensions = &freeExtensions;
        bool generic = false;
        std::vector<int> ranks;

        if (cand.templateAware) {
            // Неявный объект member-формы ранжируется отдельным компонентом (не `arguments[0]`);
            // `arguments` — только объявленные параметры.
            std::vector<TypeId> declaredArgTypes = rankedDeclaredArgTypes(cand);
            std::vector<std::uint8_t> deduceSlots(declaredArgTypes.size(), 1);
            for (std::size_t i = 0; i < cand.arguments.size(); ++i) {
                deduceSlots[i] = cand.arguments[i].ranked ? 1 : 0;
            }
            const std::span<const TypeId> declaredArgs(declaredArgTypes);
            if (!unifyTemplateSignature(reg, sig, declaredArgs, ded, cand.expectedReturn, deduceSlots)) {
                if (ded.status == TemplateDeduction::Status::Conflict) {
                    sawConflict = true;
                } else if (ded.status == TemplateDeduction::Status::Unbound) {
                    sawUnbound = true;
                    if (firstUnbound == INVALID_TYPE_ID) {
                        firstUnbound = ded.conflictingParam;
                    }
                } else if (ded.status == TemplateDeduction::Status::BoundViolation) {
                    sawBoundViolation = true;
                    if (firstBoundParam == INVALID_TYPE_ID) {
                        firstBoundParam = ded.conflictingParam;
                        firstBoundDetail = ded.failureDetail;
                    }
                }
                continue;
            }
            std::vector<TypeId> typeParams;
            collectTemplateParams(reg, sig, typeParams);
            generic = !typeParams.empty();
            bool ok = true;
            // Неявный объект — отдельный компонент ранжирования (C++ [over.match.oper]).
            if (cand.implicitObject.present()) {
                const int k = overloadConversionRank(reg, cand.implicitObject.receiver, cand.implicitObject.rankedParameter());
                if (k < 0) {
                    ok = false;
                } else {
                    ranks.push_back(k);
                }
            }
            // Read-only: реестр здесь не мутируется, но поля держим в локальных копиях как
            // защиту от будущего интернирования (дескрипторы живут в deque - адреса стабильны).
            const std::vector<TypeId> paramTypes = fd->paramTypes;
            const TypeId variadicType = fd->variadicType;
            const bool hasPack = fd->paramPackType != INVALID_TYPE_ID;
            const std::size_t fixed = paramTypes.size();
            for (std::size_t i = 0; i < cand.arguments.size() && ok; ++i) {
                if (!cand.arguments[i].ranked) {
                    continue;
                }
                const std::size_t pos = i;
                if (pos < fixed) {
                    // ⚠ Read-only: БЕЗ подстановки/интернирования на этапе выбора. Шаблонная
                    // позиция после успешной унификации — exact (подставленный тип канонически
                    // равен аргументу); конкретная позиция ранжируется напрямую. Голой позиции,
                    // связанной ЦЕЛЬЮ, ранг даёт фактическая конверсия к связанному типу.
                    int k = conversion_rank::rank(conversion_rank::Tier::kExact);
                    if (const TypeId bound = targetBoundBareParamType(reg, ded, paramTypes[pos]); bound != INVALID_TYPE_ID) {
                        k = overloadArgumentRank(reg, cand.arguments[i], bound);
                    } else {
                        std::vector<TypeId> pparams;
                        collectTemplateParams(reg, paramTypes[pos], pparams);
                        if (pparams.empty()) {
                            k = overloadArgumentRank(reg, cand.arguments[i], paramTypes[pos]);
                        }
                    }
                    if (k < 0) {
                        ok = false;
                        break;
                    }
                    ranks.push_back(k);
                } else if (hasPack) {
                    ranks.push_back(0); // pack-позиция: унификация уже гарантировала совместимость
                } else if (variadic) {
                    const int k = overloadArgumentRank(reg, cand.arguments[i], variadicType);
                    if (k < 0) {
                        ok = false;
                        break;
                    }
                    ranks.push_back(k);
                } else {
                    ok = false;
                    break;
                }
            }
            if (!ok) {
                continue;
            }
        } else {
            if (fd->paramPackType != INVALID_TYPE_ID) {
                // A pack signature is rankable only after unification: report it instead of a
                // silent "no matching overload".
                sawPackWithoutTemplate = true;
                continue;
            }
            // Неявный объект member-формы — отдельный компонент ранжирования; `arguments` — только
            // объявленные параметры (выровнены с `paramTypes[0..]`).
            const std::size_t declaredParams = fd->paramTypes.size();
            bool arityOk = true;
            if (cand.allowDefaults) {
                arityOk = !(nargs < cand.requiredCount || (!variadic && nargs > declaredParams));
            } else if (variadic) {
                arityOk = nargs >= declaredParams;
            } else {
                arityOk = nargs == declaredParams;
            }
            if (!arityOk) {
                sawNonPackMismatch = true;
                continue;
            }
            bool ok = true;
            if (cand.implicitObject.present()) {
                const int k = overloadConversionRank(reg, cand.implicitObject.receiver, cand.implicitObject.rankedParameter());
                if (k < 0) {
                    ok = false;
                } else {
                    ranks.push_back(k);
                }
            }
            for (std::size_t i = 0; i < cand.arguments.size() && ok; ++i) {
                const OverloadArgument& argument = cand.arguments[i];
                if (!argument.ranked) {
                    continue;
                }
                TypeId pt = argument.target;
                if (pt == INVALID_TYPE_ID) {
                    pt = (i < fd->paramTypes.size()) ? fd->paramTypes[i] : fd->variadicType;
                }
                const int k = overloadArgumentRank(reg, argument, pt);
                if (k < 0) {
                    ok = false;
                    break;
                }
                ranks.push_back(k);
            }
            if (!ok) {
                sawNonPackMismatch = true;
                continue;
            }
        }
        prepared.push_back(Prepared{cand, std::move(ded), std::move(ranks), generic, ci});
    }

    if (prepared.empty()) {
        if (sawConflict) {
            res.failure = OverloadResolution::Failure::Conflict;
        } else if (sawBoundViolation) {
            // Аргумент не удовлетворяет границе параметра (`T:Bound`) — точная диагностика,
            // а не общее «нет подходящей перегрузки».
            res.failure = OverloadResolution::Failure::BoundViolation;
            res.failedParam = firstBoundParam;
            res.failureDetail = std::move(firstBoundDetail);
        } else if (sawUnbound) {
            res.failure = OverloadResolution::Failure::Unbound;
            res.failedParam = firstUnbound;
        } else if (sawNonPackMismatch) {
            // A regular (non-pack) candidate was considered and rejected: "no matching overload"
            // is the accurate diagnosis, not "pack requires template-aware resolution".
            res.failure = OverloadResolution::Failure::NoMatch;
        } else if (sawPackWithoutTemplate) {
            res.failure = OverloadResolution::Failure::PackWithoutTemplate;
        } else {
            res.failure = OverloadResolution::Failure::NoMatch;
        }
        return res;
    }

    // R65: строгий приоритет уровня — явная замена члена (`@[supersede@]`) побеждает заменяемый
    // член. Если есть жизнеспособные кандидаты более высокого уровня, более низкие не участвуют в
    // ранжировании; подавленные жизнеспособные кандидаты фиксируются фактом `suppressedLowerTier`.
    OverloadPreference maxPreference = OverloadPreference::kNormal;
    for (const Prepared& p : prepared) {
        if (static_cast<std::uint8_t>(p.cand.preference) > static_cast<std::uint8_t>(maxPreference)) {
            maxPreference = p.cand.preference;
        }
    }
    if (maxPreference != OverloadPreference::kNormal) {
        std::vector<Prepared> kept;
        kept.reserve(prepared.size());
        bool suppressed = false;
        for (Prepared& p : prepared) {
            if (p.cand.preference == maxPreference) {
                kept.push_back(std::move(p));
            } else {
                suppressed = true;
            }
        }
        prepared = std::move(kept);
        res.resolvedPreference = maxPreference;
        res.suppressedLowerTier = suppressed;
    }

    std::vector<OverloadRankedCandidate> ranked;
    ranked.reserve(prepared.size());
    for (const auto& p : prepared) {
        const auto* fd = reg.store().getTypeDataAs<FunctionTypeData>(p.cand.declaredSig);
        EXPECT(fd != nullptr && "selectCallCandidate: candidate signature must be a function type");
        // C++ partial ordering at equal conversion sequences: a signature without non-fixed slots
        // (no C-variadic `...`, no type pack) is more specialized and wins.
        const bool hasNonFixedSlot = fd->variadicType != INVALID_TYPE_ID || fd->paramPackType != INVALID_TYPE_ID;
        ranked.push_back(OverloadRankedCandidate{getUnqualifiedType(p.cand.declaredSig), p.ranks, hasNonFixedSlot ? 1 : 0, p.generic, p.declIndex});
    }
    OverloadResolution best = chooseBestOverload(std::move(ranked));
    res.ambiguous = std::move(best.ambiguous);
    if (best.chosen == INVALID_TYPE_ID) {
        return res;
    }
    for (auto& p : prepared) {
        if (p.declIndex != best.chosenIndex) {
            continue;
        }
        res.chosen = best.chosen;
        res.chosenIndex = p.declIndex;
        res.targetDirected = !p.ded.targetBoundParams.empty();
        res.bindings = std::move(p.ded.bindings);
        // effectiveSig НЕ заполняется здесь — инстанцирование выполняет resolveCall (ниже).
        break;
    }
    return res;
}

/// ЕДИНЫЙ путь выбора и инстанцирования сигнатуры вызова для всех форм (free/method/operator/[]/()).
/// Селекция — read-only (`selectCallCandidate`); инстанцирование эффективной сигнатуры
/// (единственная запись в интернер) выполняется ТОЛЬКО для выбранного template-aware кандидата.
inline OverloadResolution resolveCall(TypeWriteContext ctx, std::span<const OverloadCandidate> candidates, const BoundFreeExtensionProvider& freeExtensions) {
    OverloadResolution res = selectCallCandidate(ctx.read, candidates, freeExtensions);
    if (res.chosen == INVALID_TYPE_ID) {
        return res; // NoMatch/Conflict/Unbound/ambiguous/pack-no-template диагностированы выше
    }
    EXPECT(res.chosenIndex < candidates.size() && "resolveCall: chosen index must be in-bounds");
    const OverloadCandidate& chosen = candidates[res.chosenIndex];
    if (chosen.templateAware) {
        // Неявный объект в инстанцирование сигнатуры не входит: `arguments` — объявленные
        // параметры, pack-развёртывание считается от них.
        std::vector<TypeId> declaredArgTypes = rankedDeclaredArgTypes(chosen);
        const std::span<const TypeId> declaredArgs(declaredArgTypes);
        res.effectiveSig = instantiateCallSignature(ctx, res.chosen, res.bindings, declaredArgs);
        if (res.effectiveSig != INVALID_TYPE_ID) {
            // Остаток проверяем только по СОБСТВЕННЫМ типовым параметрам объявленной сигнатуры:
            // подстановка может ввести «чужой» параметр объемлющего generic-контекста (`<U> g()`
            // вызывает `<T> f(x: T)` → `T := U`): он связан вне этого вызова и не является
            // невыведенным параметром калли. Это ПОСТ-подстановочная гарантия эффективной
            // сигнатуры; до-подстановочный `unifyTemplateSignature` отдельно отбирает кандидатов
            // по собственным параметрам объявленной сигнатуры (Unbound до выбора).
            std::vector<TypeId> ownParams;
            collectTemplateParams(ctx.read, res.chosen, ownParams);
            std::vector<TypeId> remaining;
            collectTemplateParams(ctx.read, res.effectiveSig, remaining);
            std::vector<TypeId> unresolved;
            for (const TypeId p : remaining) {
                const bool own =
                    std::any_of(ownParams.begin(), ownParams.end(), [&](TypeId declared) { return ctx.read.identity().sameSemanticType(p, declared); });
                if (own) {
                    unresolved.push_back(p);
                }
            }
            if (!unresolved.empty()) {
                res.effectiveSig = INVALID_TYPE_ID;
                res.failure = OverloadResolution::Failure::Unbound;
                res.failedParam = unresolved.front();
            }
        } else {
            // instantiateCallSignature fails only when a type-pack appears in a single-type
            // position (the return type) - that is NOT an undeduced parameter.
            res.failure = OverloadResolution::Failure::ReturnPack;
        }
    } else {
        res.effectiveSig = res.chosen;
    }
    if (res.effectiveSig != INVALID_TYPE_ID) {
        res.failure = OverloadResolution::Failure::None;
    }
    return res;
}

} // namespace trust
