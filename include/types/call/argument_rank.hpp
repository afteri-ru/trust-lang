#pragma once

// Шкала рангов неявной конверсии аргумента, `overloadConversionRank` и `OverloadArgument` —
// единственный владелец правила конверсии аргумента; им пользуются ранжирование перегрузок и
// целевая унификация (`template_unify.hpp`): голый типовой параметр, связанный целевым типом,
// проверяется конвертируемостью значения, а не каноническим равенством.

#include "types/type_read.hpp"
#include "types/func/fn_identity.hpp"
#include "types/group.hpp"
#include "types/type_subtype.hpp"
#include "types/type/ref_conversion.hpp"
#include "types/registry/type_predicates.hpp"
#include "types/call/function_type_match.hpp"
#include "types/type_id.hpp"
#include "types/typekind.hpp"
#include "types/names/type_names.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace trust {

/// Единая шкала рангов неявной конверсии аргумента. Тир — обычное упорядоченное перечисление
/// (`Tier`, порядок объявления = приоритет); числовой ранг вычисляется как
/// `rank = tier * kTierStride + width`, где width — вторичный ключ (ширина цели). Any-подобные —
/// последний тир: они остаются жизнеспособными, но никогда не побеждают конкретную конверсию.
namespace conversion_rank {

/// Тир неявной конверсии, от лучшего к худшему. Числовой порядок задаётся ПОРЯДКОМ объявления
/// (C++-модель; trust-специфичные Representation/AnyLike - в конце).
enum class Tier : uint8_t {
    kExact,          ///< точное совпадение Trust-типов
    kPromotion,      ///< integral/floating promotion (8/16 -> 32, float -> double)
    kWidening,       ///< расширение/смена знаковости к более широкому; derived -> base; AP widen
    kCrossNumeric,   ///< int -> float; machine number -> arbitrary precision
    kNarrowing,      ///< сужение / равная ширина со сменой знаковости / float -> int
    kRepresentation, ///< номинальный алиас <-> база для НЕчисловых типов (числовые - по underlying выше)
    kAnyLike,        ///< параметр/аргумент неизвестен или `:Any` (всегда последний)
};

/// Шаг между тирами: оставляет место для вторичного ключа (ширина цели, 0..255).
constexpr int kTierStride = 1000;
/// Конверсия невозможна (кандидат отбрасывается).
constexpr int kNotViable = -1;

/// Ранг = tier * stride + width (меньше - лучше). Ширина - вторичный ключ («более узкая цель
/// предпочтительнее», как в C++).
[[nodiscard]] constexpr int rank(Tier tier, int width = 0) noexcept {
    return static_cast<int>(tier) * kTierStride + width;
}
static_assert(kTierStride > 255, "tier stride must exceed the width secondary key");

} // namespace conversion_rank

/// Ранг конверсии аргумента (from) в параметр (to). `conversion_rank::kNotViable` = кандидат
/// нежизнеспособен; меньше - лучше. Exact сравнивается по НОМИНАЛЬНОЙ Trust-identity; числовые
/// тиры классифицируются по underlying (см. `conversion_rank`).
inline int overloadConversionRank(const TypeReadModel& reg, TypeId from, TypeId to) {
    // Неизвестный тип аргумента (ошибка уже диагностирована выше) не должен превращаться в
    // каскад: он остаётся жизнеспособным с низшим рангом. Нетипизированный параметр (`INVALID`
    // в сигнатуре) кодоген трактует как `:Any`, поэтому он также принимает всё.
    if (from == INVALID_TYPE_ID || to == INVALID_TYPE_ID || isAutoType(from, reg) || isAutoType(to, reg)) {
        return conversion_rank::rank(conversion_rank::Tier::kAnyLike);
    }
    // Ref-involved конверсия корня: разрешение/запрет — ЕДИНЫЙ вход `refConversionRule` ([reference.operation-contract]);
    // ранг ниже учитывает точные правила связывания (lvalue-привязка, pointee).
    bool refWrapFromValue = false;
    {
        const TypeId fromCanonical = reg.store().desugaredTypeId(from);
        const TypeId toCanonical = reg.store().desugaredTypeId(to);
        const std::optional<RefType> fromKind = typeRefOf(fromCanonical);
        const std::optional<RefType> toKind = typeRefOf(toCanonical);
        // Указатель на функцию → функциональное значение — отдельное правило совместимости
        // сигнатур (`functionValueTypesCompatible`), не ref-конверсия.
        const bool toFunctionalValue = !toKind.has_value() && reg.store().getTypeDataAs<FunctionTypeData>(toCanonical) != nullptr;
        // Цель `:Any` стирает любой тип, включая ссылочный: её принимает отдельное Any-правило ниже,
        // а ref-таблица описывает только конверсии между ссылочными видами/значением pointee.
        const bool toAny = isAnyType(to, reg);
        if (!toFunctionalValue && !toAny && (fromKind.has_value() || toKind.has_value())) {
            if (!refConversionRule(reg, from, to).allowed) {
                return conversion_rank::kNotViable;
            }
            // Value→ref wrap (owning/ptr-view) ранжируется ниже точного совпадения; нативный
            // `ref` обрабатывается ниже привязкой lvalue к pointee.
            refWrapFromValue = !fromKind.has_value() && toKind.has_value() && !isLvalueNativeRefKind(*toKind);
        }
    }
    if (refWrapFromValue) {
        // Обёртка значения в ссылку: ниже точного совпадения и ковариантности (`Base` vs `shared<Base>`).
        return conversion_rank::rank(conversion_rank::Tier::kRepresentation);
    }
    // Нативный ссылочный параметр (`@[reftype("ref")@]`/dependent, C++ `T&`): аргумент связывается
    // с lvalue-ссылкой на pointee (C++-binding lvalue→T&). Ранг — по pointee; прочие виды ссылок
    // (`ptr`/`rref`/`shared`/…) сохраняют собственную классификацию. Позволяет свободному
    // мутирующему оператору (`+=`) получать изменяемую ссылку-получателя ([fact.owner]: единая точка
    // ранжирования).
    {
        const std::optional<RefType> refKind = typeRefOf(reg.store().desugaredTypeId(to));
        if (refKind.has_value() && isLvalueNativeRefKind(*refKind)) {
            const TypeId pointee = reg.store().getPointeeType(reg.store().desugaredTypeId(to));
            if (pointee != INVALID_TYPE_ID) {
                const int pointeeRank = overloadConversionRank(reg, from, pointee);
                if (pointeeRank < 0) {
                    return pointeeRank;
                }
                // lvalue→T& связывается только reference-СОВМЕСТИМЫМ lvalue: арифметическая конверсия
                // (Int8→Int32 и т.п.) даёт ВРЕМЕННОЕ значение, а не ссылку — C++-биндинг невалиден, и
                // кодоген не вправе эмитить `static_cast<T&>(...)` между разными типами (TL-B008).
                const TypeId fromCanonical = reg.store().desugaredTypeId(from);
                const std::optional<RefType> fromKind = typeRefOf(fromCanonical);
                const TypeId fromBase = (fromKind.has_value() && isLvalueNativeRefKind(*fromKind)) ? reg.store().getPointeeType(fromCanonical) : from;
                if (fromBase != INVALID_TYPE_ID && isArithmeticGroup(reg.groupOf(fromBase)) && isArithmeticGroup(reg.groupOf(pointee)) &&
                    !reg.identity().sameSemanticType(fromBase, pointee)) {
                    return conversion_rank::kNotViable;
                }
                return pointeeRank;
            }
        }
    }
    // Аргумент-ссылка (`ref`/dependent view): чтение view даёт pointee (C++ lvalue→value). Зеркало
    // блока выше (ссылочный ПАРАМЕТР). Без него ref-аргумент не связывается с параметром-значением —
    // напр. `std::string::compare(ref string)` или `std::filesystem::path::compare(replacement)`.
    {
        const std::optional<RefType> fromKind = typeRefOf(reg.store().desugaredTypeId(from));
        if (fromKind.has_value() && isLvalueNativeRefKind(*fromKind)) {
            const TypeId pointee = reg.store().getPointeeType(reg.store().desugaredTypeId(from));
            if (pointee != INVALID_TYPE_ID) {
                return overloadConversionRank(reg, pointee, to);
            }
        }
    }
    const TypeId fc = reg.store().identityOf(from, TypeIdentityScope::kCanonical);
    const TypeId tc = reg.store().identityOf(to, TypeIdentityScope::kCanonical);
    // Exact match — НОМИНАЛЬНАЯ Trust-идентичность (пользовательский алиас отличен от базы;
    // встроенные representation-алиасы раскрываются). `:Any` — КОНКРЕТНЫЙ тип, поэтому
    // `Any -> Any` exact. Канонические fc/tc ниже используются и для классификации числовых
    // конверсий. Проверка `:Any`-правил идёт ПОСЛЕ exact.
    const FunctionIdentity& identity = reg.identity();
    if (identity.sameSemanticType(from, to)) {
        return conversion_rank::rank(conversion_rank::Tier::kExact);
    }
    // Функциональное значение-цель (`std::function<...>`) принимает адрес функции с совместимой
    // сигнатурой (C++-конверсия указателя/ссылки на функцию). Обратная конверсия НЕ разрешена:
    // функциональное значение (возможно, с захватами) не становится указателем на функцию.
    const TypeId toCanonical = reg.store().desugaredTypeId(to);
    if (!typeRefOf(toCanonical).has_value() && reg.store().getTypeDataAs<FunctionTypeData>(toCanonical) != nullptr) {
        if (const std::optional<TypeId> fromSignature = callableSignatureOf(reg, from);
            fromSignature.has_value() && functionValueTypesCompatible(reg, *fromSignature, to)) {
            return conversion_rank::rank(conversion_rank::Tier::kExact);
        }
    }
    if (isAnyType(to, reg)) {
        // Closure-значение нельзя положить в `:Any`: у анонимного closure-типа нет C++-имени для
        // trust-тега носителя (явная ошибка, не тихая подмена).
        if (reg.store().isClosureType(reg.store().desugaredTypeId(from))) {
            return conversion_rank::kNotViable;
        }
        return conversion_rank::rank(conversion_rank::Tier::kAnyLike); // параметр `:Any` принимает любой тип
    }
    // `:Any` — конкретный тип (`std::any`) БЕЗ неявной конверсии в другие типы: передача
    // Any-значения в конкретный параметр нежизнеспособна (явная конверсия на call-site -
    // отдельная функциональность, а не silent fallback).
    if (isAnyType(from, reg)) {
        return conversion_rank::kNotViable;
    }
    // Параметр Optional<T> принимает значение, конвертируемое во внутренний T
    // (`f(a? : Int32)` ← `5`), как assignment `Optional<T> ← T`.
    const auto* toOpt = reg.store().getTypeDataAs<NativeTemplateTypeData>(reg.store().desugaredTypeId(to));
    if (toOpt != nullptr && toOpt->templateOf != INVALID_TYPE_ID && toOpt->args.size() == 1) {
        const auto optionalBase = reg.findType(type::Optional);
        if (optionalBase.has_value() && reg.store().desugaredTypeId(toOpt->templateOf) == reg.store().desugaredTypeId(*optionalBase)) {
            return overloadConversionRank(reg, from, toOpt->args[0]);
        }
    }
    // Ковариантность умных/сырых ссылок: `shared<D>`→`shared<B>`, `ptr<D>`→`ptr<B>` (как
    // `std::shared_ptr<D>`→`std::shared_ptr<B>`); владение/control block сохраняются, динамический
    // тип не срезается. ЕДИНЫЙ владелец правила — `isCovariantRefConversion` (types/type_subtype.hpp);
    // второй реализации (локального блока) нет.
    if (isCovariantRefConversion(reg, fc, tc)) {
        return conversion_rank::rank(conversion_rank::Tier::kExact);
    }
    const Group fg = typeGroupOf(fc);
    const Group tg = typeGroupOf(tc);
    const uint8_t fw = typeDataOf(fc);
    const uint8_t tw = typeDataOf(tc);
    const bool fInt = (fg == Group::kIntegers || fg == Group::kUnsigned);
    const bool tInt = (tg == Group::kIntegers || tg == Group::kUnsigned);
    // Произвольная точность (BigInteger/Rational): машинное число → AP (конструктор, C++-неявно);
    // BigInteger→Rational - расширение, Rational→BigInteger - сужение.
    const bool fAP = (fg == Group::kArbitraryPrecision);
    const bool tAP = (tg == Group::kArbitraryPrecision);
    if (tAP) {
        const TypeId rat = reg.store().desugaredTypeId(reg.getType(type::Rational));
        if (fAP) {
            const bool fRat = (fc == rat);
            const bool tRat = (tc == rat);
            if (fRat && !tRat) {
                return conversion_rank::rank(conversion_rank::Tier::kNarrowing); // Rational -> BigInteger (сужение)
            }
            if (!fRat && tRat) {
                return conversion_rank::rank(conversion_rank::Tier::kWidening); // BigInteger -> Rational (расширение)
            }
            return conversion_rank::rank(conversion_rank::Tier::kWidening);
        }
        if (fInt || fg == Group::kNumbers || fg == Group::kLogical) {
            return conversion_rank::rank(conversion_rank::Tier::kCrossNumeric, fw); // машинное число -> BigInteger/Rational
        }
        return conversion_rank::kNotViable;
    }
    if (fAP) {
        return conversion_rank::kNotViable; // BigInteger/Rational -> конкретный машинный тип
    }
    // Числовые конверсии: модель ЗЕРКАЛИТ допустимые C++ неявные конверсии (включая сужение и
    // смену знаковости) - анализатор РЕШАЕТ, но не запрещает их. Ранг: exact < промоция <
    // расширение < int→float < сужение/знаковость. Меньше - лучше.
    if (fInt && tInt) {
        if (fg == tg && tw > fw) {
            const auto tier = (fw < 32 && tw >= 32) ? conversion_rank::Tier::kPromotion : conversion_rank::Tier::kWidening;
            return conversion_rank::rank(tier, tw);
        }
        if (fg != tg && tw > fw) {
            return conversion_rank::rank(conversion_rank::Tier::kWidening, tw); // к более широкому (смена знаковости)
        }
        return conversion_rank::rank(conversion_rank::Tier::kNarrowing, fw); // сужение или равная ширина
    }
    if (fg == Group::kNumbers && tg == Group::kNumbers) {
        return (tw > fw) ? conversion_rank::rank(conversion_rank::Tier::kPromotion, tw) : conversion_rank::rank(conversion_rank::Tier::kNarrowing, fw);
    }
    if (fInt && tg == Group::kNumbers) {
        return (tw >= fw) ? conversion_rank::rank(conversion_rank::Tier::kCrossNumeric, tw) : conversion_rank::rank(conversion_rank::Tier::kNarrowing, fw);
    }
    if (fg == Group::kNumbers && tInt) {
        return conversion_rank::rank(conversion_rank::Tier::kNarrowing, fw); // float -> int (C++-совместимо)
    }
    // Производный класс → базовый (C++-совместимое неявное преобразование): record- И НАТИВНЫЕ
    // классы (объявленные C++-базы: `std::out_of_range <: std::logic_error`, пользовательский
    // наследник нативного базового). Равенство/отсутствие баз обрабатываются как прежде.
    if (reg.store().isRecordType(fc) || reg.store().isNativeClassType(fc)) {
        std::vector<TypeId> pending;
        for (const BaseClass& base : reg.store().basesOf(fc)) {
            pending.push_back(base.type);
        }
        // visited: наследование может быть ромбовидным (и в пределе циклическим) - без защиты
        // обход повторяет базовые классы экспоненциально/зацикливается.
        std::vector<TypeId> visited;
        while (!pending.empty()) {
            const TypeId b = reg.store().desugaredTypeId(pending.back());
            pending.pop_back();
            bool seen = false;
            for (const TypeId v : visited) {
                if (v == b) {
                    seen = true;
                    break;
                }
            }
            if (seen) {
                continue;
            }
            visited.push_back(b);
            if (b == tc) {
                return conversion_rank::rank(conversion_rank::Tier::kWidening); // derived -> base
            }
            for (const BaseClass& base : reg.store().basesOf(b)) {
                pending.push_back(base.type);
            }
        }
    }
    // Встроенный производный тип → его абстрактный builtin (`std::string` → `:std::basic_string`, `Array` → `:Array`,
    // `Tensor` → `:Tensor`): derived→base той же C++-модели, что и Record выше (неявный объект
    // метода/расширения, объявленного на абстрактном контейнере). Единственный владелец отношения —
    // `BuiltinRegistry::abstractBuiltinOf`.
    if (const TypeId abstractOwner = reg.builtins().abstractBuiltinOf(fc);
        abstractOwner != INVALID_TYPE_ID && reg.store().desugaredTypeId(abstractOwner) == tc) {
        return conversion_rank::rank(conversion_rank::Tier::kWidening);
    }
    // Номинальный алиас и его представление совпадают (fc == tc), но Trust-типы различны:
    // конверсия представления (record/прочие нечисловые алиасы); хуже любой числовой.
    // Строковый литерал → элемент-`Char` СВОЕЙ семьи: конверсия реализуется в месте использования
    // (только односимвольный литерал — её проверяет постконтроль `checkArgumentFamilyMismatch`).
    // Тир ниже exact, поэтому строковая перегрузка (`std::basic_string<Elem>`) всегда предпочтительнее; несемейные
    // группы и неустановленное семейство (Data=0 у `std::basic_string<T>`) — нежизнеспособны.
    if (fg == Group::kStrings && tg == Group::kChars) {
        const std::uint8_t fromFam = reg.store().stringFamilyOf(fc);
        const std::uint8_t toFam = reg.store().stringFamilyCodeOf(tc);
        if (fromFam != 0 && fromFam == toFam) {
            return conversion_rank::rank(conversion_rank::Tier::kRepresentation);
        }
    }
    if (fc == tc) {
        return conversion_rank::rank(conversion_rank::Tier::kRepresentation);
    }
    return conversion_rank::kNotViable; // несовместимые категории
}

/// Один кандидат вызова. Форма вызова (свободная функция/метод/оператор) влияет только на
/// СПОСОБ заполнения `arguments` (позиционно или после named/default binding) и на флаг
/// `templateAware`; сам выбор — один алгоритм для всех форм.
/// Один аргумент кандидата: тип значения + целевой тип параметра в его СЛОТЕ.
/// `ranked=false` — подставленный default (в C++ conversion ranking не участвует, но остаётся
/// в каноническом списке для эмиссии полного вызова).
struct OverloadArgument {
    TypeId type{INVALID_TYPE_ID};
    TypeId target{INVALID_TYPE_ID};
    bool ranked = true;
    /// Элемент-тип ОДНОСИМВОЛЬНОГО строкового литерала в этой позиции (INVALID — не такой литерал).
    /// Факт о позиции, а не о типе: используется tie-break'ом `overloadArgumentRank` (Char/std::string).
    TypeId charLiteralElement{INVALID_TYPE_ID};
};

/// Ранг конверсии аргумента с учётом односимвольного строкового литерала (Char/std::string).
/// Литерал длины 1 (`arg.charLiteralElement` — его элемент-тип СВОЕЙ семьи) неявно конвертируется и в
/// `Char` СВОЕЙ семьи (эта цель становится ТОЧНОЙ), и в свою строку (`std::string`, тоже exact) — если
/// присутствуют ОБЕ перегрузки, выбор НЕОДНОЗНАЧЕН (ошибка), а не «тихий» каст: ранги Char- и
/// string-цели в этом случае равны. Длина >1 флага не ставит → идёт общим путём (побеждает `std::string`).
inline int overloadArgumentRank(const TypeReadModel& reg, const OverloadArgument& arg, TypeId target) {
    if (arg.charLiteralElement != INVALID_TYPE_ID) {
        const TypeId tc = reg.store().desugaredTypeId(target);
        const Group tg = typeGroupOf(tc);
        const std::uint8_t family = reg.store().stringFamilyCodeOf(arg.charLiteralElement);
        // `ptr<const Char>` — НЕ `Char`-цель: ссылочный узел наследует группу pointee, поэтому
        // одиночный символ не должен давать ему точный ранг (иначе C-строковая перегрузка
        // неразличима со строковой; литерал связывается со строкой).
        const std::optional<RefType> targetRef = typeRefOf(tc);
        const bool targetIsPointer = targetRef.has_value() && *targetRef == RefType::kPtr;
        if (!targetIsPointer && family != 0 && tg == Group::kChars && reg.store().stringFamilyCodeOf(tc) == family) {
            return conversion_rank::rank(conversion_rank::Tier::kExact);
        }
        // Строковая цель своей семьи для односимвольного литерала — ТОЧНОЕ совпадение (литерал
        // принадлежит `std::string` семьи); pointer/ref-цель (`ptr<const Char>`) ранжируется ниже
        // (kRepresentation) — иначе строковая и C-строковая перегрузки неразличимы.
        if (family != 0 && tg == Group::kStrings) {
            const std::uint8_t targetFamily = reg.store().stringFamilyOf(tc);
            if (targetFamily == 0 || targetFamily == family) {
                return conversion_rank::rank(conversion_rank::Tier::kExact);
            }
        }
    }
    return overloadConversionRank(reg, arg.type, target);
}

} // namespace trust
