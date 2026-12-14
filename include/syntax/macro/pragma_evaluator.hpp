#pragma once

// Обработка прагм и опций компилятора (@_PRAGMA_*, @_OPTION_*, @_HYGIENIC_).
// Вынесен из монолита Parser (src/syntax/parser/parser.cpp) в отдельный класс - одна
// ответственность. Владеет связанным состоянием: гигиенические имена (общие с
// раскрытием макросов) и список ожидаемых токенов @_PRAGMA_EXPECTED_.

#include "syntax/term/term_types.h"
#include "syntax/pragma_macro_x.hpp"
#include "syntax/parser_services.hpp"
#include "parser.yy.h" // parser::token_type (TRY_ALL_END)

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace trust {

namespace syntax {
class PredefMacroResolver;

/// Идентификаторы прагм (генерируются из TRUST_PRAGMA_MACROS).
enum class PragmaMacroId : int {
#define X(Name, Str, Desc) Name,
    TRUST_PRAGMA_MACROS(X)
#undef X
        Count,
};

// Таблица (имя, описание), генерируемая из x-macro. Описание - та же справка, что сидируется
// в Context::macroDocs (единый источник без рассинхрона между кодом и справкой).
inline constexpr struct {
    const char* name;
    const char* desc;
} kPragmaMacros[] = {
#define X(Name, Str, Desc) {Str, Desc},
    TRUST_PRAGMA_MACROS(X)
#undef X
};

/// Имя прагмы по идентификатору.
constexpr const char* pragmaMacroName(PragmaMacroId id) {
    return kPragmaMacros[static_cast<int>(id)].name;
}
/// Описание прагмы (для Context::macroDocs / справки).
constexpr const char* pragmaMacroDesc(PragmaMacroId id) {
    return kPragmaMacros[static_cast<int>(id)].desc;
}
/// Поиск идентификатора прагмы по имени (точное совпадение).
inline std::optional<PragmaMacroId> pragmaMacroId(std::string_view name) {
    for (int i = 0; i < static_cast<int>(PragmaMacroId::Count); ++i) {
        if (kPragmaMacros[i].name == name) {
            return static_cast<PragmaMacroId>(i);
        }
    }
    return std::nullopt;
}

/// Выполнение препроцессорных прагм парсера (PragmaCheck/PragmaEval/EvalOptionTrueFalseRaw)
/// вместе с гигиеническим состоянием (m_hygienic_*) и m_expected.
class PragmaEvaluator {
  public:
    PragmaEvaluator(trust::ParserServices ctx, syntax::PredefMacroResolver& predef);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    PragmaEvaluator(Ctx& ctx, syntax::PredefMacroResolver& predef)
    : PragmaEvaluator(trust::makeParserServices(ctx), predef) {}

    /// Проверяет, является ли терм прагмой (препроцессорной командой) с учётом того,
    /// что контекст-макросы (@_NAMESPACE_, @_FUNCTION_) прагмами не являются.
    bool pragmaCheck(const TermPtr& term) const;
    /// Выполняет прагму; buffer - буфер макросов (модифицируется: вставка результата).
    bool pragmaEval(const TermPtr& term, SequenceType& buffer);
    /// Сырая обработка @_OPTION_TRUE_/@_OPTION_FALSE_ прямо в GetNextToken:
    /// содержимое после имени флага берётся «сырым» (токены до закрывающей скобки),
    /// без разбивки по запятым и без ParseTerm-пре-парсинга. При срабатывании флага
    /// токены вставляются как есть. Возвращает true, если прагма распознана и обработана.
    bool evalOptionTrueFalseRaw(SequenceType& macroBuf);
    /// Сырая обработка `@_OPTION_SWITCH_(<selector>, <label>, <branch>, ..., _, <default>)` прямо в
    /// GetNextToken (ДО ParseTerm/грамматики): ветки могут быть сырыми последовательностями ``...``,
    /// которых грамматика не знает. Возвращает true, если прагма распознана и обработана.
    bool evalOptionSwitchRaw(SequenceType& macroBuf);
    /// Сырая обработка `@_OPTION_IIF_` ТОЛЬКО когда ветка — сырая последовательность ``...``
    /// (иначе форма решается штатным ParseTerm/pragmaEval без изменений). Возвращает true при обработке.
    bool evalOptionIIfRaw(SequenceType& macroBuf);

    /// Захват встроенного контекст-макроса `@_CHECK_AREA_(<area> [, <behavior>] [, <attr>...])`
    /// прямо в GetNextToken (ДО expandPredefMacro/прагм): вызов стирается из буфера и заменяется
    /// ОДНИМ терм-маркером (TermID::MACRO_CONTEXT, текст "@_CHECK_AREA_", аргументы - дочерние
    /// NAME-термы: [area, behavior?, attr...]). Терм term_to_ast превращает в узел CheckAreaStmt,
    /// семантика валидирует по текущей области и удаляет (кода не даёт). Разбор/валидация области
    /// и поведения строгие (не-поведение во 2-й позиции - ошибка). Возвращает true, если токен
    /// был @_CHECK_AREA_ (независимо от успеха разбора: при ошибке вызов удалён + диагностика).
    bool evalCheckArea(SequenceType& macroBuf);

    /// Захват встроенных системных макросов отладочного вывода (УРОВЕНЬ 1) прямо в GetNextToken
    /// (ДО expandPredefMacro/прагм):
    ///   - `@_DEBUG_(<masks>)` / `@_DEBUG_()` - включить фильтр/выключить вывод;
    ///   - `@_DEBUG_SCOPE_(<keywords> [, <spec>])` - дамп состояния скоупа анализатора в точке.
    /// Аргументы захватываются, вызов стирается и заменяется ОДНИМ терм-маркером
    /// (TermID::MACRO_CONTEXT, текст = имя макроса, аргументы - дочерние NAME-термы).
    /// term_to_ast строит узел DebugStmt, семантика применяет эффект и удаляет узел (кода не даёт).
    /// В release-сборке компилятора (TRUST_TRACE_ENABLED == 0) вызов стирается без маркера и даёт
    /// диагностику-предупреждение «debug output is not available in a release build».
    /// Возвращает true, если токен был @_DEBUG_/@_DEBUG_SCOPE_ (независимо от успеха разбора).
    bool evalDebug(SequenceType& macroBuf);

    /// Сброс кэша гигиенических имён при новом дереве раскрытия макроса (вызывает macro.cpp).
    void clearHygienicNames() { m_hygienic_names.clear(); }

    /// Список ожидаемых токенов, заданный @_PRAGMA_EXPECTED_ (читает GetNextToken).
    const std::vector<std::string>& expected() const { return m_expected; }
    /// Очистка списка ожидаемых токенов (после одноразовой проверки в GetNextToken).
    void clearExpected() { m_expected.clear(); }

    /// Закрывающий try-блока из @_PRAGMA_TRY_CLOSE_ (parser::token_type::TRY_ALL_END).
    /// END = нет ожидания. GetNextToken конвертирует финальную '}' в этот токен TRY_ALL_END.
    parser::token_type tryClose() const { return m_tryClose; }
    /// Очистка (после того как закрывающая '}' была конвертирована).
    void clearTryClose() { m_tryClose = parser::token_type::END; }

  private:
    /// Распознанный встроенный вызов `@_NAME_( ... )` во входном буфере (единая точка разбора
    /// формы для @_CHECK_AREA_, @_DEBUG_/@_DEBUG_SCOPE_, @_OPTION_TRUE_/@_OPTION_FALSE_).
    /// recognized — имя из набора и терм ещё НЕ материализованный маркер; ok — форма name(...) с
    /// корректно закрытой скобкой; close — индекс ')' в буфере; callRange — диапазон всего вызова.
    struct BuiltinCall {
        bool recognized = false;
        bool ok = false;
        bool unbalanced = false; ///< '(' найдена, но закрывающая ')' отсутствует
        std::string_view name;
        MapperRange nameRange;
        MapperRange callRange;
        size_t close = 0;
    };
    BuiltinCall parseBuiltinCall(const SequenceType& buf, std::initializer_list<std::string_view> names) const;

    /// Материализация сырой последовательности ``...`` через Scanner::ParseLexem (единый путь
    /// «текст→токены»); диапазоны ре-лексем — место директивы.
    SequenceType expandRawSequence(const TermPtr& raw, const MapperRange& site);

    trust::ParserServices m_ctx;
    syntax::PredefMacroResolver& m_predef;
    std::map<std::string, std::string> m_hygienic_names;
    int m_hygienic_counter = 0;
    std::vector<std::string> m_expected;
    parser::token_type m_tryClose = parser::token_type::END; // закрывающий try-блока (END = нет)
};

} // namespace syntax
} // namespace trust
