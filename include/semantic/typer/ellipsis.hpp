#pragma once

// ЕДИНЫЙ примитив семейства «замыкающего» многоточия в СПИСКАХ (аргументы вызова И элементы массива):
//   `... expr ...` (Fill)   - заполнить оставшиеся позиции перевычисляемым операндом;
//   `...`          (Repeat) - циклически повторить явный префикс до capacity;
//   `... src`      (Spread) - раскрыть конечный источник (рантайм-раскрытие).
// Fill/Repeat - capacity-driven («число позиций» известно из типа-цели/сигнатуры): семантика
// МАТЕРИАЛИЗУЕТ список (разворачивает в конкретные элементы), поэтому кодогенерация о многоточии не
// знает вообще (в AST у неё уже готовый список). Spread не материализуется (источник может быть
// неизвестного размера) - в неподдержанных позициях выдаётся диагностика (см. reportUnresolvedEllipsis).

#include "types/type_read.hpp"
#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace trust {

class AnalysisContext;
class TypeSystem;

/// Форма «замыкающего» многоточия.
enum class EllipsisForm {
    None,   ///< многоточия нет
    Fill,   ///< `... expr ...`
    Repeat, ///< `...`
    Spread, ///< `... src`
};

/// Разбор списка: единственное многоточие (форма + операнд) и число явных элементов.
struct EllipsisInfo {
    EllipsisForm form = EllipsisForm::None;
    bool isLast = false;      ///< многоточие стоит последним элементом
    size_t count = 0;         ///< число элементов-многоточий
    size_t explicitCount = 0; ///< явных (не-многоточие) элементов
    AstNodePtr operand;       ///< Fill: `expr`; Spread: источник
};

/// Разбор аргументов вызова (`CallExpr::m_args`).
EllipsisInfo scanCallEllipsis(const CallExpr& call);
/// Разбор синтаксического списка аргументов (получатель+аргументы, без привязки к CallExpr).
EllipsisInfo scanCallEllipsis(const std::vector<AstNodePtr>& args);
/// Разбор элементов литерала/конструкции массива (`DictLiteralNode::m_body`).
EllipsisInfo scanArrayEllipsis(const DictLiteralNode& node);

/// Структурные правила (единственное многоточие; стоит последним). `what` - «аргументе вызова»/
/// «элементе массива» для текста диагностики. false - диагностика выдана.
bool validateEllipsis(const EllipsisInfo& info, const AstNodeBase& node, AnalysisContext& actx, std::string_view what);

/// ЕДИНЫЙ разворот для ВЫЗОВА (функции и метода): при известной сигнатуре превращает
/// `... expr ...`/`...` в конкретный список аргументов. varidiac - число позиций неизвестно (ошибка).
bool expandCallEllipsis(CallExpr& call, AnalysisContext& actx, const EllipsisInfo& info, const std::vector<TypeId>& paramTypes, bool variadic);
/// Разворот списка аргументов-значений (получатель+аргументы вне CallExpr) по сигнатуре.
bool expandCallEllipsisList(std::vector<AstNodePtr>& els, AnalysisContext& actx, const EllipsisInfo& info, const std::vector<TypeId>& paramTypes, bool variadic,
                            const AstNodeBase& rangeNode);

/// ЕДИНЫЙ разворот для ЭЛЕМЕНТОВ МАССИВА: при известной capacity превращает `... expr ...`/`...`
/// в конкретный список элементов (ElementMember).
bool expandArrayEllipsis(DictLiteralNode& node, AnalysisContext& actx, const EllipsisInfo& info, size_t capacity, TypeId elementType);

/// Совместим ли тип операнда с типом целевой позиции: равенство канонических типов, числовое
/// расширение/равенство в одной группе (Int/Unsigned) либо цель - универсальный Any.
/// Неизвестный тип (INVALID) - совместим (проверит кодогенерация).
bool fillingTypeCompatible(const TypeReadModel& reg, TypeId operand, TypeId target);

/// Пост-проход семантики: нераскрытые многоточия в СПИСКОВЫХ позициях (аргументы вызова/элементы
/// коллекций) - явная диагностика. Покрывает позиции, где разворот невозможен: `... src`
/// (раскрытие источника), `...`/`... expr ...` без известного числа позиций, tuple/словарь.
void reportUnresolvedEllipsis(AnalysisContext& actx, const std::vector<AstNodePtr>& roots);

/// Удалить элементы-многоточия из списка ПОСЛЕ выданной диагностики (единый «diagnose-then-discard»,
/// как ErrorExpr): нераскрытое многоточие нейтрализуется, чтобы пост-проход не выдавал каскадную
/// диагностику по тому же узлу. `arrayElements` - список элементов массива (значение в
/// `ElementMember::m_value`), иначе - список аргументов вызова.
void discardEllipsisElements(std::vector<AstNodePtr>& elements, bool arrayElements);

/// Причина отказа формы вызова при наличии многоточия (единая политика форм, [fact.single-derivation]): именованные/
/// default-аргументы, шаблонная форма, набор перегрузок или форма без разворота.
enum class CallEllipsisRejection {
    kNone,               ///< многоточия нет либо форма допускает его разворот
    kNamedOrDefaults,    ///< именованные/default-аргументы несовместимы с многоточием
    kGeneric,            ///< шаблонная (generic) форма — разворот невозможен
    kMultipleSignatures, ///< набор перегрузок — единственную сигнатуру не выбрать
    kUnsupportedForm,    ///< форма не поддерживает многоточие в аргументах
};

/// ЕДИНАЯ классификация допустимости многоточия для формы вызова ([fact.single-derivation]). Порядок причин:
/// неподдерживаемая форма → named/default → generic → множество сигнатур.
[[nodiscard]] inline CallEllipsisRejection classifyCallEllipsis(const EllipsisInfo& info, bool formSupports, bool namedOrDefaults, bool generic,
                                                                std::size_t signatureCount) {
    if (info.form == EllipsisForm::None) {
        return CallEllipsisRejection::kNone;
    }
    if (!formSupports) {
        return CallEllipsisRejection::kUnsupportedForm;
    }
    if (namedOrDefaults) {
        return CallEllipsisRejection::kNamedOrDefaults;
    }
    if (generic) {
        return CallEllipsisRejection::kGeneric;
    }
    if (signatureCount != 1) {
        return CallEllipsisRejection::kMultipleSignatures;
    }
    return CallEllipsisRejection::kNone;
}

/// Типизированная форма вызова для единой политики многоточия (тексты диагностик — в одном маппинге).
enum class CallEllipsisForm : std::uint8_t {
    kFunction,       ///< свободная/статическая функция (`name`)
    kMethod,         ///< метод/type-scope расширение (`name`, `owner` — тип-владелец)
    kOperatorMember, ///< `()`-оператор значения (`name` — тип-владелец)
    kUnsupported,    ///< форма без разворота (`name` — метка формы)
};

/// ЕДИНАЯ политика многоточия вызова ([fact.single-derivation]): классификация `classifyCallEllipsis` +
/// форменная диагностика отказа одним маппингом + очистка элементов (`discardCallEllipsisElements`).
/// true — многоточие допустимо (kNone); false — диагностика выдана.
[[nodiscard]] bool acceptCallEllipsis(AnalysisContext& actx, CallExpr& call, const EllipsisInfo& info, CallEllipsisForm form, bool namedOrDefaults,
                                      bool generic, std::size_t signatureCount, std::string_view name, std::string_view owner = {});

/// Тот же маппинг для формы без `CallExpr` (операторы `[]`/`[]=`): диапазон диагностики + список
/// аргументов; элементы-многоточия вычищаются из `args` (единая диагностика форм).
[[nodiscard]] bool acceptCallEllipsis(AnalysisContext& actx, MapperRange range, std::vector<AstNodePtr>& args, const EllipsisInfo& info, CallEllipsisForm form,
                                      bool namedOrDefaults, bool generic, std::size_t signatureCount, std::string_view name, std::string_view owner = {});

/// Единая очистка аргументов вызова от многоточия ([fact.single-derivation]): `call.m_args` (q отсутствует — no-op).
void discardCallEllipsisElements(CallExpr& call);
/// То же для формы с отдельным списком аргументов (например, `receiver + args`): чистит `args`
/// и синтаксический `call.m_args`, если это другой контейнер.
void discardCallEllipsisElements(std::vector<AstNodePtr>& args, CallExpr& call);

} // namespace trust
