// Стаб-стадия бэкенда ([target.facts-owner]): доказательство, что бэкенд подключается СТРОКОЙ таблицы
// `BACKEND_STAGE_LIST` и потребляет контракт `BackendRequest` (HIR/MIR) ДАННЫМИ, без зависимости от
// `transpiler`/`stdlib` и без правок языковой модели. Ничего не эмитит (NoWork эквивалент): стадия
// читает только HIR-контракт. TU намеренно не включает заголовков `transpiler`/`stdlib`.
#include "pipeline/backend/stages.hpp"

#include "utils/error.hpp"

namespace trust {
namespace backend {

StageOutcome runNoopStage(StageId kind, BackendServices&, const BackendAbi* /*plugin*/, const BackendRequest& req, StageOutputs&) {
    EXPECT(kind == StageId::Noop && "noop stage body invoked for a non-noop stage");
    // Предпосылки (HIR, слот запроса) обеспечены таблицей; контракт стадии — типизированный.
    (void)req.requireSlot<&BackendRequest::noop>("noop stage requested without NoopTarget");
    (void)req.ctx.requireHir();
    return StageOutcome::Done;
}

} // namespace backend
} // namespace trust