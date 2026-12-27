#pragma once

// Host-подготовка запроса стадии ([pipeline.declarative]/[backend.no-reanalysis]/[artifacts.source-map]): данные, разрешённые семантикой/путями,
// заполняются prepare-хуком строки таблицы до исполнения тела стадии.
// Заголовок host-стороны (плагины его не включают); время жизни контекста — фаза `Backends`.

#include "pipeline/backend/backend.hpp"
#include "pipeline/modules/artifacts.hpp"

namespace trust {

class ModuleLoader;
class SemanticModel;

namespace backend {

/// Данные и хранилище, которые host заполняет по строке стадии (prepare) до вызова тела.
struct StagePrepareContext {
    const SemanticModel* semantics = nullptr;
    ModuleLoader* loader = nullptr;
    const PipelineOpts* opts = nullptr;
    const representation::RepresentationTable* representations = nullptr;
    ModuleIndex mainModuleIndex{};
    /// C++-стадия: публикация индекса главного `.cppt` (читает `generateModuleOutputs`).
    MapperFile* programCppIndex = nullptr;

    /// Хранилище подготовленных C++/Verify-данных (указатели из `BackendRequest` валидны на время фазы).
    PackageHeaders packageHeaders;
    PackageHeaderNameContext packageHeaderNames;
    PackageHeaderResolver packageHeaderOf;
    CppHeaderInput mainHeaderInput;
};

/// Prepare-хук стадии: заполняет слот запроса стадии host-данными (до исполнения тела).
using StagePrepare = void (*)(StagePrepareContext&, BackendRequest&);

} // namespace backend
} // namespace trust