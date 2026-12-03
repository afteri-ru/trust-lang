#pragma once

// FileEntry: запись о входном/выходном файле (имя, содержимое, хэш, кеш line/column).

#include "location/location.hpp"
#include "utils/utils.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

class FileEntry {
  public:
    struct LineColumn {
        size_t line{1};
        size_t column{1};
    };

    FileEntry(std::string filename, std::string source = "");
    FileEntry() = default;

    [[nodiscard]] const std::string& getFilename() const noexcept { return m_filename; }
    [[nodiscard]] const std::string& getSource() const noexcept { return m_source; }
    [[nodiscard]] LocationPack::RawType size() const {
        INVARIANT("sourcemap.file.size_limit", m_source.size() <= LocationPack::MAX_OFFSET_INPUT); // иначе offset усечётся
        return static_cast<LocationPack::RawType>(m_source.size());
    }
    [[nodiscard]] uint64_t getHash() const noexcept;

  private:
    // Запись содержимого/имени — только зоны записи компонента (writer/reader); наружу — чтение.
    template <typename FileIdx>
    friend struct SourceMap;
    friend class SourceMapWriter;
    friend class SourceMapReader;

    void setFilename(std::string f);
    void setSource(std::string s);
    void appendSource(std::string_view text);
    void setHashOriginal(std::optional<uint64_t> h) noexcept { m_hash_original = h; }

    // Вычисление строк и колонок по смещению в файле и наоборот: SparseCache + линейный поиск.
    // Доступ — только через SourceMap (там LRU-кеш с O(1) поиском).
    [[nodiscard]] LineColumn calc_column(size_t offset) const;

    [[nodiscard]] size_t calc_line_offset(size_t line) const;

    [[nodiscard]] size_t calc_line_count() const { return std::count(m_source.begin(), m_source.end(), '\n') + 1; }

    std::string m_filename;
    std::string m_source;
    mutable std::optional<uint64_t> m_hash;
    std::optional<uint64_t> m_hash_original{std::nullopt};
    mutable SparseCache m_sparseCache;

    void ensureCache() const;
    void invalidateCache() noexcept {
        m_sparseCache.invalidate();
        m_hash.reset();
    }
};

} // namespace trust
