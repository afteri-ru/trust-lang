#pragma once

// Зона типизации ЗНАЧЕНИЙ `:Variant` (конструирование значения-варианта) — симметрично
// semantic/decl/variant_decl_analyzer (объявление). ЕДИНСТВЕННЫЙ путь создания значения ([fact.owner]):
// неявного биндинга нет; значение получается явным вызовом альтернативы.

#include "ast/ast_nodes.hpp"
#include "types/type_id.hpp"

namespace trust {

class AnalysisContext;
class NameResolutionPass;

/// `Shape.Member(args)` / `Shape.Member` (член-АЛЬТЕРНАТИВА): результат — тип варианта; аргументы
/// образуют payload-кортеж объявленного типа члена (Tuple → поэлементно, скаляр → один, bare → пусто).
/// true — узел обработан (успех либо диагностика выдана).
bool resolveVariantConstruction(AnalysisContext& actx, NameResolutionPass& core, Binary& n);

} // namespace trust