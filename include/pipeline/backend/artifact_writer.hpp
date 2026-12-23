// Host-сервис записи текстовых артефактов ([artifacts.source-map]): единая точка записи и единый формат сообщений.
// Пишет стадия-владелец через этот сервис; запись в обход target-пути запрещена.
#pragma once

#include <filesystem>
#include <string_view>

namespace trust {

/// Записать текстовый артефакт по `path`; `label` — имя вида артефакта для сообщения
/// (`SMT-LIB 2 file`, `proof certificate`, ...). Печатает `info: wrote <label>: <path>`.
/// false — ошибка записи (диагностика уже выведена в stderr).
[[nodiscard]] bool writeTextArtifact(const std::filesystem::path& path, std::string_view text, std::string_view label);

} // namespace trust
