#pragma once

// Стадия `Optimize` — точка входа проходов стадии. Владелец факта представления — компонент
// `optimize` (аксессор `representationOf`). Фаза `Optimize` конвейера только ВЫЗЫВАЕТ стадию
// ([pipeline.declarative]): логика анализа живёт в `optimize/analysis/`.
// `semantics` — владелец канонической сигнатуры (`functionSignatureOf`); `types` — владелец реестра
// (единственная точка интернирования замкнутого набора, T2).

#include "location/decl_id.hpp"
#include "representation/table.hpp"
#include "types/union_closure.hpp"

#include <set>

namespace trust {

class AttrPool;
class DiagnosticEngine;
class HirModule;
class Options;
class SemanticModel;

namespace flow {
class HotnessModel;
} // namespace flow

} // namespace trust

namespace trust::optimize {

/// Входы стадии — один агрегат (порт): будущие входы (интерфейс, политика, target) добавляются
/// полем, а не новой сигнатурой каждого потребителя.
struct OptimizeInputs {
    const HirModule& hir;
    const SemanticModel& semantics;
    /// Узкий мутабельный порт канонизатора набора: единственная точка интернирования замкнутого набора
    /// (T2). Должен быть ТЕМ ЖЕ реестром, что у модели (`EXPECT` в точке входа).
    UnionClosurePort closures;
    const AttrPool& attrs;
    const flow::HotnessModel& hotness;
    DiagnosticEngine& diag;
    const Options& options;
    /// Объявления, публикуемые заголовком модуля (владелец — `module_loader`); `nullptr` — нет фактов.
    /// Текущий программный юнит публикаций не имеет (header для него не эмитится): это именованная
    /// точка расширения для будущей header-only-сборки главного модуля.
    const std::set<DeclId>* publishedDecls = nullptr;
};

/// Построить факт представления значений для HIR: обход узлов HIR, запись представления на каждый
/// слот значения. Порядок обхода детерминирован (порядок узлов HIR — [determinism.reproducibility]); один слот — ровно одна
/// запись ([fact.owner]). Сентинел `INVALID_TYPE_ID` в факт не пишется: отсутствие представления — отсутствие
/// записи.
[[nodiscard]] representation::RepresentationTable buildRepresentations(const OptimizeInputs& inputs);

} // namespace trust::optimize
