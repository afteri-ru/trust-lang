#pragma once

#include "utils/error.hpp"
// Umbrella: детали сгруппированы в internal-подкаталогах (io/ — ввод-вывод/транспорт/uri/zstd,
// proc/ — ELF/backtrace/кеш/время, trace/ — отладочная трассировка, strings/ — строковые утилиты).
// Другие компоненты включают ТОЛЬКО этот заголовок (и, при необходимости, отдельные публичные
// заголовки корня: error/hash/string_interner/import_masks/partial_switch/string_view_hash/strings).
#include "utils/io/file_io.hpp"
#include "utils/io/io.hpp"
#include "utils/io/socket_io.hpp"
#include "utils/io/transport.hpp"
#include "utils/io/uri.hpp"
#include "utils/io/zstd_compress.hpp"
#include "utils/proc/backtrace.hpp"
#include "utils/proc/cache.hpp"
#include "utils/proc/elf.hpp"
#include "utils/proc/time.hpp"
#include "utils/trace/trace.hpp"
#include "utils/trace/trace_options.hpp"

#include <filesystem>
#include <string_view>
#include <system_error>
#include <cstdlib>

namespace trust::utils {

// Алгоритм:
//   baseDir пуст          → temp_directory_path() / ".trust"
//   baseDir абсолютный    → fs::absolute(baseDir).lexically_normal() / ".trust"
//   baseDir относительный → то же самое (absolute раскрывает в абсолютный)
//   create == true        → создаёт каталог (create_directories) + проверка
// Возвращает: нормализованный путь к каталогу ".trust"
// Бросает:   std::filesystem::filesystem_error если create == true и создать не удалось

inline std::filesystem::path resolveTempDir(std::string_view baseDir = {}, bool create = false) {
    namespace fs = std::filesystem;

    fs::path result;
    if (baseDir.empty()) {
        result = fs::temp_directory_path() / ".trust";
    } else {
        result = fs::absolute(fs::path(baseDir)).lexically_normal() / ".trust";
    }

    if (create) {
        std::error_code ec;
        fs::create_directories(result, ec);
        if (ec || !fs::is_directory(result)) {
            throw fs::filesystem_error("failed to create temp directory", result, ec ? ec : std::make_error_code(std::errc::io_error));
        }
    }

    return result;
}

// Записываемый базовый кэш-каталог (I-01/P-09 из trustlang-feedback): каталог сборки
// по умолчанию — `<src>/.trust`; если дерево исходников только для чтения, писать рядом
// нельзя и `resolveTempDir(create=true)` бросает `filesystem_error`. Этот каталог —
// безопасная замена: `$XDG_CACHE_HOME/trust-lang`, иначе `$TMPDIR/trust-lang`, иначе
// системный temp. Создаётся БЕЗ throw: недоступность диагностируется на записи
// выходного файла, а не через необработанное исключение/`terminate`.
inline std::filesystem::path resolveCacheDir() {
    namespace fs = std::filesystem;
    fs::path base;
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
        base = fs::path(xdg) / "trust-lang";
    } else if (const char* tmp = std::getenv("TMPDIR"); tmp && *tmp) {
        base = fs::path(tmp) / "trust-lang";
    } else {
        std::error_code ec;
        base = fs::temp_directory_path(ec) / "trust-lang";
    }
    std::error_code ec;
    fs::create_directories(base, ec);
    return base;
}

// Симлинки раскрываются через /proc/self/exe. Пустой путь - определить не удалось
// (вызывающий решает, что делать; тихого fallback нет).

inline std::filesystem::path executablePath() {
    std::error_code ec;
    std::filesystem::path exe = std::filesystem::canonical("/proc/self/exe", ec);
    if (ec) {
        return {};
    }
    return exe;
}

// Файл существует и исполняем (поиск исполняемого в PATH и проверка запечённого пути).
// Единая точка: детекция ccache/компилятора в разных слоях не дублирует бит-проверку доступа.
inline bool isExecutableFile(const std::filesystem::path& p) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec) || ec) {
        return false;
    }
    const std::filesystem::perms perm = std::filesystem::status(p, ec).permissions();
    if (ec) {
        return false;
    }
    const std::filesystem::perms ex = std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec;
    return (perm & ex) != std::filesystem::perms::none;
}

} // namespace trust::utils