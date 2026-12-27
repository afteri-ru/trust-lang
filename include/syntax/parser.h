#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <type_traits>
#include <vector>

namespace trust {
class AstNodeBase;
using AstNodePtr = std::shared_ptr<AstNodeBase>;
} // namespace trust

#include "syntax/parser/parser_error.hpp"
#include "syntax/term/term_types.h"
#include "syntax/parser_services.hpp"

#include "syntax/predef_macro.hpp"
#include "syntax/util/diag.hpp"
#include "syntax/macro/pragma_evaluator.hpp"

#include "syntax/util/warning_push.h"
#include "parser.yy.h"
#include "syntax/util/warning_pop.h"

namespace trust {

// Лимиты раскрытия макросов (защита от бесконечной рекурсии):
// - kMacroNestingLimit   - максимальная ГЛУБИНА вложенности в одной цепочке раскрытий;
// - kMacroExpansionLimit - максимальное СУММАРНОЕ число раскрытий в пределах одного оператора
//   (ловит самовоспроизведение макроса через границы чтений парсера, когда глубина не копится).
inline constexpr std::size_t kMacroNestingLimit = 100;
inline constexpr std::size_t kMacroExpansionLimit = 1000;

enum class ExpandMacroResult : uint8_t {
    Continue,
    Break,
    Goto,
};
ExpandMacroResult ExpandTermMacro(Parser& parser);

/** Последние токены, реально потреблённые bison, для позиции синтаксической ошибки.
 *  Лексер читает токены упреждающе в m_macro_analisys_buff (до ';'), поэтому flex-курсор
 *  в момент error() «убегает» вперёд и непригоден; надёжная позиция - здесь, у токенов,
 *  реально отданных bison через GetNextToken. */
struct RecentTokens {
    trust::MapperRange cur{};  ///< последний отданный bison токен (текущий lookahead)
    trust::MapperRange prev{}; ///< предыдущий (последний корректно сдвинутый)
    TermPtr curTerm;           ///< сам последний токен (текст/вид — без чтения исходника)
    TermPtr prevTerm;          ///< предыдущий токен (единый владелец «предыдущий токен»)

    void set(trust::MapperRange r) noexcept {
        prev = cur;
        cur = r;
        prevTerm = curTerm;
        curTerm = nullptr;
    }
    /// Записать реально потреблённый bison токен (диапазон + сам терм).
    void set(const TermPtr& t) noexcept;
    void setEndOfLast() noexcept { set(trust::MapperRange(cur.end, cur.end)); }
    void reset() noexcept {
        cur = {};
        prev = {};
        curTerm.reset();
        prevTerm.reset();
    }

    /** Диапазон синтаксической ошибки (реализация - в src/syntax/parser/parser.cpp). */
    trust::MapperRange syntaxErrorRange(const trust::ParserServices& ctx) const;
};

/** The Driver class brings together all components. It creates an instance of
 * the Parser and Scanner classes and connects them. Then the input stream is
 * fed into the scanner object and the parser gets it's token
 * sequence. Furthermore the driver object is available in the grammar rules as
 * a parameter. Therefore the driver class contains a reference to the
 * structure into which the parsed data is saved. */
class Parser {
  public:
    Parser(trust::ParserServices ctx, PostLexerType* postlex = nullptr, bool pragma_enable = true, bool macro_expand = true);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    Parser(Ctx& ctx, PostLexerType* postlex = nullptr, bool pragma_enable = true, bool macro_expand = true)
    : Parser(trust::makeParserServices(ctx), postlex, pragma_enable, macro_expand) {}

    virtual ~Parser() {}

    /// Реестр предопределённых макросов (@_..._) и их раскрытие.
    syntax::PredefMacroResolver& predef() { return m_predef; }
    const syntax::PredefMacroResolver& predef() const { return m_predef; }
    /// Обработчик прагм (@_PRAGMA_*, @_OPTION_*, @_HYGIENIC_).
    syntax::PragmaEvaluator& pragma() { return m_pragma; }
    const syntax::PragmaEvaluator& pragma() const { return m_pragma; }

    // To demonstrate pure handling of parse errors, instead of
    // simply dumping them on the standard error output, we will pass
    // them to the driver using the following two member functions.

    /** General error handling. This can be modified to output the error
     * e.g. to a dialog box. */
    void error(const std::string& m);

    /// Структурный отчёт о синтаксической ошибке (bison `parse.error custom` — `report_syntax_error`).
    /// Единая точка выбора диагностики по ТОКЕНАМ (lookahead + множество ожидаемых), без разбора
    /// текста сообщения bison.
    void reportSyntaxError(const trust::parser::context& yyctx);

    /// Диагностика сравнения типизированного литерала без скобок (`1:Bool < 5`): в value-пути
    /// `:Type<` открывает шаблон (t_tmpl_core), поэтому сравнение требует скобок `(1:Bool) < 5`.
    /// Эмитит Error с fixit, оборачивающим литерал в скобки. Вызывается из recovery-правила.
    void reportTypedLiteralCompareNeedsParens(const TermPtr& literal, const TermPtr& type);

    /** Pointer to the current lexer instance, this is used to connect the
     * parser to the scanner. It is used in the yylex macro. */
    class Scanner* lexer;

    /** Reference to the calculator context filled during parsing of the
     * expressions. */

    void AstAddTerm(TermPtr val);

    /// Контекст, с которым работает парсер (макросы, source, опции).
    const trust::ParserServices& context() const { return m_ctx; }

    /// Коллбек: сырой терм, прочитанный из лексера (до раскрытия макроса), в порядке обработки.
    /// Вызывается в GetNextToken для КАЖДОГО raw-токена (включая токены макроопределений,
    /// буферные и т.п.) — парсер продолжает работать как обычно, событие лишь передаётся
    /// внешнему потребителю (напр. форматтеру) для раскладки.
    std::function<void(const Term&)> on_token;

    TermPtr GetAst();

    /// Привязка хвостового дока (`///<`/`##<`) к предыдущему оператору: объявление получает док в
    /// `m_docs`, иначе док становится sibling-узлом после оператора. Док обязан начинаться на строке
    /// документируемого оператора, иначе — диагностика `syntax::DiagId::TrailingDocLine`.
    TermPtr attachTrailingDoc(TermPtr seq, TermPtr docs);

    /// Раскрытие/регистрация макроса на границе оператора (действия грамматики).
    TermPtr processMacro(TermPtr term);

    /// Установить вид терма (единая точка смены TermID в действиях грамматики).
    TermPtr setTermKind(TermPtr term, TermID kind);
    /// Блок с телом: begin получает вид kind, sequence вкладывается в него (AppendBlock; пустая
    /// последовательность -> block без тела). Нужен для { }, try_* и match-блоков.
    TermPtr makeBlock(TermPtr begin, TermPtr sequence, TermID kind);

    /// Тело класса/record/native-класса: голова получает вид CLASS и список членов.
    /// classProps == nullptr — пустое тело `{ }`. Единая точка для class_def/class_type_def/native_class_fwd.
    TermPtr makeClassBody(TermPtr head, TermPtr classProps);

    /// Нормализованный маркер области имён (`name::`): текст = `<prefix> + "::"`, диапазон — до `::`.
    TermPtr makeNamespaceMarker(TermPtr prefix, TermPtr namespaceToken);

    /// Пустая SEQUENCE в диапазоне последней синтаксической ошибки (восстановление после ошибки).
    TermPtr makeEmptySequenceAtLastError();

    /// true — текущая позиция разбора находится непосредственно в списке членов класса/record
    /// (не во вложенном блоке метода/выражения).
    [[nodiscard]] bool inClassMemberList() const noexcept;

    /// Хвостовой док + следующий оператор: док привязывается к предыдущему, оператор добавляется в sequence.
    TermPtr appendTrailingDocStmt(TermPtr seq, TermPtr docs, TermPtr stmt);

    /// Привязка ведущего дока (`doc_list expression`): объявление получает док в `m_docs`,
    /// иначе возвращается bundle-sibling. Метод (не свободная функция): действия грамматики
    /// вызывают его через driver.
    TermPtr attachLeadingDoc(TermPtr docs, TermPtr stmt);
    /// SEQUENCE из доков + опционального оператора (диапазон [первый док, stmt/последний док]).
    TermPtr makeDocBundle(TermPtr docs, TermPtr stmt);
    /// Создать `ASSIGN`-терм (`=`) с диапазоном [lhs.begin, rhs.end] и операндами.
    TermPtr makeAssign(TermPtr lhs, TermPtr rhs);
    /// Терм-оператор с операндами: op.AppendLeft(left) + op.AppendRight(right) (единая точка сборки).
    TermPtr makeBinaryTerm(TermPtr op, TermPtr left, TermPtr right);
    /// Перенести атрибуты `attr` на `term` и вернуть `term` (единая точка prefix-merge).
    TermPtr withAttrs(TermPtr term, const TermPtr& attr);
    /// Optional-объявление: маркер `?` + необязательный тип; диапазон — до конца типа/маркера.
    TermPtr applyOptional(TermPtr name, const TermPtr& marker, const TermPtr& type);
    /// Квалифицированное имя: `part` сцепляется с `ns` и `prefix` цепочкой AppendLeft.
    TermPtr joinQualified(TermPtr prefix, TermPtr ns, TermPtr part);
    /// Накопить объявление init-условия: prefix == nullptr — создать SEQUENCE-контейнер,
    /// иначе добавить объявление в существующий. Диапазон — до разделителя `;`.
    TermPtr makeCondPrefix(TermPtr prefix, TermPtr decl, TermPtr separator);
    /// Собрать init-условие: объявления prefix (m_sequence) + финальное условие cond (m_left)
    /// в один AST-only терм `INIT_COND`; конвертер распаковывает его в поля AST.
    TermPtr makeCondSeq(TermPtr prefix, TermPtr cond);
    /// Привязка trust-контрактов (trust_pre/trust_post/@{}), собранных trust_cond_seq, к терму-имени
    /// объявления (m_sequence). conds == nullptr — контрактов нет.
    void appendTrustConds(TermPtr name, TermPtr conds);
    /// Набор типов из ОДНОГО головного члена, введённого связкой: `~~V` / `<~V` / `:V` (sign — токен
    /// связки; nullptr — обычный `+`). Член = ARGUMENT{ m_left=связка, m_type=тип }.
    TermPtr createTypeSet(TermPtr sign, TermPtr type);
    /// Добавить члена набора типов (`+`/`-`/`~~`/`<~` тип): член = ARGUMENT{ m_left=знак, m_type=тип }.
    TermPtr appendTypeSetMember(TermPtr set, TermPtr sign, TermPtr type);
    /// Добавить в набор типов члена из одно-членного набора (`type_set_tail`): знак и тип берутся из него.
    TermPtr appendTypeSetMemberSet(TermPtr set, const TermPtr& memberSet);
    /// ГРУППА-КОНЪЮНКЦИЯ `op (X, Y, …)` — терм-набор с маркером `m_isConjunctGroup`: члены суть
    /// КОНЪЮНКТЫ одной ветки (обязан предоставить ВСЕ). Создать по первому элементу.
    TermPtr createConjunctGroup(TermPtr firstElem);
    /// Добавить элемент-конъюнкт в группу (`conjoin_elems COMMA conjoin_elem`).
    TermPtr appendConjunct(TermPtr group, TermPtr elem);
    /// Проставить связку-ОПЕРАТОР (`~`/`~~`/`<~`/`<~~`) всем конъюнктам группы (родительская
    /// продукция знает связку; группа строится до неё). m_left каждого члена = связка.
    void setConjunctSign(TermPtr group, TermPtr sign);

    /// Оператор match: `[value] OP { ... }`. `OP` — обычный оператор сравнения/проверки
    /// (`==`, `===`, `~`, `~~`, `~~~`, см. utils/operator_spelling.hpp); иные глифы получают
    /// явную диагностику (интерфейсный match ждёт метаданных рантайм-типа).
    /// Возвращает MATCHING-терм: m_left=значение, m_right=тело; текст = глиф оператора.
    TermPtr makeMatchOperator(TermPtr op, TermPtr value, TermPtr body, TermPtr attr);

    /// Нормализовать синтаксический маркер `?` (`marker` — терм токена OPTIONAL) в builtin-атрибут
    /// `optional` на терме объявления. Диапазон атрибута — диапазон `?` (диагностика/фикс-ит).
    void appendOptionalMarker(TermPtr term, const TermPtr& marker);

    /// Dot-сигил `.name` (TermID::DOTNAME) или safe-dot `?.name` (TermID::SAFE_DOTNAME) → обычное имя:
    /// текст БЕЗ ведущего сигила, диапазон без сигила (диагностики по имени указывают на имя, а не на
    /// сигил). ЕДИНСТВЕННАЯ точка снятия сигила при построении метки/поля; для объявления члена класса
    /// сигил СОХРАНЯЕТСЯ (он — маркер экземплярного члена), поэтому там терм не нормализуется.
    TermPtr dotNameAsName(const TermPtr& dotName);

    /// Перенести атрибуты `src` в начало списка атрибутов `dst` (единая точка prefix-merge).
    void mergeAttrs(TermPtr dst, const TermPtr& src);

    /// Пометить терм корнем типа (`TYPE`), не перезаписывая вид операторного корня
    /// (`&`, `*`, набор типов).
    void markTypeRoot(TermPtr term);

    /// Диапазон последней синтаксической ошибки. Используется правилами восстановления
    /// грамматики, чтобы представить пропущенный фрагмент пустым SEQUENCE-термом с корректным
    /// диапазоном (диагностика уже выдана в error()).
    [[nodiscard]] MapperRange lastSyntaxErrorRange() const noexcept { return m_lastSyntaxErrorRange.value_or(MapperRange{}); }

    /// Достигнут ли настроенный лимит ошибок DiagnosticEngine (правила восстановления
    /// делают YYABORT). Лимит и итоговое сообщение принадлежат DiagnosticEngine.
    [[nodiscard]] bool syntaxErrorLimitReached() const;

    SequenceType m_macro_analisys_buff; ///< Последовательность лексем для анализа на наличие макросов

    /// Последние токены, реально потреблённые bison - единственный источник позиции
    /// синтаксической ошибки (flex-курсор при упреждающей буферизации GetNextToken
    /// «убегает» вперёд и для позиции ошибки непригоден).
    RecentTokens m_recent;

    /// Начало текущего выражения/операнда — первый токен после границы (`;`/`{`/`}`/`(`/`,`/`=`/`:=`).
    /// Нужно для корректного fix-it составного битового присваивания (`a |= b` → `a = a .|. b`):
    /// текст LHS берётся из источника между этим началом и оператором.
    MapperLocation m_expr_begin{};

    bool m_no_macro;
    bool m_enable_pragma;
    bool m_expand_module = false; ///< Разрешает загрузку модулей при парсинге

    /// Признак нахождения внутри скобок атрибута `@[ ... @]` (между ATTRIBUTE и ATTR_COMPLETE).
    /// Внутри атрибута макро-имена НЕ раскрываются: содержимое атрибута - имя атрибута и
    /// параметры-литералы (не код). Это нужно, чтобы имя встроенного атрибута, совпадающее
    /// с именем keyword-макроса (напр. func_const), не раскрывалось (иначе бесконечная рекурсия).
    /// Явный `@`-макрос внутри атрибута - ошибка (см. parser.cpp GetNextToken).
    bool m_in_attr = false;

    /// Стек видов открытых `{`-скобок (true — тело класса/record): нужен, чтобы отличить
    /// список членов класса/record от вложенных блоков методов/выражений (контекст fix-it).
    std::vector<bool> m_braceIsClassBody;
    /// Следующий `{` открывает тело класса/record (ставится по маркеру `:Class`/`:Struct`/нативного класса).
    bool m_pendingClassBody = false;
    /// Строка исходника, на которой каскадные syntax-ошибки подавляются после корневой
    /// диагностики имени макроса; 0 — подавления нет.
    std::size_t m_suppressErrorLine = 0;

    /// Глубина раскрытия макросов (защита от бесконечной рекурсии)
    size_t m_macro_depth = 0;

    /// Блок интерфейса файла (`\path { … };`): раскрытие макросов модуля запрещено — скопы макросов
    /// наследуются от импортёра, и публичный API файла зависел бы от того, кто его импортирует.
    /// Допустимы макросы базового скоупа (он неизменяем из файлов, `Macro::isDslScopeGroup`) и
    /// предопределённые. Флаг ставит загрузчик (начало блока), снимает грамматика по завершении
    /// первого `block`; диагностика запрещённого макроса отложена до успешного разбора блока.
    bool m_inFileInterface = false;
    /// Смещение `{` интерфейса в шкале диапазонов термов (1-based, как `Location::offset()`).
    size_t m_fileInterfaceBegin = 0;

    /// true - макровызов в интерфейсе запрещён: раскрывать нельзя. Диагностика ОТЛОЖЕНА до
    /// успешного разбора блока (см. `m_pendingInterfaceMacro`).
    bool forbidFileInterfaceMacro(const TermPtr& callTerm);

    /// Первый запрещённый макрос интерфейса: диагностика выдаётся только после успешного разбора
    /// блока (незакрытый блок — интерфейса нет, ложного запрета для макросов тела не будет).
    struct PendingInterfaceMacro {
        MapperRange range;
        std::string name;
    };
    std::optional<PendingInterfaceMacro> m_pendingInterfaceMacro;
    /// Выдать отложенную диагностику запрещённого макроса (один раз на файл).
    void reportPendingInterfaceMacro();

    /// Снимает режим интерфейса, если разобранный блок начался с его `{` (вызов из грамматики).
    /// `blockBegin` - 1-based смещение `{` из диапазона терма. Блок РАЗОБРАН — выдаём отложенную
    /// диагностику запрещённого макроса (для незакрытого блока её не будет: интерфейса нет).
    void leaveFileInterfaceIfAt(size_t blockBegin) {
        if (m_inFileInterface && blockBegin == m_fileInterfaceBegin) {
            m_inFileInterface = false;
            reportPendingInterfaceMacro();
        }
    }

    /// Суммарное число раскрытий макросов в текущем операторе (защита от самовоспроизведения
    /// через границы чтений). Сбрасывается на границе оператора (буфер анализа пуст) в GetNextToken.
    size_t m_macro_expansion_total = 0;

    /// Один раз на оператор уже выдан отчёт о рекурсивном макросе (guard в macro.cpp ExpandTermMacro),
    /// чтобы не спамить ошибкой на каждом раскрытии. Сбрасывается на границе оператора.
    bool m_macro_recursion_reported = false;

    /// Защита `%`-имени от макроподстановки: `%name` — префиксный сигил нативной привязки, а не
    /// NAME-операнд. `%` также является бинарным оператором остатка от целочисленного деления
    /// (`a % b`), поэтому слитный токен
    /// невозможен (сломал бы `a%b`); защита — по истории выданных токенов: NAME после `%`
    /// не раскрывается, если `%` стоит в ПРЕФИКСНОЙ позиции, и далее вся цепочка `%a::b` защищена.
    TermID m_prev_emitted = TermID::END;
    TermID m_prev_prev_emitted = TermID::END;
    bool m_native_name_protected = false;

    /// true — текущий NAME защищён от макроподстановки (префикс `%` или продолжение `%a::b`);
    /// метод включает/продолжает режим защиты. Вызывается макропроцессором ДО поиска макроса.
    bool consumeMacroProtection(const TermPtr& term);

    parser::token_type GetNextToken(TermPtr* yylval);
    //        TermPtr MacroEval(const TermPtr &term);

    /// Кадр ожидаемого закрывающего try-блока (из @_PRAGMA_TRY_CLOSE_): endToken - в какой
    /// токен превращается финальная '}' (TRY_ALL_END), depth - сколько
    /// вложенных '{'/'{|' открыто внутри тела (не считая сам try-begin этого кадра).
    struct PendingTryClose {
        parser::token_type endToken = parser::token_type::END;
        int depth = 0;
    };
    /// Стек ожидаемых try-закрытий (LIFO - для вложенных try через макросы). Пуст - нет ожидания.
    /// Финальная '}' (depth==0) верхнего кадра конвертируется в его endToken.
    std::vector<PendingTryClose> m_pendingTryClose;

    /// Парсит текстовый фрагмент (не файл/модуль) под указанным «фиктивным» именем
    /// источника. Имена фиктивных источников помечаются префиксом '@' (in-memory,
    /// файла на диске нет). По умолчанию "@input"; для DSL-макросов стандартной библиотеки -
    /// "@stdlib/dsl".
    TermPtr ParseText(std::string_view text, std::string_view sourceName = "@input", bool expand_module = false);

    /// Парсит из уже зарегистрированного source-файла (не создавая in-memory
    /// псевдо-источник с префиксом '@'). Используется модульным загрузчиком для
    /// главного файла/модуля, чтобы маппинги (mapStart/mapStop) привязывались к
    /// реальному файлу.
    /// `fileInterface` - разбор начинается с блока интерфейса файла: внутри блока раскрытие
    /// макросов запрещено (`m_inFileInterface`), режим снимает грамматика по завершении блока.
    TermPtr ParseWithSource(trust::MapperFile src, bool expand_module = false, std::size_t skipPrefix = 0, bool fileInterface = false);

    // Собирает термин из последовательности лексем и удаляет их из входного буфера.
    // ctx задаёт контекст, из которого наследуется Macro; macro_expand=false
    // отключает раскрытие макросов (специальные случаи: тесты, идентификаторы определений).
    static size_t ParseTerm(TermPtr& term, const SequenceType& buffer, trust::ParserServices ctx, const size_t skip = 0, bool pragma_enable = true,
                            bool macro_expand = true);
    static TermPtr ParseTerm(const char* proto, trust::ParserServices ctx, bool pragma_enable = true, bool macro_expand = true);

    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    static size_t ParseTerm(TermPtr& term, const SequenceType& buffer, Ctx& ctx, const size_t skip = 0, bool pragma_enable = true, bool macro_expand = true) {
        return ParseTerm(term, buffer, trust::makeParserServices(ctx), skip, pragma_enable, macro_expand);
    }
    template <class Ctx>
        requires(!std::is_same_v<std::remove_cvref_t<Ctx>, trust::ParserServices>)
    static TermPtr ParseTerm(const char* proto, Ctx& ctx, bool pragma_enable = true, bool macro_expand = true) {
        return ParseTerm(proto, trust::makeParserServices(ctx), pragma_enable, macro_expand);
    }

    TermPtr CheckModuleTerm(const TermPtr& term);

    static size_t SkipBrackets(const SequenceType& buffer, size_t offset);

    /// Активный пул строк прогона на время существования парсера: доки макросов/тексты разбора
    /// интернируются у владельца прогона ([pipeline.process-owner]), даже если Parser создан вне `Pipeline::run`.
    trust::StringInternerScope m_stringsScope;
    trust::ParserServices m_ctx;

    syntax::PredefMacroResolver m_predef;
    syntax::PragmaEvaluator m_pragma;

    Macro* m_macro = nullptr;
    bool m_is_lexer_complete;

    /// Диагностики из действий грамматики — через фасад Parser (политика диапазона/fix-it в одном месте).
    void reportMoveDiscardOnly(const TermPtr& rhsName);
    void reportTypeArgNoSigil(const TermPtr& name);
    void reportBitwisePrefixOperator(const TermPtr& op);
    void reportDivisionByOne(const TermPtr& lhs, const TermPtr& op, const TermPtr& rhs);
    void reportImplicitCapture(const TermPtr& marker);
    void reportReferenceCapture(const TermPtr& marker);
    void reportDirectLambdaCall(const TermPtr& lambda);

    /// Принять диапазон ошибки: дедупликация подряд идущих ошибок + сброс отложенной generic-ошибки.
    bool acceptSyntaxErrorRange(const MapperRange& r);

    /// Специализированные обработчики синтаксической ошибки (вызываются по порядку из reportSyntaxError;
    /// true — диагностика выдана и обработка прекращается).
    bool reportMacroIdentifierSyntaxError(const trust::parser::context& yyctx, const MapperRange& r);
    void reportMacroNameAsIdentifier(const MapperRange& range, std::string_view macroName, std::string_view bare);
    bool reportUnsupportedConstructSyntaxError(const trust::parser::context& yyctx, const MapperRange& r);
    bool reportTokenShapeSyntaxError(const trust::parser::context& yyctx, const MapperRange& r, const std::vector<trust::parser::symbol_kind_type>& expected);

  private:
    TermPtr m_ast;
    PostLexerType* m_postlex;

    /// Состояние восстановления после синтаксических ошибок (сбрасывается на каждый разбор).
    /// Диапазон одновременно служит ключом дедупликации подряд идущих одинаковых ошибок.
    std::optional<MapperRange> m_lastSyntaxErrorRange;

    /// Отложенный generic-разбор синтаксической ошибки. Выводится ТОЛЬКО если специфическое
    /// recovery-правило не заменит его (см. `error()` и `reportTypedLiteralCompareNeedsParens`):
    /// для `1:Bool < 5` recovery-правило `digits` эмитит TypedLiteralParen+fixit, и generic
    /// `syntax error … expecting COMMA or GT` был бы шумом. Flush — на следующем реальном токене
    /// (`GetNextToken`) или в конце разбора.
    struct PendingSyntaxError {
        MapperRange range;
        std::string message;
    };
    std::optional<PendingSyntaxError> m_pendingSyntaxError;
    /// Вывести отложенную generic-ошибку (если специфический заменитель её не погасил).
    void flushPendingSyntaxError();

    /// Сообщение generic-ошибки в формате bison (`syntax error, unexpected X[, expecting …]`),
    /// собранное из структурного контекста токенов (lookahead + ожидаемые), а не разбором строки.
    std::string buildSyntaxErrorMessage(const trust::parser::context& yyctx) const;
    /// Есть ли токен `want` среди собранного множества ожидаемых.
    static bool expectedContains(const std::vector<trust::parser::symbol_kind_type>& expected, trust::parser::symbol_kind_type want);
    /// Единая точка диагностики с fix-it: reportError + fixit (пустой fixRange/replacement — без fix-it).
    void reportSyntaxErrorWithFixit(trust::syntax::ErrorId id, const MapperRange& range, const MapperRange& fixRange, const std::string& replacement);

    /// Текст LHS составного присваивания из источника между началом выражения (`m_expr_begin`) и
    /// оператором `op`. Пусто, если диапазон непригоден. Используется fix-it `a op= b` → `a = a .op. b`.
    std::string compoundAssignLhsText(const MapperRange& op) const;

    /// Терм — объявление (для привязки ведущего/хвостового дока к самому терму).
    static bool isDeclTerm(const Term& t);
    /// Распаковка doc_list (док + его m_sequence) с сохранением порядка.
    static std::vector<TermPtr> flattenDocs(TermPtr docs);

    /// Диагностика незакрытого макроопределения на границе оператора (состояние лексера
    /// сбрасывает вызывающий: m_macro_del/m_macro_count/m_inMacroSeq/m_macro_body).
    void reportIncompleteMacro(const TermPtr& term);
    /// Конвертация финальной '}' try-блока в TRY_*_END по стеку m_pendingTryClose (см. GetNextToken).
    void applyTryCloseConversion(TermPtr& current);
    /// Вывод раскрытых токенов макроопределения в postlex-поток (формат emit-лексем).
    void emitPostLex(const TermPtr& current);
};

} // namespace trust
