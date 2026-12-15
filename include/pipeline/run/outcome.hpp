// Исход шага конвейера (фронтенд-фаза и backend-стадия) — общий контракт оркестрации.
//   NoWork — шаг не выполняется в этом прогоне (конвейер продолжается);
//   Done   — работа выполнена;
//   Error  — ошибка уже диагностирована; конвейер останавливается.
#pragma once

namespace trust {

enum class StageOutcome {
    Done,
    NoWork,
    Error,
};

} // namespace trust
