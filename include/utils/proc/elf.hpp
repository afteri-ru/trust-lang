#pragma once

#include <optional>
#include <string>
#include <vector>

namespace trust::utils {

/// Читает содержимое ELF-секции по имени.
/// Возвращает std::nullopt если ELF невалиден, секция не найдена или ошибка ввода-вывода.
[[nodiscard]] std::optional<std::vector<unsigned char>> readElfSection(const std::string& elfPath, const std::string& sectionName);

/// Читает содержимое ELF-секции из библиотеки: одиночный ELF (`.so`) либо ar-архив (`.a`),
/// где секция ищется в каждом ELF-члене (первое совпадение). nullopt — не найдено.
/// Потребитель — извлечение рантайм-заголовков, вкомпилированных секциями в trust-runtime.
[[nodiscard]] std::optional<std::vector<unsigned char>> readSectionFromLibrary(const std::string& libraryPath, const std::string& sectionName);

} // namespace trust::utils