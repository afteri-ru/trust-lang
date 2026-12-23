#pragma once

// Зона «каноническая сигнатура объявления»: единственный источник типов позиций — факт семантики
// (`SemanticModel::functionSignatureOf` → `TypeResolution::buildFuncType`). Оптимизация НЕ выводит
// типы параметров из аннотаций повторно ([fact.owner]/[fact.single-derivation]): интернированный `FunctionTypeData` даёт и
// identity перегрузки (равенство TypeId), и канонические типы позиций.

#include "types/type_data.hpp"
#include "types/type_id.hpp"

namespace trust {

class FuncDecl;
class SemanticModel;

} // namespace trust

namespace trust::optimize {

/// Каноническая сигнатура объявления — данные владельца (`types`); nullptr — нерезолвлена.
/// ⚠ Время жизни: указатель принадлежит дескрипторам реестра владельца (`types`), которые хранятся
/// в стабильном контейнере (адреса не меняются при интернировании). Действителен в пределах прогона.
[[nodiscard]] const FunctionTypeData* declaredSignatureOf(const SemanticModel& model, const FuncDecl& fn);

/// Позиция не имеет языкового типа (в канонической сигнатуре `INVALID_TYPE_ID` — нетипизированный
/// параметр, `types/func/MEMORY.md`) — кандидат де-эрэйза.
[[nodiscard]] bool isUntypedPosition(TypeId paramType) noexcept;

} // namespace trust::optimize