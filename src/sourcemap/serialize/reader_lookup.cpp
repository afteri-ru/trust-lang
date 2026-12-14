// SourceMapReader/FileEntry: location/range/name lookup queries

#include "location/location.hpp"
#include "location/module_name.hpp"
#include "sourcemap/mapper.hpp"
#include "sourcemap/store/macro_lookup.hpp"
#include "sourcemap/store/word_at.hpp"
#include "utils/error.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

std::optional<SourceMapReader::NameMap> SourceMapReader::outNameOf(Location trustLoc, std::string_view trustName) const {
    // Возвращает полный NameMap (цель hover-ссылки - весь диапазон имени на
    // противоположной стороне, без сдвига по позиции курсора внутри имени).
    auto result = findNameInMappings(m_nameMappings, trustLoc.packed, [trustName](const NameMap& v) { return v.fromName == trustName; }, &RangeMap::from);
    if (result.has_value()) {
        return result;
    }

    // Если не найден - макрос (input → input): единственный путь к определению — macroDefinitionAt.
    const std::optional<Range> macroRange = macroDefinitionAt(trustLoc);
    if (macroRange.has_value()) {
        NameMap macroName;
        macroName.rangeMap.from = Range{trustLoc, trustLoc};
        macroName.rangeMap.to = Range{trustLoc, trustLoc};
        macroName.fromName = std::string(trustName);
        macroName.toName = std::string(trustName);
        macroName.macroDefRange = *macroRange;
        return macroName;
    }

    return std::nullopt;
}

std::optional<SourceMapReader::NameMap> SourceMapReader::trustNameOf(Location outLoc, std::string_view outName) const {
    // Возвращает полный NameMap (цель hover-ссылки - весь диапазон имени на
    // противоположной стороне, без сдвига по позиции курсора внутри имени).
    return findNameInMappings(m_nameMappings, outLoc.packed, [outName](const NameMap& v) { return v.toName == outName; }, &RangeMap::to);
}

std::optional<std::string> SourceMapReader::wordAt(Location loc) const {
    if (loc.isInvalid()) {
        return std::nullopt;
    }
    const std::string_view word = trust::wordAt(source(loc.fileIdx()), loc.offset());
    if (word.empty()) {
        return std::nullopt;
    }
    return std::string(word);
}

SourceMapReader::Location SourceMapReader::lspToLocation(ReaderFile idx, int line, int character) const {
    if (line < 0) {
        FAULT("lspToLocation: negative line ({})", line);
    }
    if (character < 0) {
        FAULT("lspToLocation: negative character ({})", character);
    }

    const Location loc = positionInLine(idx, static_cast<uint32_t>(line) + 1u, static_cast<uint32_t>(character) + 1u);
    if (loc.isInvalid()) {
        FAULT("lspToLocation: position (line {}, character {}) is outside the file", line, character);
    }
    return loc;
}

std::string_view SourceMapReader::sourceLine(ReaderFile idx, uint32_t line) const {
    if (idx.isInvalid() || line == 0) {
        return {};
    }
    const Location start = locFromLine(idx, line);
    if (start.isInvalid()) {
        return {};
    }
    const std::string& src = fileEntryOf(idx).getSource();
    const std::size_t begin = static_cast<std::size_t>(start.offset()) - 1;
    if (begin >= src.size()) {
        return {};
    }
    std::size_t end = src.size();
    const Location next = locFromLine(idx, line + 1u);
    if (!next.isInvalid() && next.offset() > 0 && static_cast<std::size_t>(next.offset()) - 1 <= src.size()) {
        end = static_cast<std::size_t>(next.offset()) - 1;
    }
    if (end > begin && src[end - 1] == '\n') {
        --end;
    }
    if (end < begin) {
        return {};
    }
    return std::string_view(src).substr(begin, end - begin);
}

std::string SourceMapReader::rangeToFragmentString(Range range) const {
    auto start = lineColumn(range.begin);
    auto end = lineColumn(range.end);
    return std::format("L{},{}-{},{}", start.line, start.column, end.line, end.column);
}

bool SourceMapReader::isTrustFileExt(const std::string& path) noexcept {
    return path.ends_with(".src");
}

bool SourceMapReader::isCppFileExt(const std::string& path) noexcept {
    return path.ends_with(kTranslationUnitExtension) || path.ends_with(kModuleHeaderExtension);
}

bool SourceMapReader::isInMemoryName(std::string_view name) noexcept {
    return name.starts_with('@');
}

ReaderFile SourceMapReader::findFile(const std::string& path) const {
    ReaderFile idx = findFileIdx(path);
    if (idx.isInvalid()) {
        std::string base = std::filesystem::path(path).filename().string();
        idx = findFileIdxByBasename(base);
    }
    return idx;
}

// Возвращает полный диапазон определения макроса по позиции точки использования.
// Полный диапазон (а не проекция по позиции курсора): проекция сдвигает `to` на delta, из-за
// чего для макросов в конце файла диапазон уходит за пределы source (→ «range out of bounds»).
std::optional<SourceMapReader::Range> SourceMapReader::macroDefinitionAt(Location useLoc) const {
    const RangeMap* entry = findEnclosingExpansion(m_macroForward, useLoc);
    if (entry == nullptr) {
        return std::nullopt;
    }
    return entry->to;
}

} // namespace trust
