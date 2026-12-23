#pragma once

// Единая зона финализации объявления ИМЕНИ типа: привязка имени в скоупе (символ +
// Duplicate/AlreadyRegistered + onDeclare-hooks), завершение forward-объявления record,
// регистрация сигнатуры метода и резолв базового типа. Одна реализация правила на все
// конструкторы типов (alias/enum/variant/record/native class) — [fact.owner]/[fact.single-derivation]/[antipatterns.forbidden].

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
class AttrPool;
class NameResolutionPass;
class TypeSystem;

namespace semantic {

/// Имя типа в ГЛОБАЛЬНОЙ области (не квалифицированное и не внутри namespace/класса):
/// только там действуют запреты на совпадение с builtin/`Function` (в `ns::` допустим `ns::String`).
bool isGlobalTypeNameInScope(const AnalysisContext& actx, std::string_view name);

/// Единственная точка экспорт-проверки объявления: решение «объявление экспортируемое
/// (top-level модуля)» + обход графа типа (`checkExportedTypeVisibility`).
void checkDeclarationExportVisibility(AnalysisContext& actx, TypeId checked, MapperRange range, std::string_view entity);

/// Тип с именем уже объявленной namespace-области в той же лексической области — ошибка
/// (C++ и TrustLang: класс не может совпадать с namespace). Обратное направление (namespace
/// повторяет имя типа) — extension-namespace — разрешено и получает C++-манплинг `$`.
bool checkTypeNameConflictsWithNamespace(AnalysisContext& actx, std::string_view name, MapperRange range);

/// Материализовать роли сегментов scope-пути объявления типа (Namespace/TypeScope) из текущей
/// области анализа — факт для кодогена (extension-манглинг не применяется к class-scope).
void materializeTypeScopeRoles(AnalysisContext& actx, TypeId id);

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

/// ЕДИНЫЙ конструктор записи `CallableOverload` по объявлению-функции ([call.single-entity-and-axes]): все
/// decl-производные факты (параметры, const/virtual/final, доступ, binders, нативность, forward)
/// собираются здесь — символ и MethodTable пишут в реестр одну и ту же запись.
[[nodiscard]] CallableOverload callableRecordOfFuncDecl(const AttrPool& attrs, const FuncDecl& f, TypeId signature);

/// Регистрация OPERATOR-МЕТОДА владельца (record/native class) — ЕДИНАЯ точка: валидация формы
/// (`validateOperatorDecl`: символ/арность/member-форма/тип возврата) + запись в MethodTable под
/// системным именем. Оператор НЕ адресуем значением (в таблицу символов не попадает) — резолв идёт
/// по типу операнда. `false` — объявление пропущено (невалидная форма либо дубль сигнатуры).
bool registerMemberOperator(AnalysisContext& actx, TypeId owner, const MethodKey& key, FuncDecl& f, const TemplateBinders& binders, bool isVirtual);

/// Аналитические метки метода объявления (`@[dependent@]`/`@[releases@]`/`@[container@]`):
/// `@[container@]` — только шаблон типа; `@[releases@]` — метод любого типа (контейнера или класса),
/// безусловно сбрасывающий зависимое состояние получателя; `@[dependent@]`/`@[releases@]` пишутся в
/// `TypeAnnotationFacts` по `DeclId` объявления (оператор-метод тоже несёт реальный `DeclId`, [call.single-entity-and-axes],
/// но метка на операторе не имеет семантики — атрибуты диагностируются по `m_isOperator`).
void applyMethodAnalyticAttrs(AnalysisContext& actx, const FuncDecl& f, std::string_view displayName);

/// Материализует аннотации сигнатуры члена (параметры + возврат) ДО регистрации: неразрешённое имя
/// типа — обычная диагностика `type '{}' not found`, а не ICE в HIR-верификаторе. Единая точка для
/// статических/экземплярных членов record и нативного класса; собственные типовые параметры метода
/// активируются на время резолва (парный `SignatureTemplateScope` в `registerMethodSignature`).
void materializeMemberSignatureTypes(AnalysisContext& actx, FuncDecl& f);

/// Снять `:`-сигил и разрешить тип базового узла; `baseName` — имя без сигила.
/// `INVALID_TYPE_ID` — база не разрешилась (диагностика выдана).
TypeId resolveBaseTypeRef(AnalysisContext& actx, const AstNodeBase& typeNode, std::string& baseName);

/// Единая проверка атрибутов члена сумы (`:Enum`/`:Variant`): сам ElementMember — объявление (EnumMember),
/// его тип-аннотация — TypeUsage. Одна матрица применимости для обоих конструкторов (без дубля).
void checkSumMemberAttributes(AnalysisContext& actx, const AstNodePtr& member);

/// Единая регистрация классического метода `count() -> Int64` у сумы-типа (Enum/Variant).
void addSumTypeCountMethod(TypeSystem& reg, TypeId typeId);

/// Резолв явной аннотации типа члена сумы (`:Enum`/`:Variant`): канонический (desugared) TypeId либо
/// INVALID_TYPE_ID при неразрешённой аннотации (диагностика выдана). Единый путь: неизвестный тип
/// члена одинаково диагностируется для enum и variant (`containerKind` — «enum»/«variant»).
TypeId resolveSumMemberAnnotationType(AnalysisContext& actx, const AstNodeBase& annotation, std::string_view containerKind, std::string_view containerName);

/// Единый хвост регистрации именованного sum-типа: alias-ключи, биндинг имени в скоупе, метод `count()`.
/// `false` — имя не привязано (диагностику выдаёт `bindTypeName`). Экспорт-проверка вызывается
/// вызывающим отдельно (её subject у enum/variant различается).
bool finalizeSumTypeName(AnalysisContext& actx, NameResolutionPass& core, TypeId sumTypeId, const std::vector<StorageKey>& storageKeys, AstNodeBase& declNode,
                         MapperRange declRange, std::string_view name);

} // namespace semantic
} // namespace trust