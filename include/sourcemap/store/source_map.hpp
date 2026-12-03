#pragma once

// SourceMap<FileIdx>: шаблонная база хранения файлов и маппингов в tagged-пространстве позиций.

#include "sourcemap/store/file_entry.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace trust {

template <typename FileIdx>
struct SourceMap {
    static_assert(IsTaggedFile<FileIdx>, "SourceMap<FileIdx> requires TaggedFile (MapperFile or ReaderFile)");

    using FileType = TaggedFile<FileIdx>;
    using Location = TaggedLocation<FileIdx>;
    using Range = typename Location::RangeType;

    // Вложенные типы маппинга
    struct RangeMap {
        Range from;
        Range to;

        RangeMap() = default;
        RangeMap(Range f, Range t)
        : from(f)
        , to(t) {
            // clang-format off
            EXPECT(!from.isInvalid() && !to.isInvalid());
            // clang-format on
        }
    };

    struct NameMap {
        RangeMap rangeMap;
        std::string fromName;
        std::string toName;
        std::optional<Range> macroDefRange; // для макросов: диапазон определения

        NameMap() = default;
        NameMap(RangeMap r, std::string tn, std::string cn)
        : rangeMap(r)
        , fromName(std::move(tn))
        , toName(std::move(cn)) {
            EXPECT(!fromName.empty() && !toName.empty());
        }
    };

    /// Одно отображение позиции: запись владельца + спроецированный по позиции диапазон.
    struct MappingHit {
        RangeMap entry;
        Range range;
    };

    [[nodiscard]] const FileEntry& fileEntryOf(FileIdx idx) const { return const_cast<SourceMap*>(this)->mutableFileEntry(idx); }

    FileIdx findFileIdx(std::string_view name) const;

    // Ищет среди input и output файлов, сравнивая filename() с name или
    // std::filesystem::path(filename()).filename() с name.
    FileIdx findFileIdxByBasename(std::string_view name) const;

    [[nodiscard]] std::string_view filename(FileIdx idx) const;
    [[nodiscard]] std::string_view source(FileIdx idx) const;

    // Работают с Location (= TaggedLocation<FileIdx>)
    [[nodiscard]] FileEntry::LineColumn lineColumn(Location loc) const;
    [[nodiscard]] uint32_t line(Location loc) const { return lineColumn(loc).line; }
    [[nodiscard]] Location locFromLine(FileIdx idx, size_t line) const;

    /// Единственный вход запроса отображения: сторона карты выбирается по fileIdx позиции.
    [[nodiscard]] std::optional<MappingHit> mappingAt(Location loc) const;

    /// Все диапазоны карты, содержащие позицию (line, column), 1-based; отсортированы по размеру.
    [[nodiscard]] std::vector<Range> rangesAtLine(FileIdx idx, uint32_t line, uint32_t column = 1) const;

    [[nodiscard]] uint32_t lineCount(FileIdx idx) const { return static_cast<uint32_t>(fileEntryOf(idx).calc_line_count()); }

    [[nodiscard]] uint64_t fileHashOf(FileIdx idx) const;

    uint32_t inputCount() const { return static_cast<uint32_t>(m_inputs.size()); }
    uint32_t outputCount() const { return static_cast<uint32_t>(m_outputs.size()); }

    [[nodiscard]] Location makeLoc(FileIdx idx, uint32_t offset) const;

    std::string_view textOf(Range range) const;

    static constexpr int DEFAULT_LRU_SIZE = 4;
    SourceMap()
    : m_lc_cache(DEFAULT_LRU_SIZE)
    , m_loc_cache(DEFAULT_LRU_SIZE) {}
    explicit SourceMap(int lru_size)
    : m_lc_cache(lru_size)
    , m_loc_cache(lru_size) {}

  protected:
    /// Мутабельный доступ к записи файла — только зона записи компонента (writer/reader).
    FileEntry& mutableFileEntry(FileIdx idx);

    /// Сторона карты позиции: output-файл читает m_backward, input — m_forward.
    [[nodiscard]] const std::map<LocationPack::RawType, RangeMap>& rangesFor(FileIdx idx) const { return idx.isOutput() ? m_backward : m_forward; }

    /// Позиция (line, column) в 1-based координатах; единственная арифметика «строка+колонка → offset».
    [[nodiscard]] Location positionInLine(FileIdx idx, uint32_t line, uint32_t column) const;

    /// Спроецированный диапазон записи для позиции внутри `from`; nullopt — позиция вне записи.
    [[nodiscard]] static std::optional<Range> shiftedRangeIn(const RangeMap& entry, Location loc);

    std::map<LocationPack::RawType, RangeMap> m_forward;
    std::map<LocationPack::RawType, RangeMap> m_backward;
    // m_macroForward: маппинг «точка использования → определение макроса» (input → input)
    std::map<LocationPack::RawType, RangeMap> m_macroForward;
    std::vector<NameMap> m_nameMappings;

    // Неперемещаемый контейнер (адреса FileEntry стабильны): инвариант — sourcemap/store/MEMORY.md.
    std::deque<FileEntry> m_inputs;
    std::deque<FileEntry> m_outputs;

    using LcCacheKey = uint64_t;
    static_assert(sizeof(LcCacheKey) == sizeof(LocationPack::RawType) * 2);
    mutable LruCache<LcCacheKey, FileEntry::LineColumn> m_lc_cache;
    using LocCacheKey = uint64_t;
    static_assert(sizeof(LocCacheKey) == sizeof(LocationPack::RawType) * 2);
    mutable LruCache<LocCacheKey, Location> m_loc_cache;
};

template <typename FileIdx>
FileEntry& SourceMap<FileIdx>::mutableFileEntry(FileIdx idx) {
    SourceMap::FileType::checkLimit(idx.raw);
    EXPECT(!idx.isInvalid());

    size_t index = idx.as_index();
    if (idx.isOutput()) {
        EXPECT(index < m_outputs.size());
        return m_outputs[index];
    }

    EXPECT(index < m_inputs.size());
    return m_inputs[index];
}

template <typename FileIdx>
std::string_view SourceMap<FileIdx>::textOf(Range range) const {
    EXPECT(!range.isInvalid());
    std::string_view src = source(range.begin.fileIdx());
    LocationPack::RawType off = range.begin.offset() - 1;
    LocationPack::RawType len = range.end.offset() - range.begin.offset();
    if (off + len > src.size()) {
        FAULT("textOf: range [{},{}] out of bounds (source size={})", off, off + len, src.size());
    }
    return src.substr(off, len);
}

template <typename FileIdx>
std::optional<typename SourceMap<FileIdx>::Range> SourceMap<FileIdx>::shiftedRangeIn(const RangeMap& entry, Location loc) {
    if (entry.from.begin.fileIdx() != loc.fileIdx() || entry.from.end.isInvalid()) {
        return std::nullopt;
    }
    if (loc.packed < entry.from.begin.packed || loc.packed > entry.from.end.packed) {
        return std::nullopt;
    }
    const uint32_t delta = loc.packed - entry.from.begin.packed;
    return Range{Location::fromPacked(entry.to.begin.packed + delta), Location::fromPacked(entry.to.end.packed + delta)};
}

template <typename FileIdx>
std::optional<typename SourceMap<FileIdx>::MappingHit> SourceMap<FileIdx>::mappingAt(Location loc) const {
    if (loc.isInvalid()) {
        return std::nullopt;
    }
    const auto& ranges = rangesFor(loc.fileIdx());
    if (ranges.empty()) {
        return std::nullopt;
    }
    auto it = ranges.upper_bound(loc.packed);
    if (it == ranges.begin()) {
        return std::nullopt;
    }
    --it;
    const std::optional<Range> shifted = shiftedRangeIn(it->second, loc);
    if (!shifted.has_value()) {
        return std::nullopt;
    }
    return MappingHit{it->second, *shifted};
}

template <typename FileIdx>
typename SourceMap<FileIdx>::Location SourceMap<FileIdx>::positionInLine(FileIdx idx, uint32_t line, uint32_t column) const {
    const Location lineStart = locFromLine(idx, line);
    if (lineStart.isInvalid()) {
        return Location{};
    }
    const uint64_t offset = static_cast<uint64_t>(lineStart.offset()) + column - 1u;
    const uint32_t maxOffset = idx.isOutput() ? LocationPack::MAX_OFFSET_OUTPUT : LocationPack::MAX_OFFSET_INPUT;
    if (offset > maxOffset) {
        return Location{};
    }
    return makeLoc(lineStart.fileIdx(), static_cast<uint32_t>(offset));
}

template <typename FileIdx>
std::vector<typename SourceMap<FileIdx>::Range> SourceMap<FileIdx>::rangesAtLine(FileIdx idx, uint32_t line, uint32_t column) const {
    if (idx.isInvalid()) {
        FAULT("rangesAtLine: invalid FileIdx");
    }
    const Location loc = positionInLine(idx, line, column);
    if (loc.isInvalid()) {
        return {};
    }
    std::vector<Range> result;
    for (const auto& [key, entry] : rangesFor(idx)) {
        (void)key;
        if (entry.to.end.isInvalid()) {
            continue;
        }
        const std::optional<Range> shifted = shiftedRangeIn(entry, loc);
        if (shifted.has_value()) {
            result.push_back(*shifted);
        }
    }
    std::sort(result.begin(), result.end(), [](const Range& a, const Range& b) {
        const uint32_t sizeA = a.end.packed - a.begin.packed;
        const uint32_t sizeB = b.end.packed - b.begin.packed;
        return sizeA < sizeB;
    });
    return result;
}

template <typename FileIdx>
FileIdx SourceMap<FileIdx>::findFileIdx(std::string_view name) const {
    for (uint32_t i = 0; i < m_inputs.size(); ++i) {
        if (m_inputs[i].getFilename() == name) {
            return FileIdx::make_input(i);
        }
    }
    for (uint32_t i = 0; i < m_outputs.size(); ++i) {
        if (m_outputs[i].getFilename() == name) {
            return FileIdx::make_output(i);
        }
    }
    return FileIdx{0};
}

template <typename FileIdx>
FileIdx SourceMap<FileIdx>::findFileIdxByBasename(std::string_view name) const {
    // Сначала точное совпадение (полный путь)
    FileIdx exact = findFileIdx(name);
    if (!exact.isInvalid()) {
        return exact;
    }

    // Поиск по basename
    namespace fs = std::filesystem;
    for (uint32_t i = 0; i < m_inputs.size(); ++i) {
        std::string_view fname = m_inputs[i].getFilename();
        if (fname == name || fs::path(fname).filename() == name) {
            return FileIdx::make_input(i);
        }
    }
    for (uint32_t i = 0; i < m_outputs.size(); ++i) {
        std::string_view fname = m_outputs[i].getFilename();
        if (fname == name || fs::path(fname).filename() == name) {
            return FileIdx::make_output(i);
        }
    }
    return FileIdx{0};
}

template <typename FileIdx>
std::string_view SourceMap<FileIdx>::filename(FileIdx idx) const {
    return fileEntryOf(idx).getFilename();
}

template <typename FileIdx>
std::string_view SourceMap<FileIdx>::source(FileIdx idx) const {
    return fileEntryOf(idx).getSource();
}

template <typename FileIdx>
FileEntry::LineColumn SourceMap<FileIdx>::lineColumn(Location loc) const {
    // Ключ включает fileIdx - иначе при нескольких input/output файлах кэш
    // коллизирует по одинаковым offset'ам разных файлов (даёт неверные line/col).
    LcCacheKey key = (static_cast<LcCacheKey>(loc.fileIdx().raw) << sizeof(LocationPack::RawType) * 8) | static_cast<LcCacheKey>(loc.offset());
    const auto* cached = m_lc_cache.lookup(key);
    if (cached != nullptr) {
        return *cached;
    }
    if (loc.isInvalid()) {
        return FileEntry::LineColumn{1, 1};
    }
    auto result = fileEntryOf(FileIdx{loc.fileIdx().raw}).calc_column(loc.offset());
    m_lc_cache.insert(key, result);
    return result;
}

template <typename FileIdx>
typename SourceMap<FileIdx>::Location SourceMap<FileIdx>::locFromLine(FileIdx idx, size_t line) const {
    static constexpr size_t MAX_LINE = LocationPack::MAX_OFFSET_INPUT;
    if (line > MAX_LINE) {
        FAULT("locFromLine: line {} exceeds MAX_OFFSET {}", line, MAX_LINE);
    }
    uint32_t line32 = static_cast<uint32_t>(line);
    LocCacheKey key = (static_cast<LocCacheKey>(idx.raw) << sizeof(LocationPack::RawType) * 8) | line32;
    const auto* cached = m_loc_cache.lookup(key);
    if (cached != nullptr) {
        return *cached;
    }
    uint32_t offset = fileEntryOf(idx).calc_line_offset(line32);
    Location result{TaggedLocation<FileIdx>::makeLoc(idx, offset)};
    m_loc_cache.insert(key, result);
    return result;
}

template <typename FileIdx>
typename SourceMap<FileIdx>::Location SourceMap<FileIdx>::makeLoc(FileIdx idx, uint32_t offset) const {
    return Location{idx, offset};
}

template <typename FileIdx>
uint64_t SourceMap<FileIdx>::fileHashOf(FileIdx idx) const {
    return fileEntryOf(idx).getHash();
}

} // namespace trust
