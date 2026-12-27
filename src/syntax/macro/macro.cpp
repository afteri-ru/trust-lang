#include "syntax/lexer.h"

#include "syntax/macro.h"
#include "syntax/macro/macro_split.hpp"
#include "syntax/parser.h"
#include "sourcemap/mapper.hpp"
#include "syntax/util/diag.hpp"
#include "diag/base_diags.hpp"
#include "syntax/util/sigil_option.hpp"
#include "utils/error.hpp"
#include "utils/ice.hpp"
#include "utils/strings.hpp"
#include "diag/diag.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace trust {

namespace {

// Подавление -Wsigil для макроса, вызванного без '@'. Возвращает true, если bare-имя есть в
// значении флага "keywords" (cli-имя, запятая-разделение) как запись БЕЗ ведущего '@'
// (макрос «как ключевое слово»). Записи с '@' суппресс НЕ дают (односторонняя логика).
bool isKeywordSigilSuppressed(const trust::ParserServices& ctx, std::string_view bareName) {
    const auto kw = ctx.opts().flagValueByName("keywords");
    if (!kw || kw->empty()) {
        return false;
    }
    std::string_view s = *kw;
    size_t i = 0;
    while (i < s.size()) {
        const size_t j = s.find(',', i);
        const size_t end = (j == std::string_view::npos) ? s.size() : j;
        const std::string_view entry = s.substr(i, end - i);
        if (!entry.empty() && entry[0] != '@' && entry == bareName) {
            return true;
        }
        i = (j == std::string_view::npos) ? s.size() : j + 1;
    }
    return false;
}

} // namespace

// Символы, запрещённые в имени/сигнатуре макроса. Допустимы как термы-разделители/маркеры:
// `:` - разделитель типа возврата (`@@ func $name ( ... ): $... @@`), `{`/`}` - терминатор
// сигнатуры/граница блока тела (`@@ func $name ( ... ): $... { @@`), `@` - префикс имени
// другого макроса в сигнатуре (`@@ @foo func $name ... @@`).

Macro::Macro(trust::ParserServices ctx)
: m_ctx(std::move(ctx)) {
    // Базовый скоуп (например, для макросов встроенного dsl).
    m_scopes.emplace_back();
}

void Macro::PushScope() {
    m_scopes.emplace_back();
}

void Macro::PopScope() {
    if (m_scopes.size() <= 1) {
        FAULT("Cannot pop the base macro scope");
    }
    m_scopes.pop_back();
}

MacroScope* Macro::FindScope(std::string_view key) {
    for (auto iter = m_scopes.rbegin(); iter != m_scopes.rend(); ++iter) {
        if (iter->find(key) != iter->end()) {
            return &*iter;
        }
    }
    return nullptr;
}

const MacroScope* Macro::FindScope(std::string_view key) const {
    for (auto iter = m_scopes.rbegin(); iter != m_scopes.rend(); ++iter) {
        if (iter->find(key) != iter->end()) {
            return &*iter;
        }
    }
    return nullptr;
}

SequenceType* Macro::FindMacroList(std::string_view key) {
    MacroScope* scope = FindScope(key);
    return scope ? &scope->find(key)->second.defs : nullptr;
}

const SequenceType* Macro::FindMacroList(std::string_view key) const {
    const MacroScope* scope = FindScope(key);
    return scope ? &scope->find(key)->second.defs : nullptr;
}

bool Macro::isBaseScopeGroup(std::string_view key) const {
    DEBUG_ASSERT(!m_scopes.empty());
    // Базовый скоуп (индекс 0) заполняется DSL; скоупы модулей добавляются выше него.
    return m_scopes.front().find(key) != m_scopes.front().end();
}

bool Macro::isDslScopeGroup(const TermPtr& definition) {
    DEBUG_ASSERT(!m_scopes.empty());
    if (m_scopes.size() <= 1) {
        return false; // действия самого DSL (загрузка базового скоупа) - разрешены
    }
    TermPtr term = definition;
    return FindScope(toMacroHash(term)) == &m_scopes.front();
}

std::string Macro::toMacroHash(TermPtr& term) {
    return syntax::toMacroHash(m_ctx, term);
}

TermID Macro::MarkerToken(std::string_view key) const {
    return syntax::markerToken(*this, key);
}

// replase

SequenceType Macro::GetMacroId(TermPtr& term) {
    return syntax::getMacroId(m_ctx, term);
}

std::string Macro::GetMacroMaping(const std::string str, const char* separator) {

    std::string result;

    SequenceType* macro_list = FindMacroList(str);
    if (!macro_list) {
        return result;
    }

    for (auto iter = macro_list->begin(); iter != macro_list->end(); ++iter) {

        if (!result.empty() && separator) {
            result += separator;
        }

        result += (*iter)->toString();
    }
    return result;
}

bool Macro::CheckMacro(const TermPtr& term) {
    return syntax::checkMacro(m_ctx, term);
}

TermPtr Macro::EvalOpMacros(TermPtr& term) {

    DEBUG_ASSERT(term);

    if (term->getTermID() == TermID::MACRO_DEL) {
        if (!RemoveMacro(term)) {
            // Явная диагностика (не тихий stderr): удаление несуществующего макроса.
            m_ctx.diag().reportError(trust::syntax::ErrorId::MacroNot, term->m_mapperRange, toMacroHash(term));
        }
        return term;
    }

    if (term->getTermID() != TermID::MACRO_SEQ || !term->m_right) {
        m_ctx.diag().reportError(trust::syntax::ErrorId::MacroOperand, term->m_mapperRange, term->toString());
        return term; // не продолжать EvalOpMacros с не-макросом
    }

    if (!CheckMacro(term)) {
        return term; // макрос некорректен (мягкие ошибки) - не регистрируем
    }

    // Базовый скоуп (DSL) неизменяем из файла: переопределение тела и расширение арности группы,
    // определённой вне модулей, ОТКЛОНЯЕТСЯ (действует базовое тело) — иначе смысл языковой
    // поверхности зависел бы от набора/порядка загруженных файлов.
    if (isDslScopeGroup(term)) {
        const std::string key = toMacroHash(term);
        m_ctx.report(term->m_mapperRange, syntax::DiagId::DslMacroRedefined,
                     "macro group '{}' is defined in the DSL base scope; a file cannot redefine it (customize the language surface via --dsl)", key);
        return term; // определение не применяется
    }

    // Имя макроса для диагностики (из сигнатуры m_sequence).
    auto macro_name = [&](TermPtr t) -> std::string {
        SequenceType mid = GetMacroId(t);
        std::string s;
        for (auto& e : mid) {
            if (!s.empty()) {
                s += " ";
            }
            s += e->getText();
        }
        return s;
    };

    TermPtr macro = GetMacroById(GetMacroId(term));

    if (macro) {
        // Макрос с такой сигнатурой уже существует -> переопределение тела.
        // Уровень диагностики управляется опцией "macro-redefined".
        m_ctx.report(term->m_mapperRange, syntax::DiagId::MacroRedefined, "Macro duplication '{}' and '{}'!", macro_name(term), macro->toString());

        macro->m_right = term->m_right;

    } else {

        // Новый макрос - регистрируем в текущем скоупе.
        macro = term;

        SequenceType* macro_list = FindMacroList(toMacroHash(macro));
        if (macro_list) {
            macro_list->push_back(macro);
        } else {
            // Создание нового макроса - в верхнем (текущем) скоупе.
            m_scopes.back()[toMacroHash(macro)].defs.push_back(macro);
        }
    }

    // Реестр имён макросов для LSP: определения не теряются после PopScope модуля.
    // Плюс классификация макроса для форматтера (no-paren/contract) хранится вместе с записью
    // группы (MacroEntry::kind) и коллбек в реальном времени.
    if (macro) {
        try {
            SequenceType mid = GetMacroId(macro);
            if (!mid.empty() && mid[0]) {
                m_ctx.recordMacro(std::string(mid[0]->getText()), macro->m_mapperRange);
                const MacroKind k = classifyMacro(macro);
                const std::string name = syntax::toMacroHashName(mid[0]->getText());
                // Группа могла существовать и раньше (в любом скоупе) - обновляем класс у её записи.
                if (MacroScope* sc = FindScope(name)) {
                    const auto it = sc->find(name);
                    if (it != sc->end()) {
                        it->second.kind = k;
                    }
                }
                if (on_macro_kind) {
                    on_macro_kind(name, k, /*removed=*/false, macro->m_mapperRange.begin.offset());
                }
            }
        } catch (const ice::InternalCompilerError&) {
            throw; // ICE уже опубликован каналом: best-effort метаданные не должны его глотать
        } catch (const FatalError&) {
            throw; // Fatal опубликован единой моделью ([diag.single-model])
        } catch (const std::exception& e) {
            // Метаданные для LSP (имя/класс/коллбек) — best-effort, но ошибка не теряется.
            m_ctx.diag().report(Severity::Warning, macro->m_mapperRange, syntax::DiagId::MacroMetadataError, "macro registration metadata error: {}", e.what());
        }
    }
    return macro;
}

bool Macro::RemoveMacro(TermPtr& term) {

    SequenceType list = GetMacroId(term);
    DEBUG_ASSERT(!list.empty());

    MacroScope* scope = FindScope(toMacroHash(term));
    if (!scope) {
        return false;
    }
    if (scope == &m_scopes.front() && m_scopes.size() > 1) {
        // Базовый скоуп неизменяем из файла (см. EvalOpMacros). Диагностика выдана, удаление не
        // выполняется; true - чтобы вызывающий не добавил ложную ошибку «макрос не найден».
        const std::string key = toMacroHash(term);
        m_ctx.report(term->m_mapperRange, syntax::DiagId::DslMacroRedefined,
                     "macro group '{}' is defined in the DSL base scope; a file cannot remove it (customize the language surface via --dsl)", key);
        return true;
    }

    auto found = scope->find(toMacroHash(term));
    std::vector<std::string_view> signature;
    signature.reserve(list.size());
    for (const auto& name : list) {
        signature.push_back(name->getText());
    }
    TermPtr target = syntax::findDefinitionBySignature(*this, found->first, signature);
    if (!target) {
        return false;
    }
    auto& defs = found->second.defs;
    defs.erase(std::find(defs.begin(), defs.end(), target));

    // Если группа (имя) стала пустой - запись целиком удаляется, класс пропадает вместе с ней.
    // Если в группе остались другие арности, имя макроса всё ещё живо -> класс сохраняется.
    if (defs.empty()) {
        const MacroKind groupKind = found->second.kind;
        scope->erase(found);
        if (on_macro_kind) {
            on_macro_kind(syntax::toMacroHashName(list[0]->getText()), groupKind, /*removed=*/true, term->m_mapperRange.begin.offset());
        }
    }

    return true;
}

bool Macro::isEmpty() const {
    for (const auto& scope : m_scopes) {
        if (!scope.empty()) {
            return false;
        }
    }
    return true;
}

size_t Macro::CountInScope(size_t scopeIdx) const {
    EXPECT(scopeIdx < m_scopes.size() && "Macro scope index out of range");
    size_t count = 0;
    for (const auto& [key, entry] : m_scopes[scopeIdx]) {
        count += entry.defs.size();
    }
    return count;
}

std::vector<std::string> Macro::MacroNames() const {
    std::set<std::string> names;
    for (const auto& scope : m_scopes) {
        for (const auto& [key, entry] : scope) {
            (void)entry;
            names.insert(key);
        }
    }
    return std::vector<std::string>(names.begin(), names.end());
}

std::string Macro::Dump() {
    std::string result;
    // Дамп по всем скоупам стека (снизу вверх).
    for (auto& scope : m_scopes) {
        for (auto iter = scope.begin(); iter != scope.end(); ++iter) {
            if (!result.empty()) {
                result += ", ";
            }

            for (int pos = 0; pos < iter->second.defs.size(); pos++) {

                std::string str;
                for (auto& elem : GetMacroId(iter->second.defs[pos])) {
                    if (!str.empty()) {
                        str += " ";
                    }
                    str += elem->getText();
                    if (iter->second.defs[pos]->isCall()) {
                        str += "(";
                    }
                }
                result += iter->first + "->'" + str + "'";
                if (pos + 1 < iter->second.defs.size()) {

                    result += "; ";
                }
            }
        }
    }
    return result;
}

/*
 * < first second >
 * first != first second
 * first second == first second
 * first second ( ) == first second
 *
 * < first second ( ) >
 * first != first second ( )
 * first second != first second ( ) <- Exception
 * first second ( ) == first second  ( )
 *
 * func name()
 * virtual func name()
 * override func name()
 * final func name()
 *
 * override virtual func name()
 * virtual override func name()
 * override final func name()
 * virtual final func name()
 * final override virtual func name()
 * final virtual override func name()
 *
 *
 * * func name()
 * virtual func name()
 * override func name()
 * final func name()
 *
 *
 * Классификация аннотаций Java
 * Аннотации можно классифицировать по количеству передаваемых в них параметров: без параметров, с одним параметром и с несколькими параметрами.
 * Маркерные аннотации - Маркерные аннотации не содержат никаких членов или данных. Для определения наличия аннотации можно использовать метод
 * isAnnotationPresent(). Аннотации с одним значением содержат только один атрибут, который принято называть value. Полные аннотации (из нескольких пар
 * "имя-значение". Например, Company(name = "ABC", city = "XYZ"). )
 *
 * Аннотации в TrustLang всегда содержат только один атрибут, маркертные имитируются установкой значения 1,
 * а полные аннотации не поддериватся (по крайнемй мера пока)
 *
 * Прагмы обработываются и доступны только во время компиляции,
 * а Аннотации доступна и во время компиляции и во время выполнения в виде системых?????? свойств объектов.
 *
 * Прагмы применяются для всего текущего окружения (экземпляра компилятора),
 * а аннотации только к одному создаваемому объекту (к следующей операции создания объекта/присвоения значения);
 *
 *
 *
 * @override
 * func name() { # ->   name() = {
 * };
 *
 * @override
 * \\nothrow
 * func name() { # ->   name() = {*
 * *};
 *
 *
 *
 *
 * @@ property(name, value) @@ := @@ @_ANNOTATION_SET_(@$name, @$value) @@
 *
 * @property(name, "ABC")
 * @property(city, "XYZ")
 *
 * @override -> @_ANNOTATION_SET_(override, 1)
 * @virtual  -> @_ANNOTATION_SET_(virtual, 1)  @_PRAGMA_PROP_SET_(virtual)
 * @final    -> @_ANNOTATION_SET_(final, 1)    @_PRAGMA_PROP_SET_(final)
 * @const    -> @_ANNOTATION_SET_(const, 1)    @_PRAGMA_PROP_SET_(const)
 * @data(1,2,3)    -> @_ANNOTATION_SET_(data, 1,2,3)
 * @data([1,2,3,])    -> @_ANNOTATION_SET_(data, [1,2,3,])
 * @data((1,2,3,))    -> @_ANNOTATION_SET_(data, (1,2,3,))
 *
 * @Company( name="ABC", city="XYZ" ) -> name="ABC"; city="XYZ";
 *
 * func name()
 *
 * @_ANNOTATION_IIF_()
 * @_PRAGMA_PROP_CHECK_(override, = , ::=)
 * @_PRAGMA_PROP_CHECK_(const, ^)
 * @_PRAGMA_PROP_TEST_(const, ^)
 * @_PRAGMA_PROP_TEST_(const, ^)
 *
 *
 * Запускать тесты
 * Определять тесты
 * Выполнять утверждения в тестах
 * @Test("Group", "Name", timeout = 100) {
 *
 * };
 *
 * @@ TEST_FATAL @@ ::= 1;
 * @@ TEST_NOT_FATAL @@ ::= 0;
 *
 * @@ TEST (...) @@ ::= @@ @_PRAGMA_TEST_(@$*)__;  @_PRAGMA_EXPECTED_( { ) @@
 *
 * @@ ASSERT_TRUE ( exp ) @@ ::= @@ @_PRAGMA_TEST_BOOL_(@$exp, @# @$exp, @TEST_FATAL, @_FILE_NAME_, @_FILE_LINE_) @@
 * @@ EXPECT_TRUE ( exp ) @@ ::= @@ @_PRAGMA_TEST_BOOL_(@$exp, @# @$exp, @TEST_NOT_FATAL, @_FILE_NAME_, @_FILE_LINE_) @@
 * @@ ASSERT_FALSE ( exp ) @@ ::= @@ @_PRAGMA_TEST_BOOL_(! @$exp, @# @$exp, @TEST_FATAL, @_FILE_NAME_, @_FILE_LINE_) @@
 * @@ EXPECT_FALSE ( exp ) @@ ::= @@ @_PRAGMA_TEST_BOOL_(! @$exp, @# @$exp, @TEST_NOT_FATAL, @_FILE_NAME_, @_FILE_LINE_) @@
 *
 * @@@@ TEST_FATAL @@@@;
 * @@@@ TEST_NOT_FATAL @@@@;
 *
 *
 */
size_t Macro::MatchMacro(const SequenceType& buffer, TermPtr& macro, MacroMismatch* mismatch) {
    return syntax::matchMacro(m_ctx, buffer, macro, mismatch);
}

bool Macro::IdentityMacro(const SequenceType& buffer, TermPtr& macro) {
    return syntax::identityMacro(m_ctx, buffer, macro);
}

std::string Macro::Dump(const MacroArgsType& var) {
    std::string result;
    for (auto iter = var.begin(); iter != var.end(); ++iter) {
        if (!result.empty()) {
            result += ", ";
        }
        std::string str;
        for (const auto& term : iter->second) {
            if (!str.empty()) {
                str += " ";
            }
            str += term->toString();
        }
        result += iter->first + "->'" + str + "'";
    }
    return result;
}

std::string Macro::Dump(const SequenceType& arr) {
    std::string result;
    for (const auto& term : arr) {
        if (!result.empty()) {
            result += " ";
        }
        result += term->toString();
    }
    return result;
}

size_t Macro::ExtractArgs(SequenceType& buffer, TermPtr& term, MacroArgsType& args) {
    return syntax::extractArgs(m_ctx, buffer, term, args);
}

SequenceType Macro::ExpandMacros(const TermPtr& macro, MacroArgsType& args, Parser& parser, MapperRange callRange) {
    return syntax::expandMacros(macro, args, parser, callRange);
}

std::string Macro::ExpandString(const TermPtr& macro, MacroArgsType& args) {
    return syntax::expandString(macro, args);
}

TermPtr Macro::GetMacroById(const SequenceType block) {
    return syntax::getMacroById(*this, block);
}

TermPtr Macro::GetMacro(std::vector<std::string> list) {
    return syntax::getMacro(*this, list);
}

// Рекурсивно проверяет, является ли терм (или его поддерево) контрактом:
// содержит raw-маркер @{ (TRUST_BEGIN) или ссылку на макрос, УЖЕ зарегистрированный как
// Contract (транзитивно — без хардкода имени: trust_contract → trust_pre → trust_assert...).
bool Macro::bodyHasContract(const TermPtr& t) const {
    return syntax::bodyHasContract(*this, t);
}

// Вычисляет класс макроса по его определению: m_sequence (сигнатура) и m_right (тело).
MacroKind Macro::classifyMacro(const TermPtr& macro) const {
    return syntax::classifyMacro(*this, macro);
}

MacroKind Macro::macroKind(std::string_view name) const {
    return syntax::macroKind(*this, name);
}

bool Macro::isNoParenMacro(std::string_view name) const {
    return syntax::isNoParenMacro(*this, name);
}

bool Macro::isContractMacro(std::string_view name) const {
    return syntax::isContractMacro(*this, name);
}

std::unordered_map<std::string, MacroKind> Macro::macroKinds() const {
    return syntax::macroKinds(*this);
}

ExpandMacroResult ExpandTermMacro(Parser& parser) {

    if (parser.m_macro) {

        // `%name`/`%a::b` — нативная привязка: имя после префиксного `%` (и вся цепочка `::`)
        // защищено от макроподстановки. Для бинарного модуля `a % b` защита не срабатывает
        // (предыдущий токен перед `%` — завершение операнда). Проверка ДО поиска макроса:
        // режим защиты должен продолжаться и при отсутствии макроса с таким именем.
        if (parser.consumeMacroProtection(parser.m_macro_analisys_buff[0])) {
            return ExpandMacroResult::Break;
        }

        // Квалифицированное имя `a::b` (разрешение области видимости) — НЕ макрокандидат: макрос
        // сопоставляется только с НЕквалифицированным именем. Так `std::swap` остаётся обращением
        // через `::` (вызов функции), а bare `swap(a, b)` раскрывается макросом `swap`.
        if (parser.m_prev_emitted == TermID::NAMESPACE) {
            return ExpandMacroResult::Break;
        }

        // Макрос должне начинаться всегда с термина
        if (!(parser.m_macro_analisys_buff[0]->getTermID() == TermID::MACRO || parser.m_macro_analisys_buff[0]->getTermID() == TermID::NAME)) {
            return ExpandMacroResult::Break;
        }

        TermPtr macro_done = nullptr;

        // Список макросов, один из которых может соответствовать текущему буферу (по первому термину буфера)
        SequenceType* macro_list = parser.m_macro->FindMacroList(parser.m_macro->toMacroHash(parser.m_macro_analisys_buff[0]));

        if (!macro_list) {
            return ExpandMacroResult::Break;
        }

        macro_done.reset();
        size_t macro_best = 0;
        // Перебрать все макросы группы (общий первый терм) и выбрать самый длинный
        // (longest-match по числу потреблённых термов буфера). Совпадение короткого макроса
        // (только первый терм) не отбрасывает более специфичный макрос той же группы.
        for (auto iter = macro_list->begin(); iter != macro_list->end(); ++iter) {

            const size_t matched = parser.m_macro->MatchMacro(parser.m_macro_analisys_buff, *iter);
            if (matched == 0) {
                continue;
            }

            if (matched > macro_best) {
                macro_done = *iter;
                macro_best = matched;
            } else if (matched == macro_best && *iter != macro_done) {
                // Два РАЗНЫХ макроса группы потребляют одинаковое число термов - настоящая
                // неоднозначность выбора (не путать с разными арностями одной группы).
                parser.m_ctx.diag().reportError(trust::syntax::ErrorId::MacroDuplication, macro_done->m_mapperRange, macro_done->toString(),
                                                (*iter)->toString());
            }
        }

        DEBUG_ASSERT(macro_list);

        if (macro_done) {
            // Блок интерфейса файла: раскрытие макросов запрещено (интерфейс обязан быть
            // независим от импортёра). Проверка не зависит от `@`/`keywords`: bare-вызов
            // (`true`, `match`, …) ловится так же, как `@name`.
            if (parser.forbidFileInterfaceMacro(parser.m_macro_analisys_buff[0])) {
                return ExpandMacroResult::Break;
            }
            // -Wsigil: макрос вызван БЕЗ '@' (bare NAME) и не подавлен флагом "keywords".
            // Подавление одностороннее: имя в keywords как запись без ведущего '@' супрессит
            // warning; запись с '@' супресс не даёт. Диагностика и fixit «добавить @».
            {
                const auto& call0 = parser.m_macro_analisys_buff[0];
                if (call0 && call0->getTermID() == TermID::NAME && !isKeywordSigilSuppressed(parser.m_ctx, call0->getText())) {
                    if (const std::optional<Severity> sev = sigilSeverity(parser.m_ctx.opts()); sev.has_value()) {
                        auto* entry =
                            parser.m_ctx.diag().report(*sev, call0->m_mapperRange, diag::DiagId::NoSigil, "macro '{}' is missing '@' sigil", call0->getText());
                        if (entry != nullptr && !call0->m_mapperRange.isInvalid()) {
                            parser.m_ctx.diag().fixit(entry, call0->m_mapperRange, "@" + std::string(call0->getText()));
                        }
                    }
                }
            }
            // Защита от бесконечной рекурсии при раскрытии макросов:
            // - kMacroNestingLimit   - глубина вложенности в одной цепочке раскрытий (вложенная рекурсия);
            // - kMacroExpansionLimit - суммарное число раскрытий в текущем операторе (самовоспроизведение
            //   через границы чтений парсера, когда глубина не копится).
            // Обе ошибки - Severity::Error (мягкие, как прочие ошибки программы): макрос дальше НЕ раскрываем
            // (return Break - иначе бесконечный цикл), разбор продолжается на оставшихся токенах (bison
            // error-recovery). Отчёт - один раз за оператор (m_macro_recursion_reported). Локация - call site
            // текущего раскрытия, имя макроса - первый терм сигнатуры (а не определение в DSL).
            const auto& call0 = parser.m_macro_analisys_buff[0];
            const std::string mname = (!macro_done->m_sequence.empty()) ? std::string(macro_done->m_sequence.front()->getText()) : macro_done->toString();
            if (parser.m_macro_depth >= kMacroNestingLimit && !parser.m_macro_recursion_reported) {
                parser.m_macro_recursion_reported = true;
                parser.m_ctx.diag().reportError(trust::syntax::ErrorId::MacroRecursive, call0->m_mapperRange, mname);
                return ExpandMacroResult::Break;
            }
            if (++parser.m_macro_expansion_total >= kMacroExpansionLimit) {
                if (!parser.m_macro_recursion_reported) {
                    parser.m_macro_recursion_reported = true;
                    parser.m_ctx.diag().reportError(trust::syntax::ErrorId::MacroRecursion, call0->m_mapperRange, mname);
                }
                return ExpandMacroResult::Break;
            }

            // Новое дерево раскрытия макроса - сброс кэша гигиенических имён
            if (parser.m_macro_depth == 0) {
                parser.pragma().clearHygienicNames();
            }

            parser.m_macro_depth++;

            DEBUG_ASSERT(parser.m_macro_analisys_buff.size() >= macro_done->m_sequence.size());
            DEBUG_ASSERT(macro_done->m_right);

            MacroArgsType macro_args;
            size_t size_remove = parser.m_macro->ExtractArgs(parser.m_macro_analisys_buff, macro_done, macro_args);

            DEBUG_ASSERT(size_remove >= 1 && size_remove <= parser.m_macro_analisys_buff.size());

            // Диапазон вызова макроса: от начала первого токена до конца последнего
            // потреблённого токена (индекс size_remove-1). Токен на индексе size_remove
            // уже НЕ входит в вызов - использовать его нельзя (для операторных макросов
            // $... он может выйти за границы буфера).
            const auto& last_call_term = parser.m_macro_analisys_buff[size_remove - 1];

            // Диапазон определения макроса: от начала имени (m_sequence) до конца тела -
            // при переходе по ссылке выделяется весь макрос, а не только его тело.
            MapperRange def_range;
            if (macro_done->m_right->getTermID() == TermID::MACRO_SEQ && !macro_done->m_right->m_sequence.empty()) {
                def_range.end = macro_done->m_right->m_sequence.back()->m_mapperRange.end;
            } else {
                def_range.end = macro_done->m_right->m_mapperRange.end;
            }
            // Начало - открывающий маркер `@@` определения макроса (сам терм macro_done),
            // но только если он в том же файле, что и конец тела (иначе кросс-файловый range → EXPECT).
            if (!macro_done->m_mapperRange.begin.isInvalid() && macro_done->m_mapperRange.begin.fileIdx() == def_range.end.fileIdx()) {
                def_range.begin = macro_done->m_mapperRange.begin;
            } else if (!macro_done->m_sequence.empty() && !macro_done->m_sequence.front()->m_mapperRange.begin.isInvalid() &&
                       macro_done->m_sequence.front()->m_mapperRange.begin.fileIdx() == def_range.end.fileIdx()) {
                def_range.begin = macro_done->m_sequence.front()->m_mapperRange.begin;
            } else if (macro_done->m_right->getTermID() == TermID::MACRO_SEQ && !macro_done->m_right->m_sequence.empty()) {
                def_range.begin = macro_done->m_right->m_sequence.front()->m_mapperRange.begin;
            } else {
                def_range.begin = macro_done->m_right->m_mapperRange.begin;
            }

            // Реальный range замещаемого фрагмента (вызова макроса). Только первый и последний
            // вставляемые токены раскрытого тела получают его location (место использования в
            // исходнике); промежуточные токены шаблона DSL-определения получают invalid range,
            // чтобы не порождать ни коллизий source-map (несколько узлов с одним call_range),
            // ни диапазонов begin > end / кросс-файловых (EXPECT b<=e при комбинации range).
            MapperRange call_range{};
            bool callRangeValid = false;
            {
                const auto& b0r = parser.m_macro_analisys_buff.front()->m_mapperRange;
                const auto& lcr = last_call_term->m_mapperRange;
                if (!b0r.begin.isInvalid() && !lcr.end.isInvalid() && b0r.begin.fileIdx() == lcr.end.fileIdx() && b0r.begin <= lcr.end) {
                    call_range = MapperRange{b0r.begin, lcr.end};
                    callRangeValid = true;
                }
            }

            // Токен уже лежит внутри call_range (реальный пользовательский аргумент макроса,
            // подставленный в тело) → сохраняем его точную позицию для диагностики.
            auto in_call_range = [&](const trust::TermPtr& t) -> bool {
                if (!t || !callRangeValid) {
                    return false;
                }
                if (t->m_mapperRange.begin.isInvalid() || t->m_mapperRange.end.isInvalid()) {
                    return false;
                }
                return t->m_mapperRange.begin.fileIdx() == call_range.begin.fileIdx() && t->m_mapperRange.begin >= call_range.begin &&
                       t->m_mapperRange.end <= call_range.end;
            };

            // Диапазоны токенов раскрытого тела: первый и последний вставляемые токены получают
            // range вызова; реальные пользовательские аргументы (in_call_range) СОХРАНЯЮТ свою
            // исходную позицию ([diag.expansion-provenance]: диагностика внутри аргумента несёт место использования);
            // остальные токены шаблона DSL-определения — invalid (не регистрируются в source-map).
            // Диапазон transfer-оператора (`%| ... |%`) строится от TRANSFER_BEGIN: именно он
            // становится range-носителем JumpStmt. Без call_range клик по `return`/`throw`
            // остаётся без source-map mapping (keyword-макрос раскрывается в несколько токенов).
            auto isTransferCarrier = [](const TermPtr& t) {
                return t && (t->getTermID() == TermID::TRANSFER_BEGIN || t->getTermID() == TermID::TRANSFER_RETHROW ||
                             t->getTermID() == TermID::TRANSFER_BREAK || t->getTermID() == TermID::TRANSFER_CONTINUE);
            };
            auto assign_call_site_ranges = [&](SequenceType& block) {
                const size_t n = block.size();
                for (size_t i = 0; i < n; ++i) {
                    auto& t = block[i];
                    if (!t) {
                        continue;
                    }
                    if (in_call_range(t)) {
                        continue; // пользовательский аргумент — сохраняем точную позицию сайта вызова
                    }
                    if (callRangeValid && (i == 0 || i == n - 1 || isTransferCarrier(t))) {
                        t->m_mapperRange = call_range;
                    } else {
                        t->m_mapperRange = {};
                    }
                }
            };

            if (callRangeValid) {
                parser.m_ctx.source().addMacroMapping(call_range, {def_range.begin, def_range.end});
            }

            // Сохраняем m_docs токена-вызова (напр. `func`) ДО erase: после раскрытия вложенного
            // макроса перенесём их на первый термин раскрытия, чтобы документирующий комментарий
            // макроса (`## expanded macro ...`) дошёл до итогового терма-объявления.
            std::vector<TermPtr> callDocs;
            if (!parser.m_macro_analisys_buff.empty()) {
                const auto& call0 = parser.m_macro_analisys_buff[0];
                if (call0 && !call0->m_docs.empty()) {
                    callDocs = call0->m_docs;
                }
            }

            parser.m_macro_analisys_buff.erase(parser.m_macro_analisys_buff.begin(), parser.m_macro_analisys_buff.begin() + size_remove);

            // Цепочка раскрытия ([diag.expansion-provenance]) — не RAII-стек: диагностики тела выдаются после раскрытия, а пара
            // `use → definition` (`addMacroMapping`) читается в DiagnosticEngine::emitUser().

            SequenceType macro_block;
            if (macro_done->m_right->getTermID() == TermID::MACRO_STR) {
                auto expanded_str = parser.m_macro->ExpandString(macro_done, macro_args);
                macro_block = Scanner::ParseLexem(parser.lexer->m_ctx, expanded_str);
            } else {
                DEBUG_ASSERT(macro_done->m_right);
                macro_block = parser.m_macro->ExpandMacros(macro_done, macro_args, parser, call_range);
            }

            // Переносим m_docs токена-вызова на первый термин раскрытия (цепочка вложенных
            // макросов: @primeFn -> func -> терм-объявление). Если в раскрытии есть оператор
            // присваивания `:=` (CREATE_NAME) или `=` (ASSIGN), m_docs кладём на него: в правиле
            // assign_seq результат = сам оператор (`:=`), поэтому док дойдёт до терма-объявления;
            // иначе - на первый термин.
            if (!callDocs.empty() && !macro_block.empty()) {
                TermPtr dst = nullptr;
                for (const auto& t : macro_block) {
                    if (t && (t->getTermID() == TermID::CREATE_NAME || t->getTermID() == TermID::ASSIGN)) {
                        dst = t;
                        break;
                    }
                }
                if (!dst) {
                    dst = macro_block.front();
                }
                if (dst) {
                    for (const auto& d : callDocs) {
                        dst->m_docs.push_back(d);
                    }
                }
            }

            // Многострочный макрос (раскрытое тело содержит ';'): только первый и последний
            // вставляемые токены получают range вызова, промежуточные - invalid (не регистрируются
            // в source-map), чтобы исключить коллизии между несколькими узлами/операторами, и
            // вокруг тела добавляются документирующие комментарии-границы. Одиночный (однострочный)
            // макрос порождает один узел - коллизий нет, поэтому всем вставленным токенам оставляем
            // range вызова, не ломая source-map одиночных вызовов (напр. print).
            const bool multiline =
                std::any_of(macro_block.begin(), macro_block.end(), [](const TermPtr& t) { return t && t->getTermID() == TermID::SEMICOLON; });
            if (multiline) {
                assign_call_site_ranges(macro_block);
            } else {
                for (auto& t : macro_block) {
                    if (t && !in_call_range(t)) {
                        t->m_mapperRange = call_range;
                    }
                }
            }

            // Документирующий комментарий многострочного макроса: присоединяем его к ПЕРВОМУ термину
            // раскрытия через m_docs (без вставки отдельного Document-узла - отдельный узел перед
            // телом разрывал связь предшествующего атрибута `@[ stack_check @]` с функцией).
            // term_to_ast превратит m_docs объявляющего термина в AstNodeBase::documentation.
            // Текст: описание макроса (если есть) + `## expanded macro '<имя>' defined at <файл>:<строка>`
            // (локация определения макроса - def_range). Перенос m_docs через вложенные макросы
            // (func) реализован в expandMacros/parser (см. макрос `func` в dsl).
            if (multiline && !macro_block.empty()) {
                std::string desc;
                if (!macro_done->m_sequence.empty() && !macro_done->m_sequence.front()->m_docs.empty()) {
                    for (const auto& d : macro_done->m_sequence.front()->m_docs) {
                        desc += std::string(d->getText());
                    }
                } else {
                    for (const auto& d : macro_done->m_docs) {
                        desc += std::string(d->getText());
                    }
                }
                const SourceLocation loc = sourceLocation(parser.m_ctx.source(), def_range);
                std::string text;
                if (!desc.empty()) {
                    text += desc;
                    text += "\n";
                }
                text += "## expanded macro '" + mname + "' defined at ";
                text += loc.file.empty() ? "?" : (loc.file + ":" + std::to_string(loc.line));
                const TermPtr doc = Term::Create(TermID::DOCUMENT, std::move(text), def_range, parser::token_type::DOCUMENT);
                macro_block.front()->m_docs.push_back(doc);
            }

            parser.m_macro_analisys_buff.insert(parser.m_macro_analisys_buff.begin(), macro_block.begin(), macro_block.end());

            parser.m_macro_depth--;

            return ExpandMacroResult::Continue;

        } else {
            // Имя макроса присутствует в группе, но ни один шаблон не сопоставился с вызовом.
            // Находим «ближайший» кандидат (максимум совпавших термов сигнатуры до провала),
            // чтобы дать конкретную причину рассинхрона + список всех доступных паттернов.
            // Это ВСЕГДА диагностика макропроцессора (а не анализатора).
            MacroMismatch best;
            TermPtr bestMacro;
            for (auto iter = macro_list->begin(); iter != macro_list->end(); ++iter) {
                MacroMismatch mm;
                if (parser.m_macro->MatchMacro(parser.m_macro_analisys_buff, *iter, &mm) != 0) {
                    continue; // совпал - в эту ветку попадать не должен
                }
                if (!bestMacro || mm.matched_terms > best.matched_terms) {
                    best = mm;
                    bestMacro = *iter;
                }
            }

            const std::string call_name = parser.m_macro_analisys_buff[0]->toString();
            if (call_name == "case" || call_name == "default") {
                // Ветви `switch` — единая адресная диагностика braced-формы вместо каскада
                // «macro does not match any pattern» на каждую ветвь.
                parser.m_ctx.diag().reportError(trust::syntax::ErrorId::SwitchBranchSyntax, parser.m_macro_analisys_buff[0]->m_mapperRange);
                return ExpandMacroResult::Break;
            }
            const std::string exp_str = (best.expected.empty() || best.expected == "@@") ? "end of pattern" : "'" + best.expected + "'";
            const std::string found_str = (best.found.empty() || best.found.rfind("@@", 0) == 0) ? "end of input" : "'" + best.found + "'";
            std::string msg = "macro '" + call_name +
                              "' does not match any pattern.\n"
                              "Closest pattern: expected " +
                              exp_str + " but found " + found_str +
                              ".\n"
                              "The following macro mapping are available:\n" +
                              parser.m_macro->GetMacroMaping(parser.m_macro->toMacroHash(parser.m_macro_analisys_buff[0]), "\n");
            auto* entry = parser.m_ctx.diag().reportError(trust::syntax::ErrorId::MacroError, parser.m_macro_analisys_buff[0]->m_mapperRange, msg);

            // Fix-it: если рассинхрон на реальном токене буфера и ожидаемый терм - простой литерал
            // (не шаблон/EOF-маркер), предлагаем заменить найденный токен на ожидаемый.
            if (entry && bestMacro && best.buffer_pos < parser.m_macro_analisys_buff.size()) {
                const std::string& exp = best.expected;
                const bool literal = !exp.empty() && exp != "@@" && exp.find('$') == std::string::npos && exp.find('(') == std::string::npos &&
                                     !best.found.empty() && best.found.rfind("@@", 0) != 0;
                if (literal) {
                    parser.m_ctx.diag().fixit(entry, parser.m_macro_analisys_buff[best.buffer_pos]->m_mapperRange, exp);
                }
            }
        }
    }
    return ExpandMacroResult::Break;
}

} // namespace trust
