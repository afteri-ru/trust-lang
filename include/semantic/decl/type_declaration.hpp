#pragma once

// Единая зона финализации объявления ИМЕНИ типа: привязка имени в скоупе (символ +
// Duplicate/AlreadyRegistered + onDeclare-hooks), завершение forward-объявления record,
// регистрация сигнатуры метода и резолв базового типа. Одна реализация правила на все
// конструкторы типов (alias/enum/variant/record/native class) — R1/R2/R53.

#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "symbols/symbol_table.hpp"
#include "types/call.hpp"
#include "types/names.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace trust {

class AnalysisContext;
class NameResolutionPass;

namespace semantic {

/// Единственная точка экспорт-проверки объявления: решение «объявление экспортируемое
/// (top-level модуля)» + обход графа типа (`checkExportedTypeVisibility`).
void checkDeclarationExportVisibility(AnalysisContext& actx, TypeId checked, MapperRange range, std::string_view entity);

/// Привязка имени НОВОГО типа в текущем скоупе. `false` — имя не привязано (диагностика
/// выдана либо повторная регистрация того же объявления); хуки — только на `Inserted`.
bool bindTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range);

/// Завершение forward-объявления record определением с тем же TypeId: существующее имя того же
/// типа завершается (`completeTypeDeclaration`), чужое объявление с тем же spelling не является
/// дублем (голое имя станет неоднозначным на сайте использования), другой TypeId — ошибка.
bool completeForwardTypeName(AnalysisContext& actx, NameResolutionPass& core, std::string_view name, TypeId id, AstNodeBase* decl, MapperRange range,
                             StorageKey storageKey);

/// Регистрация сигнатуры метода/оператора владельца: дубль по параметрам — диагностика, иначе
/// `addMethod`. `what` — вид члена в тексте диагностики, `displayName` — имя в тексте.
/// `nullopt` — объявление пропущено (сигнатура не построилась либо дубль).
std::optional<TypeId> registerMethodSignature(AnalysisContext& actx, TypeId owner, const MethodKey& key, FuncDecl& f, const TemplateBinders& binders,
                                              std::string_view what, std::string_view displayName, bool isVirtual);

/// Снять `:`-сигил и разрешить тип базового узла; `baseName` — имя без сигила.
/// `INVALID_TYPE_ID` — база не разрешилась (диагностика выдана).
TypeId resolveBaseTypeRef(AnalysisContext& actx, const AstNodeBase& typeNode, std::string& baseName);

} // namespace semantic
} // namespace trust