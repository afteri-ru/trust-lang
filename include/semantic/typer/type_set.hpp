#pragma once
// Наборы допустимых типов (`:A + :B`, ветки с исключениями `-`): ПРОВЕРКА КОМБИНАЦИЙ.
// Выполняется ТОЛЬКО анализатором (нужны TypeId + иерархия типов).
// Представление узла: `Sequence` (kind=TypeSet); члены - в `m_body` (TypeSetMember):
// знак ('+'/'-') в `text()`, тип в `m_type`.
// Правила комбинаций (см. validateTypeSet):
//   * ветка начинается первым типом или типом после '+';
//   * '-' относится к последней ветке и допустим ТОЛЬКО для типа СТРОГО уже её головного типа
//     (чужой/более широкий/равный тип — ошибка);
//   * набор — коммутативное объединение: порядок веток в identity НЕ входит (`:A + :B` == `:B + :A`);
//     головные типы веток обязаны быть из РАЗНЫХ цепочек (несравнимы) — иначе выбор цепочки для
//     конкретного типа неоднозначен (ошибка); выбор при вызове — подтип головного типа, не исключённый;
//   * ошибки: ведущий '-'; дубль головного типа ветки; пересечение головных типов.
// Составной тип-член (шаблон/кортеж/ссылка/…) допустим: резолвится в identity единым
// `resolveTypeRef`; «составное внутри составного» больше не отвергается.

#include "types/type_data.hpp"
#include "types/type_read.hpp"
#include "types/type_id.hpp"

#include <optional>
#include <vector>

namespace trust {

class Sequence;
class DictLiteralNode;
class DiagnosticEngine;
class AstNodeBase;
class TypeResolution;
class TypeSystem;

namespace semantic {

/// Ветка набора: начальный тип + исключаемые (через '-') подтипы + КОНЪЮНКТЫ группы `op (X, Y, …)`.
struct TypeSetBranch {
    TypeId root{INVALID_TYPE_ID};
    std::vector<TypeId> excluded;
    BoundRelation relation{BoundRelation::kNominal};
    std::vector<TypeId> conjuncts; // группа-конъюнкция: кандидат обязан предоставить root И все conjuncts
};

/// Разобранный набор типов.
struct TypeSetModel {
    std::vector<TypeSetBranch> branches;
};

/// Член узла-набора после разбора: знак, узлы члена/типа и канонический TypeId.
/// ЕДИНЫЙ разбор узла набора ([fact.owner]): используется и проверкой комбинаций, и построением набора-границы
/// (`T:(:A + :B)`) — второй проход по членам запрещён.
struct TypeSetMemberSpec {
    bool isMinus{false};
    /// Отношение головного члена: `:`/`<~` — номинальное (подтип), `~~` — структурное.
    /// Для исключений (`-`) значение не используется (исключение всегда сужает по подтипу).
    BoundRelation relation{BoundRelation::kNominal};
    const AstNodeBase* member{nullptr}; // TypeSetMember-член (диапазон диагностик по знаку)
    AstNodeBase* typeNode{nullptr};     // узел типа члена (nullptr — аннотации нет); `DictLiteralNode` — образец
    TypeId type{INVALID_TYPE_ID};       // канонический identity-тип; INVALID — не разрешился
};

/// Разобрать члены узла-набора и разрешить их типы (БЕЗ проверки комбинаций и диагностик).
[[nodiscard]] std::vector<TypeSetMemberSpec> parseTypeSetMembers(const Sequence& node, const TypeResolution& types);

/// Является ли `sub` подтипом `root`: равенство ИЛИ Record-класс (root ∈ baseClasses*(sub))
/// ИЛИ одна Group (напр. `:Integer` и `:Int8` - обе `kIntegers`). Делегирует единому
/// `isSubtypeOf` (`types/type_subtype.hpp`); отдельная функция — под unit-тест.
[[nodiscard]] bool isTypeSetSubtype(const TypeReadModel& reg, TypeId sub, TypeId root);

/// Проверить комбинацию набора. Возврат: модель при успехе; `nullopt` - ошибки выданы в диагностику.
/// `allowStructural` — набор используется как ГРАНИЦА (структурные ветки `~~V` допустимы);
/// в наборе-ТИПЕ (`Name ::= …`) структурная ветка запрещена (набор-тип остаётся множеством типов).
/// Единый вход: вызывается и именованным объявлением набора, и inline-аннотацией (`internTypeSet`).
[[nodiscard]] std::optional<TypeSetModel> validateTypeSet(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag, const Sequence& node,
                                                          bool allowStructural);

/// Интернировать набор-тип из узла-набора (`:(:A + :B)` или RHS `Name ::= :A + :B`): валидация +
/// канонизация + регистрация в `types` (`getOrCreateTypeSetType`). `name` — имя объявления (для
/// именованного набора) либо пусто (inline). ЕДИНЫЙ вход построения набора (набор-граница и
/// набор-значение). `nullopt` — ошибки выданы/имя занято.
[[nodiscard]] std::optional<TypeId> internTypeSet(const TypeResolution& types, TypeSystem& reg, DiagnosticEngine& diag, std::string_view name,
                                                  const Sequence& node, bool allowStructural);

/// ТРЕБОВАНИЯ литерального ОБРАЗЦА (`~~ ( … , )` / `~~~ ( … , )`), элементы:
///   `name` / `name=…` — поле (только наличие; значение после `=` по документации не проверяется);
///   `name: Type`      — поле + точный тип.
/// Метод-элемент (`name(params): Ret`) не поддержан: методы выражаются образцом-классом — явная диагностика.
/// `diag == nullptr` — режим МАТЕРИАЛИЗАЦИИ (валидатором ошибки уже выданы): без диагностик.
/// `nullopt` — образец невалиден.
[[nodiscard]] std::optional<std::vector<MemberRequirementTag>> requirementMembersOfPattern(const TypeResolution& types, DiagnosticEngine* diag,
                                                                                           const DictLiteralNode& pattern);

/// ТРЕБОВАНИЕ (`RequirementTypeData`) из литерального образца-границы: ТОЛЬКО поля. Решённый TypeId
/// кладётся на узел (`pattern.requirementType`) — кодоген читает его для C++-constraint. `nullopt` —
/// образец невалиден/пуст (при `diag != nullptr` диагностика выдана).
[[nodiscard]] std::optional<TypeId> requirementTypeOfPattern(const TypeResolution& types, DiagnosticEngine* diag, DictLiteralNode& pattern);

} // namespace semantic
} // namespace trust
