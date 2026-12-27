#include "syntax/macro/pragma_evaluator.hpp"
#include "syntax/util/diag.hpp"

#include "syntax/predef_macro.hpp"
#include "syntax/parser.h"
#include "syntax/term/term.h"

#include "syntax/check_area.hpp"
#include "syntax/parser_services.hpp"
#include "syntax/lexer.h"
#include "diag/severity.hpp"

#include "syntax/util/warning_push.h"
#include "parser.yy.h"
#include "syntax/util/warning_pop.h"

#include <utility>

namespace trust {
namespace syntax {

/// Материализация сырой последовательности ``...``: ЕДИНЫЙ путь «текст→токены» (Scanner::ParseLexem).
/// Диапазоны ре-лексем — место директивы (как у @@ @@@@-тела), чтобы source-map/диагностика
/// указывали на вызов прагмы, а не в синтетический источник «parselexem».
SequenceType PragmaEvaluator::expandRawSequence(const TermPtr& raw, const MapperRange& site) {
    SequenceType seq = Scanner::ParseLexem(m_ctx, std::string(raw->getText()));
    // Диапазон сайта — только первому и последнему токену; промежуточные — invalid (не
    // регистрируются в source-map). Как у раскрытия многострочных макросов: иначе повторное
    // отображение одного диапазона на разные span'ы даёт ICE (mapStop already mapped).
    const size_t n = seq.size();
    for (size_t i = 0; i < n; ++i) {
        if (!seq[i]) {
            continue;
        }
        seq[i]->m_mapperRange = (n == 1 || i == 0 || i == n - 1) ? site : MapperRange{};
    }
    return seq;
}

bool PragmaEvaluator::pragmaCheck(const TermPtr& term) const {
    if (term && looksLikePredefMacro(term->getText())) {
        // Контекст-макросы (@_NAMESPACE_, @_FUNCTION_, @_CLASS_, ...) - не прагмы,
        // а значения/имена, раскрываемые анализатором (информация анализатора). Иначе после
        // expandPredefMacro (m_id = MACRO_CONTEXT/NAMESPACE) они попадали бы в ветку прагм и съедались.
        if (term->m_id == TermID::MACRO_CONTEXT) {
            return false;
        }
        // Значение-макросы и контекст-макросы (по имени) прагмами не являются.
        if (m_predef.checkPredefMacro(term)) {
            return false;
        }
        if (m_predef.checkContextMacro(term)) {
            return false;
        }
        return true;
    }
    return false;
}

bool PragmaEvaluator::pragmaEval(const TermPtr& term, SequenceType& buffer) {
    // Директива препроцессора в стиле C `#pragma message` / GCC `_Pragma`:
    //   @_PRAGMA_MESSAGE_("Compiling ", __FILE__, "...")  - информационное сообщение
    //   @_PRAGMA_WARNING_("...")                          - предупреждение
    //   @_PRAGMA_ERROR_("...")                            - ошибка
    //   @_PRAGMA_EXPECTED_("==", "===", ...)                - ожидаемый следующий токен
    //   @_OPTION_ / @_OPTION_PUSH_ / @_OPTION_POP_ / @_OPTION_TRUE_/FALSE__/IIF__
    //   @_HYGIENIC_(name)                                 - гигиеническое имя
    DEBUG_ASSERT(term);

    const auto idOpt = pragmaMacroId(term->getText());
    if (!idOpt.has_value()) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::UnknownPragma, term->m_mapperRange, term->toString());
        return true;
    }
    const PragmaMacroId id = *idOpt;
    // Док прагмы - из x-macro (единственный источник описаний, без рассинхрона с кодом).
    m_ctx.addMacroDoc(pragmaMacroName(id), pragmaMacroDesc(id));

    switch (id) {
    case PragmaMacroId::Hygienic:
        if (term->size() != 1) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::HygienicArg, term->m_mapperRange);
            return false;
        }
        {
            std::string ident(term->at(0).second->getText());
            auto iter = m_hygienic_names.find(ident);
            std::string gen;
            if (iter != m_hygienic_names.end()) {
                gen = iter->second;
            } else {
                m_hygienic_counter++;
                gen = ident + "__G" + std::to_string(m_hygienic_counter) + "_";
                m_hygienic_names.insert({ident, gen});
            }
            buffer.insert(buffer.begin(), Term::Create(TermID::NAME, gen, {}, parser::token_type::NAME));
        }
        return true;

    case PragmaMacroId::Option:
        if (term->size() != 2) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaOption, term->m_mapperRange);
            return false;
        }
        {
            std::string name(term->at(0).second->getText());
            std::string sev_name(term->at(1).second->getText());
            if (m_ctx.opts().isFlagByName(name)) {
                const std::string v = sev_name;
                if (v == "on" || v == "1" || v == "true") {
                    m_ctx.opts().setEnabledByName(name, true);
                } else if (v == "off" || v == "0" || v == "false" || v == "ignore") {
                    m_ctx.opts().setEnabledByName(name, false);
                } else if (!m_ctx.opts().setFlagValueByName(name, v)) {
                    m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaOptionInvalid, term->m_mapperRange, v, name);
                    return false;
                }
                return true;
            }
            if (!m_ctx.opts().isRegisteredByName(name)) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaOptionUnknown, term->m_mapperRange, name);
                return false;
            }
            // Значения severity берутся из x-macro SEVERITIES (severityFromName), в т.ч. "ignore".
            const auto parsed = severityFromName(sev_name);
            if (!parsed.has_value()) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaOptionUnknownStatus, term->m_mapperRange, sev_name);
                return false;
            }
            m_ctx.opts().setSourceByName(name, *parsed, term->m_mapperRange);
        }
        return true;

    case PragmaMacroId::OptionPush:
        m_ctx.opts().pushSource();
        return true;

    case PragmaMacroId::OptionPop:
        try {
            m_ctx.opts().popSource(term->m_mapperRange);
        } catch (const std::runtime_error& e) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaEval, term->m_mapperRange, e.what());
        }
        return true;

    case PragmaMacroId::OptionTrue:
    case PragmaMacroId::OptionFalse: {
        // Доки обеих веток сидируются и здесь (fallback), и в evalOptionTrueFalseRaw (реальный путь).
        m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionTrue), pragmaMacroDesc(PragmaMacroId::OptionTrue));
        m_ctx.addMacroDoc(pragmaMacroName(PragmaMacroId::OptionFalse), pragmaMacroDesc(PragmaMacroId::OptionFalse));

        if (term->size() < 1) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlag, term->m_mapperRange, term->getText());
            return false;
        }
        std::string flag(term->at(0).second->getText());
        if (!m_ctx.opts().isFlagByName(flag)) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagUnknown, term->m_mapperRange, flag, term->getText());
            return false;
        }
        const bool enabled = m_ctx.opts().isEnabledByName(flag);
        const bool fire = (id == PragmaMacroId::OptionTrue) ? enabled : !enabled;
        if (fire) {
            SequenceType block;
            block.reserve(static_cast<size_t>(term->size() - 1));
            for (int i = 1; i < term->size(); i++) {
                TermPtr t = term->at(i).second;
                if (!t) {
                    continue;
                }
                if (t->getTermID() == TermID::RAW_SEQUENCE) {
                    SequenceType expanded = expandRawSequence(t, term->m_mapperRange);
                    block.insert(block.end(), expanded.begin(), expanded.end());
                } else {
                    t->m_mapperRange = term->m_mapperRange;
                    block.push_back(t);
                }
            }
            buffer.insert(buffer.begin(), block.begin(), block.end());
        }
        return true;
    }

    case PragmaMacroId::OptionIIf: {
        if (term->size() != 3) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagSet, term->m_mapperRange, term->getText());
            return false;
        }
        std::string flag(term->at(0).second->getText());
        if (!m_ctx.opts().isFlagByName(flag)) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaFlagUnknown, term->m_mapperRange, flag, term->getText());
            return false;
        }
        const bool enabled = m_ctx.opts().isEnabledByName(flag);
        const int idx = enabled ? 1 : 2;
        TermPtr t = term->at(idx).second;
        if (t && t->getTermID() == TermID::RAW_SEQUENCE) {
            SequenceType expanded = expandRawSequence(t, term->m_mapperRange);
            buffer.insert(buffer.begin(), expanded.begin(), expanded.end());
        } else if (t) {
            t->m_mapperRange = term->m_mapperRange;
            buffer.insert(buffer.begin(), t);
        }
        return true;
    }

    case PragmaMacroId::OptionSwitch:
        // Прагма распознана (не «unknown»); ветки-``...`` материализует evalOptionSwitchRaw
        // в GetNextToken до ParseTerm — здесь (форма без ``...``) вставки нет.
        return true;

    case PragmaMacroId::PragmaMessage:
    case PragmaMacroId::PragmaWarning:
    case PragmaMacroId::PragmaError: {
        // Сообщение прагмы = конкатенация текстов всех аргументов (место диагностики - сама прагма).
        std::string message;
        for (int i = 0; i < term->size(); i++) {
            message += term->at(i).second->getText();
        }
        if (id == PragmaMacroId::PragmaMessage) {
            m_ctx.diag().reportNote(term->m_mapperRange, "{}", message);
        } else if (id == PragmaMacroId::PragmaWarning) {
            m_ctx.diag().report(Severity::Warning, term->m_mapperRange, syntax::DiagId::PragmaWarning, "{}", message);
        } else {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaMessage, term->m_mapperRange, message);
        }
        break;
    }

    case PragmaMacroId::PragmaExpected:
        if (term->size() == 0) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaExpected, term->m_mapperRange);
            return false;
        }
        m_expected.clear();
        for (int i = 0; i < term->size(); i++) {
            m_expected.push_back(std::string(term->at(i).second->getText()));
        }
        return true;

    case PragmaMacroId::TryClose:
        // @_PRAGMA_TRY_CLOSE_("|}") — финальная '}' текущего try-блока станет закрывающим `|}`
        // (TRY_ALL_END). Используется макросом try, чтобы дать классический синтаксис try { ... }.
        if (term->size() != 1) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaTry, term->m_mapperRange);
            return false;
        }
        // Резолвим закрывающий в parser::token_type (TRY_ALL_END) здесь.
        {
            const std::string closer = std::string(term->at(0).second->getText());
            if (closer == "|}") {
                m_tryClose = parser::token_type::TRY_ALL_END;
            } else {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaTryClose, term->m_mapperRange, closer);

                return false;
            }
        }
        return true;

    case PragmaMacroId::PragmaDoc:
        // Переопределение/установка документирующего комментария макроса (ЕДИНОЕ хранилище
        // Context::macroDocs, ключ = первый терм без '@'): @_PRAGMA_DOC_("имя", "текст").
        // setMacroDoc переопределяет только УЖЕ СУЩЕСТВУЮЩИЙ макрос; если ключа нет - error.
        if (term->size() != 2) {
            m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaDoc, term->m_mapperRange);
            return false;
        }
        {
            const std::string name(term->at(0).second->getText());
            if (!m_ctx.setMacroDoc(name, std::string(term->at(1).second->getText()))) {
                m_ctx.diag().reportError(trust::syntax::ErrorId::PragmaDocUnknown, term->m_mapperRange, name);
            }
        }
        return true;

    case PragmaMacroId::Count:
        break;
    }
    return true;
}

} // namespace syntax
} // namespace trust
