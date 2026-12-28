#pragma once

// Проверка и материализация формат-вызовов ([call.single-entity-and-axes]): формат-строка — обычный
// аргумент 0 (`boundArguments`), способ форматирования — выбор callee (синтетический `std::format`
// либо runtime-символ `formatPrintf`/`formatDynamic`), а не отдельный вид callable. Выделено из
// `CallTyper` как отдельная зона ответственности (разрешение вызова ≠ проверка формата).

#include "analysis/builtin_catalog.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace trust {

class AnalysisContext;
class AstNodeBase;
class CallExpr;
struct Symbol;

namespace semantic {

/// Материализованный формат-аргумент: значение (развёрнутый CallArgument), тип и имя (пусто — позиционный).
/// Проекция единого сборщика `collectCallArgSites` ([fact.single-derivation]).
struct FormatArgInfo {
    const AstNodeBase* value = nullptr;
    TypeId type = INVALID_TYPE_ID;
    std::string name;
};

/// Проверка printf-строки и аргументов (литерал-вызов и функция с `@[format("printf",...)]`).
void checkPrintfFormatArgs(AnalysisContext& actx, const std::string& fmt, const AstNodeBase* fmtNode, const std::vector<FormatArgInfo>& args,
                           std::size_t firstArg);

/// Проверка format-строки (std::format) и аргументов; вычисляет позиционный пересчёт именованных плейсхолдеров.
void checkStdFormatArgs(AnalysisContext& actx, const std::string& fmt, const AstNodeBase* fmtNode, const std::vector<FormatArgInfo>& args, std::size_t firstArg,
                        bool allowNamed, std::string* rewritten);

/// Материализует формат-вызов как обычный вызов: формат-строка — аргумент 0, затем фактические аргументы.
void bindFormatArguments(CallExpr& call, const AstNodeBase* formatArg);

/// Сигнатура встроенной вызываемой операции по виду дескриптора (единый владелец, [call.single-entity-and-axes]):
/// сигнатуры print/format-семейства не строятся в точках вызова ad-hoc.
[[nodiscard]] TypeId builtinSignatureOf(AnalysisContext& actx, BuiltinSignatureKind kind, TypeId fmtType);

/// Единый писатель выбора рантайм-операции: `DeclId` и вид сигнатуры — из дескриптора каталога
/// ([call.single-entity-and-axes]: категория/сигнатура не задаются в точках вызова ad-hoc).
void applyRuntimeBuiltinSelection(AnalysisContext& actx, CallExpr& call, RuntimeSymbolId id, TypeId fmtType);

/// `@print` (runtime-символ): форматная строка std::format — только std::string/std::wstring; аргументы проверяются статически.
void checkPrintFormatFamily(AnalysisContext& actx, const CallExpr& call);

/// Проверка формат-вызова по `@[format("<archetype>", [strIdx], [firstToCheck])@]`: архетип printf/format,
/// индексы 1-based, дефолты 1/2. `sym` — уже разрешённый символ callee.
void checkFormatArgs(AnalysisContext& actx, const CallExpr& call, const Symbol* sym);

/// Строковый литерал-вызов (`"..."(args)`): способ printf/format — явный атрибут на литерале либо по содержимому.
/// Формат-строка материализуется аргументом 0 (`boundArguments`), callee — выбранная функция форматирования.
void checkFormatStringArgs(AnalysisContext& actx, CallExpr& call);

} // namespace semantic
} // namespace trust
