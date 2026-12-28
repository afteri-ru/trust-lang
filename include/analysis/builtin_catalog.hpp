// Нейтральный каталог идентичности встроенных (компиляторных) вызываемых операций.
//
// Единое пространство идентичности встроенных операций ([call.single-entity-and-axes]): intrinsic, runtime-символы
// (в т.ч. формат-функции `trust::formatPrintf`/`trust::formatDynamic`), синтетические объявления
// tensor-методов и целевой функции `std::format`. Каталог — compile-time seed-метаданные
// (имя/дискриминатор и детерминированный синтетический `DeclId`), аналог `Builtin::Info`/`Builtin::ID`
// в Clang и `LangItem` в Rust. Вид операции в рантайме хранится в записи `Callable` (единый реестр `types`):
// `BuiltinOp` (intrinsic/runtime-символ) либо синтетический `CallableOverload` (tensor-методы,
// `std::format`); отдельного «второго владельца» вида операции нет.
//
// Целевые C++-факты (C++-символ, include-заголовки) в каталог НЕ входят ([target.facts-owner]): они принадлежат
// `target` (`target/runtime_symbols.hpp` и т.п.) и связаны с идентичностью по типизированному id.
#pragma once

#include "location/decl_id.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace trust {

/// Семейство встроенной операции (`BuiltinOp`), хранимое в записи `Callable` по `DeclId`.
enum class BuiltinOpKind : std::uint8_t {
    kIntrinsic,     ///< компиляторно-разворачиваемый интринсик языка
    kRuntimeSymbol, ///< обычная функция с целевым C++-символом (runtime/стандартная библиотека)
};

/// Понижение аргументов вызываемой сущности — свойство записи `Callable` ([call.single-entity-and-axes]): специальная
/// обработка аргументов (print/format) выводится из ВЫБРАННОЙ функции, а не из формы вызова.
/// `kDeclared`: приведения материализует семантика по `effectiveSignature` (`CallResolution::argumentCasts`).
/// `kPassthrough`/`kPrintFormatArgs`: `argumentCasts` не материализуются (аргументы понижает
/// кодоген/семантика конкретной операции), правило эмиссии — из значения перечисления.
enum class ArgumentLowering : std::uint8_t {
    kDeclared,        ///< обычный объявленный вызов: аргументы и приведения по `effectiveSignature`
    kPassthrough,     ///< аргументы передаются как есть (variadic-runtime: `trust::formatPrintf`)
    kPrintFormatArgs, ///< print-рендер (`trust::printArg`) всех аргументов, КРОМЕ аргумента 0
                      ///< (контракт `std::format`/`formatDynamic`: формат-строка — первый аргумент)
};

/// Вид сигнатуры, материализуемой для встроенной вызываемой операции (единый дескриптор, [call.single-entity-and-axes]).
/// `kNone` — компиляторная операция без функции-сигнатуры (intrinsic) либо сигнатура не
/// материализуется (объявление-цель принадлежит целевому контракту).
enum class BuiltinSignatureKind : std::uint8_t {
    kNone,          ///< сигнатура не материализуется (intrinsic/прочий runtime-символ)
    kPrintVariadic, ///< `(fmt, Auto...) -> Void` (печать)
    kFormatPrintf,  ///< `(fmt: std::string, Auto...) -> std::string` (printf-грамматика, C++17)
    kFormatDynamic, ///< `(fmt, Auto...) -> fmt` (runtime-строка, C++20)
};

/// Проверочный хук встроенной вызываемой операции (единый дескриптор, [call.single-entity-and-axes]): потребитель
/// (типер/верификатор) выбирает проверку по значению, а не по тексту callee.
enum class BuiltinCheckerKind : std::uint8_t {
    kNone,
    kPrintFormat,     ///< печать: формат-строка — литерал std::string/std::wstring std::format-грамматики
    kIntrinsicAssert, ///< `trust::intrinsic_assert`: условие/сообщение/формат
};

// ---------------------------------------------------------------------------------------------
// Интринсики языка.
// ЕДИНСТВЕННОЕ место описания каждого интринсика: id, имя вызова и заголовки.
//   _(Id, "trust::intrinsic_<name>", "@заголовок", ...)
// ---------------------------------------------------------------------------------------------
#define TRUST_INTRINSICS(_)                                                                                                                              \
    _(kTrustAssert, "trust::intrinsic_assert", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kIntrinsicAssert, "@trust/assert.hpp")                   \
    _(kTrustStackCheck, "trust::intrinsic_stack_check", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")                \
    _(kTrustStackCheckLimit, "trust::intrinsic_stack_check_limit", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")     \
    _(kTrustStackCheckReserve, "trust::intrinsic_stack_check_reserve", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp") \
    /* Явные функции контроля стека (вызовы в коде): trust-имена без '%'. */                                                                             \
    _(kStackCheckCall, "trust_stack_check", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")                            \
    _(kStackCheckSetReserve, "trust_stack_check_set_reserve", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")          \
    _(kStackCheckGetReserve, "trust_stack_check_get_reserve", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")          \
    _(kStackCheckGetLimit, "trust_stack_check_get_limit", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")              \
    _(kStackCheckSetLimit, "trust_stack_check_set_limit", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/stack_check.hpp")              \
    /* Compile-time размер/выравнивание: делегируется целевому C++ ([fact.delegated]/[target.facts-owner]), результат UInt64. */                         \
    _(kSizeof, "_sizeof_", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/type_capabilities.hpp")                                       \
    _(kAlignof, "_alignof_", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/type_capabilities.hpp")                                     \
    /* Ленивый условный выбор значения: компиляторно-разворачиваемый в C++ `cond ? a : b`. */                                                            \
    _(kIif, "_iif_", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@trust/type_capabilities.hpp")                                             \
    /* Самоадресация (K1): доступны в методе класса с @[enable_shared_from_this@]. */                                                                    \
    _(kSharedFromThis, "shared_from_this", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@stdlib/trusted-cpp.hpp")                            \
    _(kWeakFromThis, "weak_from_this", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@stdlib/trusted-cpp.hpp")                                \
    /* Явная смена вида владения (promote/demote): опустошают источник (move-out). */                                                                    \
    _(kToShared, "to_shared", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@stdlib/trusted-cpp.hpp")                                         \
    _(kToUnique, "to_unique", BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone, "@stdlib/trusted-cpp.hpp")

/// Типизированные идентификаторы интринсиков (генерируются из списка).
enum class IntrinsicId : std::uint8_t {
#define INTR_ENUM(name, sym, ...) name,
    TRUST_INTRINSICS(INTR_ENUM)
#undef INTR_ENUM
        kCount,
};

// Массивы заголовков интринсиков (по одному на интринсик; генерируются из списка).
#define INTR_HEADERS(name, sym, sig, checker, ...) inline constexpr const std::string_view kIntrinsicHeaders##name[] = {__VA_ARGS__};
TRUST_INTRINSICS(INTR_HEADERS)
#undef INTR_HEADERS

/// Единый источник строкового имени интринсика (генерируется из списка).
constexpr std::string_view intrinsicName(IntrinsicId id) {
    switch (id) {
#define INTR_NAME(name, sym, sig, checker, ...) \
    case IntrinsicId::name:                     \
        return sym;
        TRUST_INTRINSICS(INTR_NAME)
#undef INTR_NAME
    case IntrinsicId::kCount:
        break;
    }
    return "";
}

/// Заголовки рантайм-заголовков, требуемые реализацией интринсика (генерируются из списка).
constexpr std::span<const std::string_view> intrinsicHeaders(IntrinsicId id) {
    switch (id) {
#define INTR_HEADERS_CASE(name, sym, sig, checker, ...) \
    case IntrinsicId::name:                             \
        return kIntrinsicHeaders##name;
        TRUST_INTRINSICS(INTR_HEADERS_CASE)
#undef INTR_HEADERS_CASE
    case IntrinsicId::kCount:
        break;
    }
    return {};
}

/// Вид сигнатуры интринсика (единый дескриптор, генерируется из списка).
constexpr BuiltinSignatureKind intrinsicSignatureKind(IntrinsicId id) noexcept {
    switch (id) {
#define INTR_SIG(name, sym, sig, ...) \
    case IntrinsicId::name:           \
        return sig;
        TRUST_INTRINSICS(INTR_SIG)
#undef INTR_SIG
    case IntrinsicId::kCount:
        break;
    }
    return BuiltinSignatureKind::kNone;
}

/// Проверочный хук интринсика (единый дескриптор, генерируется из списка).
constexpr BuiltinCheckerKind intrinsicChecker(IntrinsicId id) noexcept {
    switch (id) {
#define INTR_CHECK(name, sym, sig, checker, ...) \
    case IntrinsicId::name:                      \
        return checker;
        TRUST_INTRINSICS(INTR_CHECK)
#undef INTR_CHECK
    case IntrinsicId::kCount:
        break;
    }
    return BuiltinCheckerKind::kNone;
}

/// Находит id интринсика по точному имени. Интринсик - НЕ нативная функция (без префикса '%'),
/// поэтому имя сопоставляется дословно. nullopt - имя не интринсик.
constexpr std::optional<IntrinsicId> findIntrinsicByName(std::string_view name) {
    for (size_t i = 0; i < static_cast<size_t>(IntrinsicId::kCount); ++i) {
        const auto id = static_cast<IntrinsicId>(i);
        if (intrinsicName(id) == name) {
            return id;
        }
    }
    return std::nullopt;
}

/// Идентичность интринсика (`CallableId`): детерминированный синтетический `DeclId` — владелец
/// каталог интринсиков ([call.single-entity-and-axes]/[determinism.reproducibility]).
[[nodiscard]] inline DeclId intrinsicDeclId(IntrinsicId id) noexcept {
    return syntheticDeclId(builtinSyntheticOwnerHash(), "intrinsic:" + std::string(intrinsicName(id)));
}

// Компайлтайм-инварианты таблицы: у каждого интринсика непустые имя и заголовки.
#define INTR_ASSERT(name, sym, sig, checker, ...)          \
    static_assert(intrinsicName(IntrinsicId::name) != ""); \
    static_assert(!intrinsicHeaders(IntrinsicId::name).empty());
TRUST_INTRINSICS(INTR_ASSERT)
#undef INTR_ASSERT

// ---------------------------------------------------------------------------------------------
// Runtime-символы: языковая идентичность (имя в trust-коде + `DeclId`). C++-символ и заголовки —
// целевые факты `target/runtime_symbols.hpp` (ключ — тот же `RuntimeSymbolId`, [target.facts-owner]).
// Инвариант: только не-типовые функции (типы регистрируются через builtin-типы, не здесь).
// ---------------------------------------------------------------------------------------------
#define TRUST_RUNTIME_SYMBOL_IDS(_)                                                                                                         \
    _(kTrustAbort, "_abort_", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)                          \
    _(kFormatMessage, "trust::formatMessage", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)          \
    _(kTrustPrint, "_print_", ArgumentLowering::kPrintFormatArgs, BuiltinSignatureKind::kPrintVariadic, BuiltinCheckerKind::kPrintFormat)   \
    _(kTrustPrintErr, "_eprint_", ArgumentLowering::kPrintFormatArgs, BuiltinSignatureKind::kPrintVariadic, BuiltinCheckerKind::kNone)      \
    _(kCheckedCast, "trust::checked_cast", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)             \
    _(kAnyTo, "trust::any_to", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)                         \
    _(kSeqAt, "trust::seq_at", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)                         \
    _(kSeqSlice, "trust::seq_slice", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)                   \
    _(kAnyToBool, "trust::anyToBool", ArgumentLowering::kDeclared, BuiltinSignatureKind::kNone, BuiltinCheckerKind::kNone)                  \
    _(kFormatPrintf, "trust::formatPrintf", ArgumentLowering::kPassthrough, BuiltinSignatureKind::kFormatPrintf, BuiltinCheckerKind::kNone) \
    _(kFormatDynamic, "trust::formatDynamic", ArgumentLowering::kPrintFormatArgs, BuiltinSignatureKind::kFormatDynamic, BuiltinCheckerKind::kNone)

/// Типизированные идентификаторы рантайм-символов (генерируются из списка).
enum class RuntimeSymbolId : uint8_t {
#define RS_ID_ENUM(name, src, ...) name,
    TRUST_RUNTIME_SYMBOL_IDS(RS_ID_ENUM)
#undef RS_ID_ENUM
        kCount,
};

/// Единый источник имён рантайм-символов в trust-коде (генерируется из списка).
constexpr std::string_view runtimeSymbolSourceName(RuntimeSymbolId id) {
    switch (id) {
#define RS_SRC_NAME(name, src, ...) \
    case RuntimeSymbolId::name:     \
        return src;
        TRUST_RUNTIME_SYMBOL_IDS(RS_SRC_NAME)
#undef RS_SRC_NAME
    case RuntimeSymbolId::kCount:
        break;
    }
    return "";
}

/// Вид сигнатуры рантайм-символа (единый дескриптор, генерируется из списка).
constexpr BuiltinSignatureKind runtimeSymbolSignatureKind(RuntimeSymbolId id) noexcept {
    switch (id) {
#define RS_SIG(name, src, lowering, sig, ...) \
    case RuntimeSymbolId::name:               \
        return sig;
        TRUST_RUNTIME_SYMBOL_IDS(RS_SIG)
#undef RS_SIG
    case RuntimeSymbolId::kCount:
        break;
    }
    return BuiltinSignatureKind::kNone;
}

/// Проверочный хук рантайм-символа (единый дескриптор, генерируется из списка).
constexpr BuiltinCheckerKind runtimeSymbolChecker(RuntimeSymbolId id) noexcept {
    switch (id) {
#define RS_CHECK(name, src, lowering, sig, checker) \
    case RuntimeSymbolId::name:                     \
        return checker;
        TRUST_RUNTIME_SYMBOL_IDS(RS_CHECK)
#undef RS_CHECK
    case RuntimeSymbolId::kCount:
        break;
    }
    return BuiltinCheckerKind::kNone;
}

/// Находит id рантайм-символа по имени в trust-коде (точное совпадение). nullopt - не символ.
constexpr std::optional<RuntimeSymbolId> findRuntimeSymbolBySourceName(std::string_view name) {
    for (size_t i = 0; i < static_cast<size_t>(RuntimeSymbolId::kCount); ++i) {
        const auto id = static_cast<RuntimeSymbolId>(i);
        if (runtimeSymbolSourceName(id) == name) {
            return id;
        }
    }
    return std::nullopt;
}

/// Идентичность рантайм-символа (`CallableId`): синтетический `DeclId` — владелец каталог.
[[nodiscard]] inline DeclId runtimeSymbolDeclId(RuntimeSymbolId id) noexcept {
    return syntheticDeclId(builtinSyntheticOwnerHash(), "runtime.symbol:" + std::string(runtimeSymbolSourceName(id)));
}

/// Понижение аргументов рантайм-символа (seed-метаданные каталога; копируется в запись
/// `Callable` при сиде). `std::format` — синтетическое объявление, его lowering задаёт seed `types`.
constexpr ArgumentLowering runtimeSymbolArgumentLowering(RuntimeSymbolId id) noexcept {
    switch (id) {
#define RS_LOWERING(name, src, lowering, ...) \
    case RuntimeSymbolId::name:               \
        return lowering;
        TRUST_RUNTIME_SYMBOL_IDS(RS_LOWERING)
#undef RS_LOWERING
    case RuntimeSymbolId::kCount:
        break;
    }
    return ArgumentLowering::kDeclared;
}

// Компайлтайм-инварианты таблицы: каждый рантайм-символ имеет непустое имя.
#define RS_ID_ASSERT(name, src, ...) static_assert(runtimeSymbolSourceName(RuntimeSymbolId::name) != "");
TRUST_RUNTIME_SYMBOL_IDS(RS_ID_ASSERT)
#undef RS_ID_ASSERT

/// Единый дескриптор встроенной вызываемой сущности ([call.single-entity-and-axes]): идентичность и операция (strict
/// sum-type). Категория, исходное имя, вид сигнатуры, понижение аргументов и проверочный хук — его
/// проекции из X-macro каталога; второго описания нет.
struct BuiltinCallableDescriptor {
    DeclId decl{};
    std::variant<IntrinsicId, RuntimeSymbolId> operation;

    BuiltinCallableDescriptor() = delete;
    BuiltinCallableDescriptor(DeclId decl_, IntrinsicId id_)
    : decl(decl_)
    , operation(id_) {}
    BuiltinCallableDescriptor(DeclId decl_, RuntimeSymbolId id_)
    : decl(decl_)
    , operation(id_) {}

    [[nodiscard]] BuiltinOpKind kind() const noexcept {
        return std::holds_alternative<IntrinsicId>(operation) ? BuiltinOpKind::kIntrinsic : BuiltinOpKind::kRuntimeSymbol;
    }
    [[nodiscard]] std::optional<IntrinsicId> intrinsic() const noexcept {
        const IntrinsicId* id = std::get_if<IntrinsicId>(&operation);
        return id != nullptr ? std::optional<IntrinsicId>(*id) : std::nullopt;
    }
    [[nodiscard]] std::optional<RuntimeSymbolId> runtime() const noexcept {
        const RuntimeSymbolId* id = std::get_if<RuntimeSymbolId>(&operation);
        return id != nullptr ? std::optional<RuntimeSymbolId>(*id) : std::nullopt;
    }
    [[nodiscard]] std::string_view sourceName() const noexcept {
        const IntrinsicId* iid = std::get_if<IntrinsicId>(&operation);
        return iid != nullptr ? intrinsicName(*iid) : runtimeSymbolSourceName(std::get<RuntimeSymbolId>(operation));
    }
    [[nodiscard]] BuiltinSignatureKind signature() const noexcept {
        const IntrinsicId* iid = std::get_if<IntrinsicId>(&operation);
        return iid != nullptr ? intrinsicSignatureKind(*iid) : runtimeSymbolSignatureKind(std::get<RuntimeSymbolId>(operation));
    }
    [[nodiscard]] BuiltinCheckerKind checker() const noexcept {
        const IntrinsicId* iid = std::get_if<IntrinsicId>(&operation);
        return iid != nullptr ? intrinsicChecker(*iid) : runtimeSymbolChecker(std::get<RuntimeSymbolId>(operation));
    }
    [[nodiscard]] ArgumentLowering lowering() const noexcept {
        const RuntimeSymbolId* rid = std::get_if<RuntimeSymbolId>(&operation);
        return rid != nullptr ? runtimeSymbolArgumentLowering(*rid) : ArgumentLowering::kDeclared;
    }
};

/// Дескриптор встроенной операции по детерминированному `DeclId` ([call.single-entity-and-axes]: категория читается по
/// идентичности, не по тексту callee). nullopt — id не встроенная операция.
[[nodiscard]] inline std::optional<BuiltinCallableDescriptor> builtinCallableOfDecl(DeclId decl) {
    if (!decl.isValid()) {
        return std::nullopt;
    }
    for (size_t i = 0; i < static_cast<size_t>(IntrinsicId::kCount); ++i) {
        const auto id = static_cast<IntrinsicId>(i);
        if (intrinsicDeclId(id) == decl) {
            return BuiltinCallableDescriptor{decl, id};
        }
    }
    for (size_t i = 0; i < static_cast<size_t>(RuntimeSymbolId::kCount); ++i) {
        const auto id = static_cast<RuntimeSymbolId>(i);
        if (runtimeSymbolDeclId(id) == decl) {
            return BuiltinCallableDescriptor{decl, id};
        }
    }
    return std::nullopt;
}

/// Дескриптор встроенной операции по имени в trust-коде — единая точка поиска имени builtin
/// (name resolution); nullopt — имя не встроенная операция.
[[nodiscard]] inline std::optional<BuiltinCallableDescriptor> builtinCallableByName(std::string_view name) {
    if (const auto intrinsic = findIntrinsicByName(name)) {
        return builtinCallableOfDecl(intrinsicDeclId(*intrinsic));
    }
    if (const auto runtime = findRuntimeSymbolBySourceName(name)) {
        return builtinCallableOfDecl(runtimeSymbolDeclId(*runtime));
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Обычные целевые функции (не runtime-символы): синтетические объявления, чьи C++-имя/include
// принадлежат целевому контракту (`target/decl_cpp_facts.hpp`). Формат-вызов выбирает
// `std::format` как обычный callee.
// ---------------------------------------------------------------------------------------------
[[nodiscard]] inline DeclId builtinStdFormatDeclId() noexcept {
    return syntheticDeclId(builtinSyntheticOwnerHash(), "target.function:std::format");
}

// ---------------------------------------------------------------------------------------------
// Встроенные tensor-методы с формо-зависимой сигнатурой: зарегистрированы методами абстрактных
// `:Tensor`/`:SparseTensor` в `MethodTable` (`signatureDependent`), выбор — общий method-путь.
// Единый список — источник и `TensorMethodId`, и имён: добавление метода без обработчика в
// `semantic/typer/tensor_method_signature` — ошибка компиляции (`-Werror=switch-enum`), а не
// ложная диагностика.
// ---------------------------------------------------------------------------------------------
#define TRUST_BUILTIN_TENSOR_METHODS(_) \
    _(kSum, sum)                        \
    _(kMatmul, matmul)                  \
    _(kReshape, reshape)                \
    _(kAbs, abs)                        \
    _(kExp, exp)                        \
    _(kLog, log)                        \
    _(kSqrt, sqrt)                      \
    _(kNeg, neg)                        \
    _(kMax, max)                        \
    _(kMin, min)                        \
    _(kMean, mean)                      \
    _(kTranspose, transpose)            \
    _(kFlatten, flatten)                \
    _(kSqueeze, squeeze)                \
    _(kUnsqueeze, unsqueeze)            \
    _(kToSparse, toSparse)              \
    _(kToDense, toDense)

/// Типизированный идентификатор встроенного tensor-метода (генерируется из единого списка).
enum class TensorMethodId : std::uint8_t {
#define TENSOR_METHOD_ENUM(tag, name) tag,
    TRUST_BUILTIN_TENSOR_METHODS(TENSOR_METHOD_ENUM)
#undef TENSOR_METHOD_ENUM
        kCount,
};

/// Единый источник имени tensor-метода по id (генерируется из списка).
constexpr std::string_view tensorMethodName(TensorMethodId id) noexcept {
    switch (id) {
#define TENSOR_METHOD_NAME(tag, name) \
    case TensorMethodId::tag:         \
        return #name;
        TRUST_BUILTIN_TENSOR_METHODS(TENSOR_METHOD_NAME)
#undef TENSOR_METHOD_NAME
    case TensorMethodId::kCount:
        break;
    }
    return "";
}

/// Находит id tensor-метода по trust-имени; nullopt — имя не встроенный tensor-метод.
[[nodiscard]] inline std::optional<TensorMethodId> findTensorMethodByName(std::string_view name) noexcept {
    for (size_t i = 0; i < static_cast<size_t>(TensorMethodId::kCount); ++i) {
        const auto id = static_cast<TensorMethodId>(i);
        if (tensorMethodName(id) == name) {
            return id;
        }
    }
    return std::nullopt;
}

#define TRUST_BUILTIN_TENSOR_METHOD_ENTRY(tag, name) std::string_view{#name},
inline constexpr std::string_view kBuiltinTensorMethodNames[] = {TRUST_BUILTIN_TENSOR_METHODS(TRUST_BUILTIN_TENSOR_METHOD_ENTRY)};
#undef TRUST_BUILTIN_TENSOR_METHOD_ENTRY
#undef TRUST_BUILTIN_TENSOR_METHODS

[[nodiscard]] inline std::span<const std::string_view> builtinTensorMethodNames() noexcept {
    return kBuiltinTensorMethodNames;
}

/// `DeclId` встроенного tensor-метода по его trust-имени; невалидный id — имя не встроенный метод.
[[nodiscard]] inline DeclId builtinTensorMethodDeclId(std::string_view name) noexcept {
    if (!findTensorMethodByName(name).has_value()) {
        return DeclId{};
    }
    return syntheticDeclId(builtinSyntheticOwnerHash(), "tensor.method." + std::string(name));
}

/// Обратный lookup: типизированный id встроенного tensor-метода по его `DeclId` ([call.single-entity-and-axes]: вид
/// записи `Callable` читается по идентичности, а не по тексту вызова). nullopt — идентичность
/// не является tensor-методом.
[[nodiscard]] inline std::optional<TensorMethodId> tensorMethodIdOfDecl(DeclId decl) noexcept {
    if (!decl.isValid()) {
        return std::nullopt;
    }
    for (const std::string_view name : builtinTensorMethodNames()) {
        if (builtinTensorMethodDeclId(name) == decl) {
            return findTensorMethodByName(name);
        }
    }
    return std::nullopt;
}

} // namespace trust
