// stdlib/async/cancellation.hpp - cooperative cancellation for the Trust async layer.
// `CancelState` — единственный источник отмены дерева задач (std::stop_source), токен наследуется
// дочерними задачами при co_await. `OperationCancelled` — явная ошибка в точке ожидания.

#pragma once

#include <memory>
#include <stdexcept>
#include <stop_token>

namespace trust {

class OperationCancelled : public std::runtime_error {
  public:
    OperationCancelled()
    : std::runtime_error("trust::OperationCancelled") {}
};

class CancelState {
  public:
    [[nodiscard]] std::stop_token token() const noexcept { return m_source.get_token(); }

    void requestStop() noexcept { m_source.request_stop(); }

    [[nodiscard]] bool stopRequested() const noexcept { return m_source.stop_requested(); }

  private:
    std::stop_source m_source;
};

using CancelStatePtr = std::shared_ptr<CancelState>;

[[nodiscard]] inline bool cancellationRequested(const CancelStatePtr& state) noexcept {
    return state != nullptr && state->stopRequested();
}

/// Единственная точка проверки отмены: она всегда видна ожидающему как OperationCancelled.
inline void throwIfCancelled(const CancelStatePtr& state) {
    if (cancellationRequested(state)) {
        throw OperationCancelled();
    }
}

} // namespace trust