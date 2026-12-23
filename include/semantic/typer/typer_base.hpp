#pragma once

// Общая база типизаторов выражений: доступ к AnalysisContext и сервисам драйвера
// NameResolutionPass (дружба объявлена только для базы; наследники используют
// protected-обёртки), плюс общие проверки присваивания, разделяемые семействами типизаторов.

#include "symbols/symbol_table.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace trust {

class AnalysisContext;
class NameResolutionPass;

/// Политика ширины при сведении множества скалярных типов к общему (единый владелец [fact.single-derivation] —
/// `resolveUnionType`): `kDeclared` сохраняет узкую разрядность (литерал массива `[1,2,3]` →
/// Int8), `kRuntime` берёт ширину хранилища (Dict: целые → Int64, float → Double).
enum class ScalarWidthPolicy : std::uint8_t {
    kDeclared,
    kRuntime,
};

/// Можно ли обернуть узел кастом `:T(expr)` в fix-it по его диапазону: диапазон обязан покрывать
/// всё выражение (у `CallExpr`/части узлов он может не включать скобки/хвост — fix-it был бы битым).
[[nodiscard]] inline bool fixitCanWrapExpression(const AstNodeBase* node) noexcept {
    if (node == nullptr) {
        return false;
    }
    const ParserToken::Kind k = node->kind();
    return k == ParserToken::Kind::Ident || node->is<Binary>() || is_literal_kind(k);
}

class TyperBase {
  protected:
    TyperBase(AnalysisContext& actx, NameResolutionPass& core);
    ~TyperBase() = default;

    void widenInferredTarget(const AstNodeBase* lhs, TypeId result);
    void checkAssignmentNarrowing(const AstNodeBase* valueNode, TypeId sourceType, TypeId targetType, std::string_view targetName);
    /// Неявная коэрция ОДНОСИМВОЛЬНОГО строкового литерала в элемент-`Char` СВОЕЙ семьи, когда цель —
    /// символьное значение той же группы. Единственный владелец правила: используется и обычным
    /// присваиванием (`x = " "`) через `checkAssignmentNarrowing`, и записью в элемент/поле
    /// (`s[i] = "-"`, `obj.c = "-"`). Возвращает true, если цель — символьное значение (литерал
    /// материализован либо выдана диагностика); false — форма не про строку→символ.
    bool coerceStringLiteralToChar(const AstNodeBase* valueNode, TypeId sourceType, TypeId targetType);
    /// Диагностика неявного понижения `shared` → `weak` с fix-it `&?<expr>` — единый владелец
    /// текста/подсказки; используется присваиванием/возвратом и маркерным объявлением `&? w := n`.
    void reportWeakFromShared(const AstNodeBase* valueNode, std::string_view sourceTypeName);
    /// Исходный текст узла для fix-it/сообщения диагностики: читается из буфера исходника по
    /// диапазону (`requiredText` применим только к узлам с интернированным текстом и падает на
    /// вычисляемых выражениях). `nullopt` — диапазон невалиден/вне источника.
    [[nodiscard]] std::optional<std::string> fixitTextOf(const AstNodeBase* node) const;
    /// Константную цель/ссылку нельзя превратить в неконстантную: `r : &Int32 := &^ v` (и присваивание
    /// `r = &^ v` при неконстантном `r`) — ошибка. Проверяются только ссылочные типы; предикат — `isConstView`.
    void checkConstViewAssignment(const AstNodeBase* valueNode, QualType sourceState, QualType targetState, std::string_view targetName);
    /// Диагностика statement-only узла в позиции значения (например `x := { ... }`): возвращает true,
    /// если узел запрещён и диагностика уже выдана (кодоген не должен получить такой узел).
    bool rejectStatementInValuePosition(const AstNodeBase* valueNode);

    /// Запомнить сайт ПРОСТОГО присваивания выводимой цели (узел `Binary` «=»). Нужен для
    /// отложенной материализации ([target.executability]): тип выводимой переменной расширяется МОНОТОННО по ходу
    /// типизации, поэтому ранее типизированные записи получают финальный тип лишь когда он
    /// окончательно известен. Ключ — узел объявления цели (`Symbol::decl`, VarDecl).
    void recordInferredWriteSite(const AstNodeBase* decl, Binary* assign);

    AnalysisContext& m_actx;
    NameResolutionPass& m_core;

  private:
    /// Сайты записи выводимых целей по узлу объявления — для перестампа финальным типом.
    std::unordered_map<const AstNodeBase*, std::vector<Binary*>> m_inferredWriteSites;
};

} // namespace trust
