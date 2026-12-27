#pragma once

// SourceMapWriter: mutable-сторона (builder space): файлы, выходные буферы, маппинги.

#include "diag/diagnostic_provenance.hpp"
#include "sourcemap/store/file_entry.hpp"
#include "sourcemap/store/output_buffer.hpp"
#include "sourcemap/store/source_map.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace trust {

class SourceMapReader;

// SourceMapWriter: mutable-сторона (builder space): файлы, выходные буферы, маппинги.

class SourceMapWriter : public SourceMap<MapperFile> {
  public:
    SourceMapWriter();
    explicit SourceMapWriter(std::string_view basePath, std::string_view tempPath = "");

    SourceMapWriter(const SourceMapWriter&) = delete;
    SourceMapWriter& operator=(const SourceMapWriter&) = delete;

    /// Определён в writer_to_reader.cpp: владеет неполным SourceMapReader (unique_ptr).
    ~SourceMapWriter();

    // Добавляет содержимое источника из памяти.
    // Если normalize == true: path нормализуется (приводится к относительному от baseDir).
    // Если normalize == false: filename проверяется - должен содержать только [a-zA-Z0-9_].
    // Возвращает MapperFile или {0} при ошибке.
    [[nodiscard]] MapperFile addSource(std::string filename, std::string content, bool normalize = true);

    // Загружает файл с диска.
    [[nodiscard]] MapperFile loadFile(std::string path);

    // addOutput: регистрирует выходной файл.
    [[nodiscard]] MapperFile addOutput(std::string filename, bool normalize = true);
    bool outputAppend(MapperFile idx, std::string_view text);
    /// Откат неподтверждённого хвоста вывода к размеру `size`. Откатываемый участок обязан
    /// не иметь маппингов (не печатал объявлений) — используется для удаления пустых обёрток/отступов.
    bool outputTruncate(MapperFile idx, std::size_t size);
    /// Удаляет последний временный output (используется для рендера выражения в строку).
    bool outputDrop(MapperFile idx);
    bool outputPrepend(MapperFile idx, std::string_view text, std::string_view ns = "");
    bool outputPrependLeading(MapperFile idx, std::string_view text);
    /// Хвостовая секция выходного файла: дописывается ПОСЛЕ тела (после всех `namespace`-областей).
    /// Нужна для `std::formatter<T>`/out-of-line кода для типа, объявленного в `namespace`.
    bool outputPostlude(MapperFile idx, std::string_view text);
    /// Перенести накопленный postlude в ТЕЛО в текущей позиции (глобальный уровень, сразу после
    /// закрытия пользовательского `namespace`). Postlude обязан быть виден точкам использования В ТЕЛЕ
    /// (напр. `main`), поэтому он не может ждать конца файла — flush'ится при выходе на глобальный уровень.
    bool flushPostlude(MapperFile idx);
    [[nodiscard]] std::string outputResult(MapperFile idx) const;
    [[nodiscard]] std::string_view outputBody(MapperFile idx) const;
    [[nodiscard]] bool saveOutput(std::string_view outputDir);

    [[nodiscard]] MapperRange makeRange(MapperLocation begin, MapperLocation end) const;
    [[nodiscard]] bool isValid(MapperLocation loc) const;
    [[nodiscard]] bool isValid(MapperRange range) const;

    bool addRangeMapping(MapperRange trustRange, MapperRange outRange);
    bool addNameMapping(MapperRange trustRange, MapperRange outRange, std::string_view trustName, std::string_view outName);
    bool addMacroMapping(MapperRange useRange, MapperRange definitionRange);

    /// Цепочка раскрытий макросов, содержащих диапазон (внутренний кадр → внешний).
    /// Проекция пар `use → definition`; имя — слово текста по точке использования.
    [[nodiscard]] std::vector<ExpansionFrame> macroExpansionChain(MapperRange useRange) const;

    struct MapStartEntry {
        MapperRange inputRange;
        MapperLocation outputBegin;
        /// false — запись создана только для позиции имени (name-mapping), диапазон НЕ попадает в
        /// карту: range-mapping объявления принадлежит заголовочному артефакту ([artifacts.source-map]).
        bool recordRange = true;
    };

    MapperRange mapStart(MapperRange from, MapperFile to, bool recordRange = true);
    MapperRange mapStop(MapperRange from);
    const MapStartEntry& mapStackTop() const;

    const SourceMapReader* toReader() const;

    [[nodiscard]] std::string_view filename(MapperLocation loc) const;
    [[nodiscard]] std::string_view source(MapperLocation loc) const;
    using SourceMap::fileHashOf;
    using SourceMap::filename;
    using SourceMap::findFileIdx;
    using SourceMap::line;
    using SourceMap::lineColumn;
    using SourceMap::lineCount;
    using SourceMap::locFromLine;
    using SourceMap::makeLoc;
    using SourceMap::source;
    using SourceMap::textOf;

    MapperFile findFileIdx(std::string_view filePath) const;

    void setBaseDirectory(std::string_view path);
    [[nodiscard]] const std::string& baseDirectory() const noexcept { return m_baseDirectory; }

    /// Устанавливает путь главного файла программы/модуля. Имя модуля любого файла
    /// (см. moduleName) вычисляется относительно каталога главного файла.
    void setMainModuleFile(MapperFile mainFile);
    /// Имя модуля по FileIdx: путь текущего файла относительно каталога главного файла,
    /// без расширения; разделители каталога ('/' и '\\') заменяются на '_'.
    /// Если главный файл не задан - используется baseDirectory.
    [[nodiscard]] std::string moduleName(MapperFile idx) const;

    // Пока счётчик > 0, addRangeMapping/addNameMapping/mapStart/mapStop/addMacroMapping - no-op.
    void suppressMapping() { ++m_mappingSuppressed; }
    void resumeMapping() {
        EXPECT(m_mappingSuppressed > 0);
        --m_mappingSuppressed;
    }
    [[nodiscard]] bool mappingSuppressed() const noexcept { return m_mappingSuppressed > 0; }
    /// True, если mapStart уже выполнен (стек маппинга не пуст) - т.е. можно безопасно
    /// вызывать mapDeclaredName (иначе mapStackTop FAULT). Используется для опционального
    /// маппинга синтетических узлов без исходного range.
    [[nodiscard]] bool mappingActive() const noexcept { return !m_mapStack.empty(); }

  private:
    static bool validateSimpleName(std::string_view name);
    std::string normalizePath(std::string_view path) const;

    std::string prependOf(MapperFile idx, unsigned indentSize = 4) const;
    /// Хвостовая (postlude) секция выходного файла (см. `outputPostlude`).
    [[nodiscard]] std::string postludeOf(MapperFile idx) const;

    // Буферы prepend-данных, ключ = FileIdx.raw
    std::unordered_map<uint32_t, OutputBuffer> m_outputBuffers;
    mutable std::unique_ptr<SourceMapReader> m_reader;

    std::string m_baseDirectory;
    std::string m_tempDirectory;
    MapperFile m_mainModuleFile{}; ///< FileIdx главного файла программы (см. moduleName).

    std::vector<MapStartEntry> m_mapStack;
    int m_mappingSuppressed = 0;
};

} // namespace trust
