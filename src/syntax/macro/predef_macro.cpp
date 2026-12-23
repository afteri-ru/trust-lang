#include "syntax/parser/parser_error.hpp"
#include "syntax/util/diag.hpp"

#include "syntax/predef_macro.hpp"
#include "syntax/module_header.hpp"

#include "syntax/macro/pragma_evaluator.hpp"
#include "syntax/term/term.h"

#include "syntax/parser_services.hpp"
#include "sourcemap/mapper.hpp"
#include "diag/severity.hpp"
#include "trust/version.h"
#include "utils/strings.hpp"
#include "utils/utils.hpp"

#include "syntax/util/warning_push.h"
#include <sys/stat.h>
#include "syntax/util/warning_pop.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <utility>

namespace trust {
namespace syntax {

namespace {

// In-memory источник (`@...`, playground/LSP) не имеет файла на диске: MD5 не определён.
// Контракт макроса — строка фиксированной длины; диагностика здесь недопустима (анализ идёт).
constexpr std::string_view kUnavailableFileHash = "?????????????????????????????????";

// Монотонный счётчик @_COUNTER_ — член PredefMacroResolver (единица разбора): см. `m_counter` ([determinism.reproducibility]/[pipeline.process-owner]).

} // namespace

PredefMacroResolver::PredefMacroResolver(trust::ParserServices ctx)
: m_ctx(ctx) {
    char* source_date_epoch = std::getenv("SOURCE_DATE_EPOCH");
    if (source_date_epoch) {
        std::istringstream iss(source_date_epoch);
        iss >> m_timestamp;
        if (iss.fail() || !iss.eof()) {
            throw ParserError("Error: Cannot parse SOURCE_DATE_EPOCH (%s) as integer", source_date_epoch);
        }
    } else {
        m_timestamp = std::time(NULL);
    }
    // Доки value/context-макросов: единственный источник описаний — x-macro-реестры. Сидируются
    // при создании резолвера (idempotent addMacroDoc); прагм-доки — при использовании прагмы.
    for (int i = 0; i < static_cast<int>(PredefMacroId::Count); ++i) {
        const auto id = static_cast<PredefMacroId>(i);
        m_ctx.addMacroDoc(predefMacroName(id), predefMacroDesc(id));
    }
    for (int i = 0; i < static_cast<int>(ContextMacroId::Count); ++i) {
        const auto id = static_cast<ContextMacroId>(i);
        m_ctx.addMacroDoc(contextMacroName(id), contextMacroDesc(id));
    }
}
const std::vector<std::string>& PredefMacroResolver::pragmaMacroNames() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> n;
        for (int i = 0; i < static_cast<int>(PragmaMacroId::Count); ++i) {
            n.emplace_back(pragmaMacroName(static_cast<PragmaMacroId>(i)));
        }
        return n;
    }();
    return names;
}

std::vector<std::string> PredefMacroResolver::predefMacroNames() {
    std::vector<std::string> out;
    out.reserve(static_cast<size_t>(PredefMacroId::Count) + static_cast<size_t>(ContextMacroId::Count) + pragmaMacroNames().size());
    for (int i = 0; i < static_cast<int>(PredefMacroId::Count); ++i) {
        out.emplace_back(predefMacroName(static_cast<PredefMacroId>(i)));
    }
    for (int i = 0; i < static_cast<int>(ContextMacroId::Count); ++i) {
        out.emplace_back(contextMacroName(static_cast<ContextMacroId>(i)));
    }
    for (const auto& name : pragmaMacroNames()) {
        out.push_back(name);
    }
    return out;
}

bool PredefMacroResolver::checkPredefMacro(const TermPtr& term) {
    if (term->m_id != TermID::NAME) {
        return false;
    }
    return predefMacroId(term->getText()).has_value();
}

bool PredefMacroResolver::checkContextMacro(const TermPtr& term) {
    if (!term) {
        return false;
    }
    return contextMacroId(term->getText()).has_value();
}

void PredefMacroResolver::expandEmbedPredefMacros(std::string& text, const MapperRange& range) {
    if (range.begin.isInvalid()) {
        return;
    }
    const MapperLocation base = range.begin;
    const size_t n = text.size();
    std::string out;
    out.reserve(n);
    size_t i = 0;
    while (i < n) {
        // Ищем "@_<NAME>_" (значение-макрос), как в обычном коде. Имя после "@" читается
        // единой утилитой utils::extractName (вкл. юникод и '::') и включает ведущий '_'.
        if (i + 1 < n && text[i] == '@' && text[i + 1] == '_') {
            const std::string_view name = utils::extractName(text, i + 1);
            // Для "@_LINE_" → name = "_LINE_": имя открыто и закрыто одиночным '_'.
            if (name.size() >= 2 && name.front() == '_' && name.back() == '_') {
                const std::string cand = "@" + std::string(name); // "@_LINE_" и т.п.
                const MapperLocation occ = MapperLocation::makeLoc(base.fileIdx(), base.offset() + i);
                const MapperRange occRange(occ, occ);
                if (predefMacroId(cand).has_value()) {
                    // Значение-макрос: строковые (@_FILE_, @_DATE_) → C++-строковый
                    // литерал, целочисленные/имена - как есть.
                    TermPtr t = Term::Create(TermID::MACRO, cand, occRange, parser::token_type::MACRO);
                    expandValueMacro(t);
                    if (t->m_id == TermID::INTEGER || t->m_id == TermID::STRCHAR || t->m_id == TermID::NAME) {
                        if (t->m_id == TermID::STRCHAR) {
                            out += '"';
                            const std::string v(t->getText());
                            for (const char ch : v) {
                                if (ch == '"' || ch == '\\') {
                                    out += '\\';
                                }
                                out += ch;
                            }
                            out += '"';
                        } else {
                            out += t->getText();
                        }
                        i += cand.size();
                        continue;
                    }
                    m_ctx.diag().reportError(trust::syntax::ErrorId::PredefMacro, occRange, cand);
                } else if (contextMacroId(cand).has_value()) {
                    // Контекст-макрос: статически вычислимые (@_MODULE_NAME_ → NAME) раскрываются
                    // на парсере; требующие контекста функции/неймспейса (@_FUNCTION_ и др.) в
                    // {% %} не транслируются в C++ - диагностика вместо тихого fallback.
                    TermPtr t = Term::Create(TermID::MACRO, cand, occRange, parser::token_type::MACRO);
                    stampContextMacro(t);
                    if (t->m_id == TermID::INTEGER || t->m_id == TermID::STRCHAR || t->m_id == TermID::NAME) {
                        out += t->getText();
                        i += cand.size();
                        continue;
                    }
                    m_ctx.diag().reportError(trust::syntax::ErrorId::ContextMacro, occRange, cand);
                } else if (pragmaMacroId(cand).has_value()) {
                    // Прагма-макрос внутри {% %} не раскрывается - диагностика вместо тихого
                    // «ухода в сырой C++».
                    m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaMacro, occRange, cand);
                }
            }
        }
        out += text[i];
        ++i;
    }
    text = std::move(out);
}

// Единая точка входа раскрытия предопределённых макросов в потоке токенов (GetNextToken) и
// конкатенации (macro_expander). Диспетчер по реестрам: значение-макрос подставляет значение
// (expandValueMacro), контекст-макрос штампует транзитный маркер для анализатора
// (stampContextMacro), прагму оставляет нетронутой (её ведёт PragmaEvaluator).
parser::token_type PredefMacroResolver::expandPredefMacro(TermPtr& term) {
    if (!term) {
        throw ParserError("Environment variable not defined!");
    }
    if (term->m_id != TermID::MACRO) {
        return term->m_lexer_type;
    }

    const std::string_view text = term->getText();
    if (predefMacroId(text).has_value()) {
        return expandValueMacro(term);
    }
    if (contextMacroId(text).has_value()) {
        return stampContextMacro(term);
    }
    // Прагма (@_OPTION_ и т.п.) обрабатывается PragmaEvaluator ниже в GetNextToken - без ошибки.
    if (pragmaMacroId(text).has_value()) {
        return term->m_lexer_type;
    }
    // Неизвестный предопределённый макрос (токен вида @_..._, но не определён ни как
    // значение-макрос, ни как контекст-макрос, ни как прагма) - диагностика вместо тихого пропуска.
    if (looksLikePredefMacro(text)) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::PredefMacroNot, term->m_mapperRange, term->toString());
    }
    return term->m_lexer_type;
}

// Раскрывает значение-макрос (фиксированное значение, вычислимое на парсере).
parser::token_type PredefMacroResolver::expandValueMacro(TermPtr& term) {
    const std::string_view text = term->getText();
    const auto idOpt = predefMacroId(text);
    if (!idOpt.has_value()) {
        return term->m_lexer_type;
    }
    const PredefMacroId id = *idOpt;

    // Единые сеттеры вида значения: один TermID/lexer_type на вид (терм мутируется in place).
    const auto setInt = [&](std::string text) -> parser::token_type {
        term->m_id = TermID::INTEGER;
        term->setTextOwned(std::move(text));
        term->m_lexer_type = parser::token_type::INTEGER;
        return term->m_lexer_type;
    };
    const auto setStr = [&](std::string text) -> parser::token_type {
        term->m_id = TermID::STRCHAR;
        term->setTextOwned(std::move(text));
        term->m_lexer_type = parser::token_type::STRCHAR;
        return term->m_lexer_type;
    };
    const auto setName = [&](std::string text) -> parser::token_type {
        term->m_id = TermID::NAME;
        term->setTextOwned(std::move(text));
        term->m_lexer_type = parser::token_type::NAME;
        return term->m_lexer_type;
    };

    switch (id) {
    case PredefMacroId::Counter:
        return setInt(std::to_string(m_counter++));

    case PredefMacroId::TrustVersionMajor:
    case PredefMacroId::TrustVersionMinor:
    case PredefMacroId::TrustVersionPatch: {
        const int v = id == PredefMacroId::TrustVersionMajor   ? TRUST_VERSION_MAJOR
                      : id == PredefMacroId::TrustVersionMinor ? TRUST_VERSION_MINOR
                                                               : TRUST_VERSION_PATCH;
        return setInt(std::to_string(v));
    }

    case PredefMacroId::TrustVersion:
        return setStr(TRUST_VERSION_SHORT);

    case PredefMacroId::TrustGitHash:
        return setStr(TRUST_GIT_HASH);

    case PredefMacroId::TrustVersionFull:
        return setStr(TRUST_VERSION_FULL);

    case PredefMacroId::TrustDateBuild:
        return setStr(TRUST_DATE_BUILD);

    case PredefMacroId::Line:
    case PredefMacroId::FileLine:
        EXPECT(!term->m_mapperRange.begin.isInvalid() && "@_LINE_/@_FILE_LINE_: invalid location");
        EXPECT(term->m_mapperRange.begin.offset() > 0 && "@_LINE_/@_FILE_LINE_: zero offset (not mapped)");
        return setInt(std::to_string(sourceLocation(m_ctx.source(), term->m_mapperRange).line));

    case PredefMacroId::File:
    case PredefMacroId::FileName:
        EXPECT(!term->m_mapperRange.begin.isInvalid() && "@_FILE_/@_FILE_NAME_: invalid location");
        EXPECT(!term->m_mapperRange.begin.fileIdx().isInvalid() && "@_FILE_/@_FILE_NAME_: invalid file index");
        return setStr(sourceLocation(m_ctx.source(), term->m_mapperRange).file);

    case PredefMacroId::FileTimestamp: {
        std::string fname = std::string(m_ctx.source().filename(term->m_mapperRange.begin));
        struct stat st;
        if (stat(fname.c_str(), &st) == 0) {
            return setStr(utils::formatTimestamp(st.st_mtime, "%a %b %d %H:%M:%S %Y"));
        }
        return setStr("??? ??? ?? ??:??:?? ????");
    }

    case PredefMacroId::FileMd5: {
        auto fileIdx = term->m_mapperRange.begin.fileIdx();
        if (!fileIdx.isInvalid()) {
            uint64_t hash = m_ctx.source().fileHashOf(fileIdx);
            char hex[17];
            snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(hash));
            return setStr(std::string(hex));
        }
        return setStr(std::string(kUnavailableFileHash));
    }

    case PredefMacroId::Date:
        return setStr(utils::formatTimestamp(m_timestamp, "%b %e %Y"));

    case PredefMacroId::Time:
        return setStr(utils::formatTimestamp(m_timestamp, "%T"));

    case PredefMacroId::Timestamp:
        return setStr(utils::formatTimestamp(m_timestamp, "%a %b %e %T %Y"));

    case PredefMacroId::TimestampISO:
        return setStr(utils::formatTimestamp(m_timestamp, "%FT%TZ"));

    case PredefMacroId::RootDir:
        return setName(std::string(m_ctx.source().filename(term->m_mapperRange.begin)));

    case PredefMacroId::TargetTriple:
        return setStr(std::string(m_ctx.m_target_triple));

    case PredefMacroId::TargetOs:
        return setStr(std::string(m_ctx.m_target_os));

    case PredefMacroId::TargetArch:
        return setStr(std::string(m_ctx.m_target_arch));

    case PredefMacroId::TargetCppStandard:
        return setStr(std::string(m_ctx.m_target_cpp_standard));

    case PredefMacroId::Count:
        break;
    }

    m_ctx.diag().reportError(trust::syntax::ErrorId::PredefMacroNot, term->m_mapperRange, term->toString());
    return term->m_lexer_type;
}

// Штампует контекст-макрос транзитным маркером; значение статически вычислимых (@_MODULE_NAME_)
// подставляет на парсере, остальные разрешает анализатор (ContextMacroExpander, NameResolutionPass).
parser::token_type PredefMacroResolver::stampContextMacro(TermPtr& term) {
    const std::string_view text = term->getText();
    const auto idOpt = contextMacroId(text);
    if (!idOpt.has_value()) {
        return term->m_lexer_type;
    }
    const auto setKind = [&](TermID id, parser::token_type tok) -> parser::token_type {
        term->m_id = id;
        term->m_lexer_type = tok;
        return tok;
    };
    switch (*idOpt) {
    case ContextMacroId::Namespace:
    case ContextMacroId::NamespaceFull:
    case ContextMacroId::Function:
    case ContextMacroId::FuncDName:
    case ContextMacroId::FuncSig:
        return setKind(TermID::MACRO_CONTEXT, parser::token_type::MACRO_CONTEXT);

    case ContextMacroId::Class:
    case ContextMacroId::BareNamespace: // @$$ - «внешний блок или функция»
        return setKind(TermID::NAMESPACE, parser::token_type::NAMESPACE);

    case ContextMacroId::ModuleName: {
        EXPECT(!term->m_mapperRange.begin.isInvalid() && "@_MODULE_NAME_: invalid location");
        EXPECT(!term->m_mapperRange.begin.fileIdx().isInvalid() && "@_MODULE_NAME_: invalid file index");
        std::string logical;
        if (const auto module = m_ctx.currentParseModule(); module && m_ctx.moduleResolver() != nullptr) {
            logical = std::string(m_ctx.moduleResolver()->moduleLogicalName(*module));
        }
        if (!logical.empty()) {
            term->setTextOwned(encodeModuleNameForIdent(logical));
        } else {
            term->setTextOwned(m_ctx.source().moduleName(term->m_mapperRange.begin.fileIdx()));
        }
        return setKind(TermID::NAME, parser::token_type::NAME);
    }

    case ContextMacroId::ModuleFull: // $\
        term->setTextOwned("");
        return setKind(TermID::MODULE, parser::token_type::MODULE);

    case ContextMacroId::CheckArea:
        // @_CHECK_AREA_(...) обрабатывается в PragmaEvaluator::evalCheckArea (GetNextToken)
        // ДО раскрытия: он превращается в единый терм-маркер CheckAreaStmt. Если он доходит
        // сюда (напр. внутри {% %}), раскрывать нечего - оставляем без изменений (ниже ->
        // диагностика «context macro ... cannot be expanded inside {% %}/not implemented»).
        break;

    case ContextMacroId::Debug:
    case ContextMacroId::DebugScope:
        // @_DEBUG_/@_DEBUG_SCOPE_ обрабатываются в PragmaEvaluator::evalDebug (GetNextToken)
        // ДО раскрытия: аргументы захватываются, вызов заменяется единым терм-маркером DebugStmt.
        // Если макрос доходит сюда (напр. внутри {% %}), раскрывать нечего - оставляем без
        // изменений (ниже -> диагностика о недопустимом раскрытии).
        break;

    case ContextMacroId::Count:
        break;
    }
    return term->m_lexer_type;
}

} // namespace syntax
} // namespace trust
