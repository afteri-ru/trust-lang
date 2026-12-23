// Целевые C++-факты рантайм-символов ([target.facts-owner]): C++-символ и include-заголовки.
//
// Языковая идентичность рантайм-символа (RuntimeSymbolId, имя в trust-коде, синтетический DeclId)
// принадлежит нейтральному каталогу `analysis/builtin_catalog.hpp`. Здесь — только целевая
// проекция: соответствие `RuntimeSymbolId → {C++-символ, заголовки}`. Ключ — типизированный id,
// не ordinal-индекс ([fact.no-ordinal-coupling]).
// Организован как X-macro: определения (id, C++-символ, заголовки) и функции доступа находятся
// в одном списке TRUST_RUNTIME_SYMBOLS; массивы заголовков и функции доступа генерируются
// автоматически. Опечатка в имени символа - ошибка компиляции, а не «молчаливый» пропуск инклуда.
// ВАЖНО (инвариант): рантайм-символы - ТОЛЬКО не-типовые функции. Типы, чья реализация живёт в
// trust-runtime (Dict, Rational, BigInteger), регистрируются через registerBuiltinType и НЕ должны
// дублироваться здесь.
#pragma once

#include "analysis/builtin_catalog.hpp"
#include "location/decl_id.hpp"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

// ЕДИНСТВЕННОЕ место целевой проекции каждого рантайм-символа: id, C++-символ и набор заголовков
// (директивы с '@', полное транзитивное замыкание). Формат записи:
//   _(Id, "C++-символ", "@заголовок", ...)
// Множество id задаёт каталог идентичности `analysis/builtin_catalog.hpp` (RuntimeSymbolId).
#define TRUST_RUNTIME_SYMBOLS(_)                                                                                                     \
    _(kTrustAbort, "trust::_abort_", "@trust/assert.hpp")                                                                            \
    _(kFormatMessage, "trust::formatMessage", "@trust/assert.hpp")                                                                   \
    _(kTrustPrint, "trust::_print_", "@trust/io.hpp")                                                                                \
    _(kTrustPrintErr, "trust::_eprint_", "@trust/io.hpp")                                                                            \
    _(kCheckedCast, "trust::checked_cast", "@trust/checked_cast.hpp", "@trust/assert.hpp")                                           \
    _(kAnyTo, "trust::any_to", "@trust/any_convert.hpp", "@stdlib/builtin/dict.hpp", "@trust/checked_cast.hpp", "@trust/assert.hpp") \
    _(kSeqAt, "trust::seq_at", "@trust/sequence_access.hpp")                                                                         \
    _(kSeqSlice, "trust::seq_slice", "@trust/sequence_access.hpp")                                                                   \
    _(kAnyToBool, "trust::anyToBool", "@trust/any_convert.hpp", "@stdlib/builtin/dict.hpp", "@trust/assert.hpp")                     \
    _(kFormatPrintf, "trust::formatPrintf", "@trust/format_runtime.hpp")                                                             \
    _(kFormatDynamic, "trust::formatDynamic", "@trust/format_runtime.hpp")

// Массивы заголовков рантайм-символов (по одному на символ; генерируются из списка).
#define RS_HEADERS(name, sym, ...) inline constexpr const std::string_view kRuntimeSymHeaders##name[] = {__VA_ARGS__};
TRUST_RUNTIME_SYMBOLS(RS_HEADERS)
#undef RS_HEADERS

/// Единый источник C++-имён рантайм-символов (генерируется из списка).
constexpr std::string_view runtimeSymbolName(RuntimeSymbolId id) {
    switch (id) {
#define RS_NAME(name, sym, ...) \
    case RuntimeSymbolId::name: \
        return sym;
        TRUST_RUNTIME_SYMBOLS(RS_NAME)
#undef RS_NAME
    case RuntimeSymbolId::kCount:
        break;
    }
    return "";
}

/// Полное транзитивное замыкание заголовков рантайм-символа (генерируется из списка).
constexpr std::span<const std::string_view> runtimeSymbolHeaders(RuntimeSymbolId id) {
    switch (id) {
#define RS_HEADERS_CASE(name, sym, ...) \
    case RuntimeSymbolId::name:         \
        return kRuntimeSymHeaders##name;
        TRUST_RUNTIME_SYMBOLS(RS_HEADERS_CASE)
#undef RS_HEADERS_CASE
    case RuntimeSymbolId::kCount:
        break;
    }
    return {};
}

/// Находит id рантайм-символа по C++-имени (точное совпадение). nullopt - не символ.
constexpr std::optional<RuntimeSymbolId> findRuntimeSymbolByCppName(std::string_view name) {
    for (size_t i = 0; i < static_cast<size_t>(RuntimeSymbolId::kCount); ++i) {
        const auto id = static_cast<RuntimeSymbolId>(i);
        if (runtimeSymbolName(id) == name) {
            return id;
        }
    }
    return std::nullopt;
}

/// Находит id по ЛЮБОМУ из двух имён (граница: callee в trust-коде или C++-текст).
constexpr std::optional<RuntimeSymbolId> findRuntimeSymbolByName(std::string_view name) {
    if (auto id = findRuntimeSymbolBySourceName(name)) {
        return id;
    }
    return findRuntimeSymbolByCppName(name);
}

// Компайлтайм-инварианты таблицы: каждый символ имеет непустые C++-имя и заголовки.
#define RS_ASSERT(name, sym, ...)                                  \
    static_assert(runtimeSymbolName(RuntimeSymbolId::name) != ""); \
    static_assert(!runtimeSymbolHeaders(RuntimeSymbolId::name).empty());
TRUST_RUNTIME_SYMBOLS(RS_ASSERT)
#undef RS_ASSERT

// Каждая языковая идентичность каталога обязана иметь целевую проекцию (C++-символ).
#define RS_COVERAGE_ASSERT(name, src, ...) static_assert(runtimeSymbolName(RuntimeSymbolId::name) != "");
TRUST_RUNTIME_SYMBOL_IDS(RS_COVERAGE_ASSERT)
#undef RS_COVERAGE_ASSERT

#undef TRUST_RUNTIME_SYMBOLS

// C++-символ, присутствие которого в сгенерированном коде требует линковки trust-runtime.
struct RuntimeSymbol {
    std::string symbol;                      ///< подстрока C++-кода, напр. "_abort_"
    std::vector<std::string> runtimeHeaders; ///< директивы препроцессора с ведущим '@'
};

/// Список рантайм-символов (единственный источник — X-macro таблица выше).
[[nodiscard]] const std::vector<RuntimeSymbol>& runtimeSymbols();

} // namespace trust
