#include "session/context.hpp"
#include "diag/registry.hpp"
#include "target/target.hpp"
#include "types/type_system.hpp"
#include "utils/error.hpp"
#include "utils/strings.hpp"

#include <filesystem>
#include <string_view>
#include <system_error>
#include <vector>

namespace trust {

namespace fs = std::filesystem;

namespace {
// Документирующий комментарий (`///`, `##`, `/**`) на строках непосредственно ПЕРЕД defBegin
// в том же файле. Возвращает склеенный текст строк (в естественном порядке) или "".
std::string precedingDocComment(const SourceMapWriter& src, MapperLocation defBegin) {
    if (defBegin.isInvalid()) {
        return "";
    }
    std::string_view text = src.source(defBegin.fileIdx());
    const auto lc = src.lineColumn(defBegin);
    const size_t defLine = lc.line; // 1-based номер строки определения

    // Разбиваем текст файла на строки (0-based индексы).
    std::vector<std::string_view> lines;
    {
        size_t pos = 0;
        while (pos <= text.size()) {
            const size_t nl = text.find('\n', pos);
            if (nl == std::string_view::npos) {
                lines.push_back(text.substr(pos));
                break;
            }
            lines.push_back(text.substr(pos, nl - pos));
            pos = nl + 1;
        }
    }
    auto isDocLine = [](std::string_view l) {
        size_t i = 0;
        while (i < l.size() && (l[i] == ' ' || l[i] == '\t')) {
            ++i;
        }
        return l.substr(i).starts_with("##") || l.substr(i).starts_with("/**");
    };

    // Строка, идущая сразу перед defLine (1-based) = индекс defLine-2 (0-based).
    std::vector<std::string> collected;
    for (size_t li = defLine; li > 1; --li) {
        const size_t idx = li - 2;
        if (idx >= lines.size() || !isDocLine(lines[idx])) {
            break;
        }
        collected.push_back(std::string(lines[idx]));
    }
    std::string out;
    for (auto it = collected.rbegin(); it != collected.rend(); ++it) {
        if (!out.empty()) {
            out += "\n";
        }
        out += *it;
    }
    return out;
}

// Хвостовой inline-док (`##<`) после конца определения (на той же строке).
// Возвращает комментарий целиком с маркером или "".
std::string trailingInlineDoc(const SourceMapWriter& src, MapperLocation defEnd) {
    if (defEnd.isInvalid()) {
        return "";
    }
    std::string_view text = src.source(defEnd.fileIdx());
    const size_t off = static_cast<size_t>(defEnd.offset() - 1); // 0-based
    if (off > text.size()) {
        return "";
    }
    const size_t nl = text.find('\n', off);
    const std::string_view rest = (nl == std::string_view::npos) ? text.substr(off) : text.substr(off, nl - off);
    // Макроопределение завершается ';' (`... @@@@;`), хвостовой док идёт ПОСЛЕ него на ТОЙ ЖЕ
    // строке. Конец диапазона определения может указывать на/до завершающего ';', поэтому маркер
    // (`##<`/`///<`) ищем в остатке строки, а не строго в позиции defEnd.
    const size_t hash = rest.find("##<");
    const size_t slash = rest.find("///<");
    size_t marker = std::string_view::npos;
    if (hash != std::string_view::npos && (slash == std::string_view::npos || hash < slash)) {
        marker = hash;
    } else if (slash != std::string_view::npos) {
        marker = slash;
    }
    if (marker != std::string_view::npos) {
        return std::string(rest.substr(marker));
    }
    return "";
}

// Документирующий комментарий макроопределения: доки ПЕРЕД begin + хвостовой inline-док
// (`///<`/`##<`) после end. Источник - текст файла (макроопределения сворачиваются в
// макропроцессоре и AST-узла не имеют), привязан к определению макроса в точке записи.
std::string macroDocComment(const SourceMapWriter& src, MapperLocation begin, MapperLocation end) {
    std::string out = precedingDocComment(src, begin);
    const std::string trail = trailingInlineDoc(src, end);
    if (!trail.empty()) {
        if (!out.empty()) {
            out += "\n";
        }
        out += trail;
    }
    return out;
}
} // namespace

Context::Context()
: m_sourceMap(std::make_unique<SourceMapWriter>())
, m_diag(std::make_unique<DiagnosticEngine>()) {
    m_diag->setSourceTextProvider(this);
    m_opts = Options(*m_diag);
    m_diag->setOptions(&*m_opts);
    // Пер-компонентная регистрация диагностик/флагов (см. diag/registry.hpp): каждая
    // диагностика/флаг и их дефолты регистрируются компонентом-владельцем на static-init.
    applyRegisteredDiagnostics(*m_opts);
    // Типичный файл даёт сотни уникальных spelling: предаллокация индекса пула убирает
    // серию rehash в горячем пути конвертации Term->AST.
    m_strings->reserve(512);
}

Context::Context(std::string_view basePath, std::string_view tempPath)
: m_sourceMap(std::make_unique<SourceMapWriter>(basePath, tempPath))
, m_diag(std::make_unique<DiagnosticEngine>()) {
    m_diag->setSourceTextProvider(this);
    m_opts = Options(*m_diag);
    m_diag->setOptions(&*m_opts);
    // Пер-компонентная регистрация диагностик/флагов (см. diag/registry.hpp).
    applyRegisteredDiagnostics(*m_opts);
    m_strings->reserve(512);
}

std::string_view Context::targetTriple() const {
    return m_target ? m_target->effectiveTriple() : std::string_view{};
}

std::string_view Context::targetOs() const {
    return m_target ? m_target->osName() : std::string_view{};
}

std::string_view Context::targetArch() const {
    return m_target ? m_target->archName() : std::string_view{};
}

std::string_view Context::targetCppStandard() const {
    return m_target ? std::string_view(m_target->targetInfo().cpp_standard) : std::string_view(kDefaultCppStandard);
}

SourceMapWriter& Context::source() {
    return *m_sourceMap;
}

const SourceMapWriter& Context::source() const {
    return *m_sourceMap;
}

std::string_view Context::fileName(MapperLocation loc) const {
    return m_sourceMap->fileEntryOf(loc.fileIdx()).getFilename();
}

std::string_view Context::fileContents(MapperLocation loc) const {
    return m_sourceMap->fileEntryOf(loc.fileIdx()).getSource();
}

SourceTextProvider::LineColumn Context::lineColumn(MapperLocation loc) const {
    const auto lc = m_sourceMap->lineColumn(loc);
    return SourceTextProvider::LineColumn{lc.line, lc.column};
}

std::vector<ExpansionFrame> Context::expansionChain(MapperRange range) const {
    return m_sourceMap->macroExpansionChain(range);
}

DiagnosticEngine& Context::diag() {
    return *m_diag;
}

Options& Context::opts() {
    return *m_opts;
}

AttrPool& Context::attrs() {
    if (!m_attr_pool) {
        m_attr_pool = std::make_unique<AttrPool>();
    }
    return *m_attr_pool;
}

const DiagnosticEngine& Context::diag() const {
    return *m_diag;
}

const Options& Context::opts() const {
    return *m_opts;
}

const TypeSystem& Context::types() const {
    EXPECT(m_type_registry);
    return *m_type_registry;
}

TargetContract& Context::target() {
    EXPECT(m_target && "target contract is not injected (Pipeline must call setTarget)");
    return *m_target;
}

const TargetContract& Context::target() const {
    EXPECT(m_target && "target contract is not injected (Pipeline must call setTarget)");
    return *m_target;
}

DeclCppFacts& Context::declCppFacts() {
    return target().declCppFacts();
}

const DeclCppFacts& Context::declCppFacts() const {
    return target().declCppFacts();
}

TypeReadModel Context::readTypes() const {
    EXPECT(m_type_registry);
    return TypeReadModel(m_type_registry->store(), m_type_registry->names(), m_type_registry->printer(), m_type_registry->builtins(),
                         m_type_registry->methods(), m_type_registry->callables(), m_type_registry->annotations(), m_type_registry->typeCodes());
}

RunServices Context::runServices() {
    return RunServices{readTypes(), diag(), source(), attrs(), opts(), declCppFacts(), target(), moduleResolver(), &declNodes()};
}

const AttrPool& Context::attrs() const {
    EXPECT(m_attr_pool);
    return *m_attr_pool;
}

std::shared_ptr<Macro> Context::macro() const {
    return m_macro;
}

void Context::setMacro(std::shared_ptr<Macro> macro) {
    m_macro = std::move(macro);
}

bool Context::setMacroDoc(std::string_view name, std::string_view doc) {
    // Поиск по string_view (прозрачный компаратор std::less<>) - без временной строки.
    // Ведущий '@' срезается единым источником utils::stripMacroSigil.
    auto it = m_macroDocs.find(utils::stripMacroSigil(name));
    if (it == m_macroDocs.end()) {
        return false; // переопределять нечего (макроса с таким ключом нет)
    }
    if (!doc.empty()) {
        it->second = internedTextSlot(doc);
    }
    return true;
}

void Context::addMacroDoc(std::string_view name, std::string_view doc) {
    const std::string_view key = utils::stripMacroSigil(name);
    if (!key.empty() && !doc.empty()) {
        m_macroDocs.emplace(std::string(key), internedTextSlot(doc)); // ключ - owned, значение - view пула прогона
    }
}

const std::string_view* Context::macroDoc(std::string_view name) const noexcept {
    // Поиск по string_view без аллокации (прозрачный компаратор).
    auto it = m_macroDocs.find(utils::stripMacroSigil(name));
    return it == m_macroDocs.end() ? nullptr : &it->second;
}

void Context::recordMacro(std::string name, MapperRange range) {
    MacroDef md;
    md.name = std::move(name);
    md.range = range;
    md.module = m_currentParseModule; // predef/stdlib DSL: разбор вне модуля → nullopt (видно везде)
    // Документирующий комментарий макроопределения (ведущий + хвостовой inline) - для LSP-док.
    // Интернируется в пул прогона: MacroDef и m_macroDocs делят один view ([fact.owner]).
    md.documentation = internedTextSlot(macroDocComment(*m_sourceMap, range.begin, range.end));
    // Записываем док в ЕДИНОЕ хранилище прогона (переопределение макроса перезаписывает док вместе с ним).
    // ВАЖНО: до push_back(std::move(md)) - после move имя md читать нельзя (док здесь view).
    if (!md.documentation.empty()) {
        addMacroDoc(md.name, md.documentation);
    }
    m_macroDefs.push_back(std::move(md));
}

} // namespace trust
