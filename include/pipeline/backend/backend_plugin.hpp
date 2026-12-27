#pragma once

// Host-side registry of runtime-loaded backend plugins (dlopen). See backend_abi.hpp.
//
// Ordering invariant: loadBackendPlugins() MUST run before the first Context is constructed:
// Context::Context() freezes the diagnostics registry, while plugin TUs register diagnostics
// at static-init (dlopen time).

#include "pipeline/backend/backend_abi.hpp"
#include "pipeline/backend_loader.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace trust::backend {

/// Реестр загруженных ABI-дескрипторов (процесс-дефолтный или инъектируемый хостом).
/// Наполняется загрузчиком; после загрузки — read-only ([pipeline.process-owner]).
class BackendRegistry {
  public:
    [[nodiscard]] const BackendAbi* abi(BackendId id) const noexcept;
    [[nodiscard]] bool available(BackendId id) const noexcept;
    /// Причина отказа загрузки (файл найден, но не загружен/отвергнут валидацией); пусто,
    /// если плагин загружен или файл не найден.
    [[nodiscard]] const std::string& failureReason(BackendId id) const noexcept;
    /// Единый fail-closed отчёт «бэкенд недоступен» ([diag.fail-closed]): печатает `error:` с причиной отказа
    /// загрузки либо текстом «файл не загружен».
    void reportUnavailable(BackendId id) const;

    /// Единый вход получения таблицы операций плагина: nullptr (после печати диагностики) —
    /// плагин недоступен. Несовпадение вида capability с видом плагина — ошибка программиста (EXPECT).
    template <typename Ops>
    [[nodiscard]] const Ops* tryOps(BackendId id) const {
        const BackendAbi* desc = abi(id);
        if (desc == nullptr) {
            reportUnavailable(id);
            return nullptr;
        }
        const Ops* table = backendOps<Ops>(desc);
        EXPECT(table != nullptr && "backend plugin capability table must match the requested capability");
        return table;
    }

  private:
    friend void loadBackendPlugins(BackendRegistry& registry, std::span<const std::filesystem::path> searchDirs);
    struct Slot {
        const BackendAbi* abi = nullptr;
        std::string failure;
    };
    std::array<Slot, kBackendCount> m_slots{};
};

/// Процесс-дефолтный реестр (bootstrap-точка входа хостов и CLI-валидация).
[[nodiscard]] BackendRegistry& backendRegistry() noexcept;

/// Загрузка плагинов в КОНКРЕТНЫЙ реестр из заданного списка каталогов (тесты/встраивание;
/// тот же загрузчик и правила валидации, что у `loadBackendPlugins()`).
void loadBackendPlugins(BackendRegistry& registry, std::span<const std::filesystem::path> searchDirs);

/// Полная проверка дескриптора ABI (чистая, без `dlopen`/ФС): major/size/revision/fingerprint, `id`,
/// соответствие `roleOps` виду операций `backendOpsKind(requested)`, наличие `runStage` iff плагин
/// владеет инструментальными стадиями (данные `BACKEND_STAGE_LIST`).
[[nodiscard]] bool validateBackendDescriptor(BackendId requested, const BackendAbi& abi, std::string* reason) noexcept;

/// Политика поиска плагинов: `$TRUST_BACKEND_PATH` → `<exeDir>/backends` (build tree) → `<exeDir>/`.
[[nodiscard]] std::vector<std::filesystem::path> backendSearchDirs(const std::filesystem::path& exeDir);

} // namespace trust::backend
