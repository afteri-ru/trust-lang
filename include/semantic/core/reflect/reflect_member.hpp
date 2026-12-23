#pragma once

// Зона ЧЛЕНА: навигация «тип → record-узел», владелец атрибутов объявления, доступ к составу
// record (поля/базы) и классификация аргументов рефлекторов по АСТ-форме.
//
// Атрибуты ПОЛЯ record адресуются ЕДИНЫМ путём `TypeStore::findFieldAccess` (обходит базы) +
// `Context::declNodes()` по `DeclId` поля — второго поиска поля по AST нет ([fact.owner]/[fact.single-derivation]/[fact.no-ordinal-coupling]).

#include "ast/ast_nodes.hpp"
#include "attrs/attr_pool.hpp"
#include "location/decl_id.hpp"
#include "types/reflect.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace trust {

class AnalysisContext;

namespace reflect_internal {

/// Record-узел объявления типа: StructDecl/ClassDecl — сам узел; TypeDecl (`::=`) — его правая часть.
/// nullptr — не record-объявление. ЕДИНЫЙ навигатор «тип → record-узел».
[[nodiscard]] const AstNodeBase* recordNodeOf(const AstNodeBase& node) noexcept;

/// Члены тела record-объявления (StructDecl/ClassDecl) в порядке объявления; nullptr — тела нет
/// (forward). ЕДИНЫЙ view состава объявления (аналог Clang `CXXRecordDecl::decls()`): статические
/// данные-члены читаются отсюда, признак «статический» — ЕДИНЫЙ `utils::isStaticName` ([fact.owner]).
[[nodiscard]] const std::vector<AstNodePtr>* recordBodyOf(const AstNodeBase& recordNode) noexcept;

/// Узел-владелец АТРИБУТОВ объявления. Для record/class-типа атрибуты владеет дочерний
/// RecordDecl/ClassDecl (обёртка TypeDecl их не несёт) — читаем владельца, а не обёртку.
[[nodiscard]] const AstNodeAttr* attributeOwnerOf(const AstNodeBase& node);

/// Набор (имя атрибута, аргументы) как множество (сортирован) — для сравнения атрибутов перегрузок.
[[nodiscard]] std::vector<std::pair<std::string, std::vector<std::string>>> attributeKeys(const AttrPool& pool, const AstNodeAttr& attrsNode);

/// Типовой аргумент (`:T`) — узел `TypeName`.
[[nodiscard]] bool isTypeArgument(const AstNodePtr& arg) noexcept;

/// Типовой аргумент (`:T`) резолвится штатным путём типов (не как значение/конструктор).
[[nodiscard]] std::optional<TypeId> resolveTypeArgument(AnalysisContext& actx, const AstNodePtr& arg);

/// Тип — record (struct/class) либо ошибка контракта (узел заменяется ErrorExpr).
[[nodiscard]] bool requireRecord(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type, const TypeReadModel& read);

/// Собственные поля record-типа; nullptr — форма не материализована (forward declaration) — ошибка.
[[nodiscard]] const std::vector<TupleElementData>* requireRecordFields(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type,
                                                                       const TypeReadModel& read);

/// Поля типа, затем прямые базы, затем их базы (DFS); дубликаты имён — первое вхождение.
/// `visited` защищает от зависания на цикле наследования (цикл отвергается семантикой).
void addFieldsOf(const TypeReadModel& read, TypeId type, std::vector<std::tuple<std::string, TypeId, std::string>>& entries,
                 std::vector<std::string>& seenNames, std::vector<TypeId>& visited);

} // namespace reflect_internal
} // namespace trust
