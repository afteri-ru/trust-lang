// ExprEmitter: Литералы, идентификаторы/имена типов, embed/document и контекст-макросы.

#include "transpiler/emit/expr_emit.hpp"
#include "transpiler/transpiler.hpp"
#include "transpiler/emit/emit_common.hpp"
#include "ast/ast_nodes.hpp"
#include "attrs/attr_builtin.hpp"
#include "ast/ident_name.hpp"
#include "ast/kind_dispatch.hpp"
#include "ast/token_type.hpp"
#include "diag/registry.hpp"
#include "diag/base_diags.hpp"
#include "types/type_system.hpp"
#include "types/group.hpp"
#include "types/type_data.hpp"
#include "types/call.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include "types/type_id.hpp"
#include "types/names.hpp"
#include "transpiler/emit/diag.hpp"
#include "utils/strings.hpp"
#include "utils/error.hpp"

#include "transpiler/emit/expr_emit_util.hpp"
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {

// Форма целочисленного литерала источника: база и цифры без префикса/знака/разделителей.
struct IntLiteralForm {
    bool nonDecimal = false;
    int base = 10;
    std::string digits;
};

IntLiteralForm intLiteralForm(std::string_view text) {
    IntLiteralForm form;
    const std::string clean = stripDigitSeparators(text);
    std::size_t i = 0;
    if (i < clean.size() && (clean[i] == '+' || clean[i] == '-')) {
        ++i;
    }
    if (i + 1 < clean.size() && clean[i] == '0') {
        switch (clean[i + 1]) {
        case 'x':
        case 'X':
            form.nonDecimal = true;
            form.base = 16;
            i += 2;
            break;
        case 'b':
        case 'B':
            form.nonDecimal = true;
            form.base = 2;
            i += 2;
            break;
        case 'o':
        case 'O':
            form.nonDecimal = true;
            form.base = 8;
            i += 2;
            break;
        default:
            break;
        }
    }
    form.digits = i <= clean.size() ? clean.substr(i) : std::string{};
    return form;
}

} // namespace

// Литерал - всегда только текст (statement-позицию оборачивает SemicolonStmt, добавляя ';').
void ExprEmitter::visit_IntLiteral(const Literal& n) {
    const TypeReadModel& reg = m_ectx.m_services.readTypes();
    // Символическое значение перечислителя enum (рефлексия value_of): печатаем `<Enum>::<MEMBER>`
    // для C-представления (обычный C++ enum); Wrapped (нецелый тип значений) — числовой литерал ниже.
    if (n.enumValueOrigin != INVALID_TYPE_ID && !n.enumValueOriginMember.empty()) {
        const TypeId owner = reg.store().desugaredTypeId(n.enumValueOrigin);
        if (const auto* ed = reg.store().getTypeDataAs<EnumTypeData>(owner); ed != nullptr && enumRepresentationOf(*ed, reg) == EnumRepresentation::CPlain) {
            auto enumCpp = m_driver.m_names.emitTypeName(owner);
            if (!enumCpp) {
                return;
            }
            m_ectx.append(*enumCpp + "::" + utils::cppIdent(n.enumValueOriginMember));
            return;
        }
    }
    const TypeId bi = reg.store().desugaredTypeId(reg.getType(type::BigInteger));
    const TypeId rat = reg.store().desugaredTypeId(reg.getType(type::Rational));
    const TypeId tid = (n.typeState.getTypeId() != INVALID_TYPE_ID) ? reg.store().desugaredTypeId(n.typeState.getTypeId()) : INVALID_TYPE_ID;
    ParsedIntLiteral parsed;
    const bool isInt = parseIntegerLiteral(n.text(), parsed);
    const IntLiteralForm form = intLiteralForm(n.text());
    // Логический литерал (`true`/`false`/`yes`/`no`, `0 :Bool`/`1 :Bool`): `Bool` — НЕ целочисленный
    // тип (без widening/арифметики), поэтому голые `0`/`1` в C++ имеют тип `int` и ломают перегрузку
    // функций/операторов (компилятор предпочтёт int-перегрузку). Эмитим булев литерал `true`/`false`
    // (тип `bool`); значение гарантированно 0/1 (проверка `annotatedLiteralType`).
    if (tid == reg.store().desugaredTypeId(reg.getType(type::Bool))) {
        EXPECT(isInt && !parsed.negative && parsed.magnitude <= 1 && "boolean literal must be 0 or 1");
        m_ectx.append(parsed.magnitude == 1 ? "true" : "false");
        return;
    }
    // Машинно-целые (в пределах uint64) эмитим ДЕСЯТИЧНЫМ значением: устраняет `0o` (нет в C++)
    // и C++-octal-интерпретацию ведущих нулей (Trust: `010` = 10). Значение от базы не зависит.
    if (tid != bi && tid != rat) {
        EXPECT(isInt && "integer literal text must parse as an integer");
        m_ectx.append((parsed.negative ? "-" : "") + std::to_string(parsed.magnitude));
        return;
    }
    // Сверхразрядный целочисленный литерал (вне Int64) типизирован как BigInteger/Rational:
    // эмитим конструктор со строкой. Для влезающих в uint64 — десятичное представление; для
    // недесятичной формы больше uint64 — base-aware конструктор BigInteger (без префикса).
    const auto decimalText = [&]() -> std::string { return (parsed.negative ? "-" : "") + std::to_string(parsed.magnitude); };
    if (tid == bi) {
        auto cpp = m_driver.m_names.emitTypeName(bi);
        if (!cpp) {
            return; // emitTypeName уже сообщил диагностику
        }
        if (isInt && !parsed.exceedsUInt64) {
            m_ectx.append(std::format("{}(\"{}\")", *cpp, decimalText()));
        } else if (form.nonDecimal) {
            m_ectx.append(std::format("{}(\"{}\", {})", *cpp, form.digits, form.base));
        } else {
            m_ectx.append(std::format("{}(\"{}\")", *cpp, stripDigitSeparators(n.text())));
        }
        return;
    }
    auto cpp = m_driver.m_names.emitTypeName(rat);
    if (!cpp) {
        return;
    }
    if (isInt && !parsed.exceedsUInt64) {
        m_ectx.append(std::format("{}(\"{}\", \"1\")", *cpp, decimalText()));
        return;
    }
    if (form.nonDecimal) {
        auto biCpp = m_driver.m_names.emitTypeName(bi);
        if (!biCpp) {
            return;
        }
        m_ectx.append(std::format("{}({}(\"{}\", {}))", *cpp, *biCpp, form.digits, form.base));
        return;
    }
    m_ectx.append(std::format("{}(\"{}\", \"1\")", *cpp, stripDigitSeparators(n.text())));
}

void ExprEmitter::visit_RationalLiteral(const Literal& n) {
    // Рациональный литерал `num\den` создаётся непосредственно из строки: эмитим
    // `trust::Rational("num\den")` - парсинг `num\den` выполняет однострочный конструктор
    // Rational. В C++-строковом литерале обратная косая экранируется (`\` → `\\`).
    // Инклуд Rational-типа записывается через emitTypeName (единая точка сбора).
    std::optional<std::string> cpp;
    if (n.typeState.getTypeId() != INVALID_TYPE_ID) {
        cpp = m_driver.m_names.emitTypeName(n.typeState);
    } else if (auto rid = m_ectx.m_services.readTypes().findType(type::Rational)) {
        cpp = m_driver.m_names.emitTypeName(*rid);
    }
    if (!cpp) {
        return; // emitTypeName уже сообщил диагностику
    }
    const std::string_view t = n.text();
    std::string escaped;
    escaped.reserve(t.size() * 2);
    for (const char c : t) {
        if (c == '\\') {
            escaped += "\\\\";
        } else {
            escaped += c;
        }
    }
    m_ectx.append(std::format("{}(\"{}\")", *cpp, escaped));
}

void ExprEmitter::emitStringLiteral(std::string_view prefix, const Literal& n) {
    // Коэрцированный односимвольный литерал (место использования ожидало элемент-`Char`) печатается
    // C++-символьным литералом своей семьи; иначе — обычным строковым (по умолчанию строка).
    if (n.convertedCharType != INVALID_TYPE_ID) {
        m_ectx.append(std::format("{}'{}'", prefix, escapeCppCharBody(n.text())));
        return;
    }
    // Узкий литерал с встроенным NUL: C-строка усеклась бы при неявном `std::string(const char*)`.
    // Материализуем типизированное значение с явной длиной (строка length-carrying).
    if (prefix.empty()) {
        const std::string decoded = utils::unescapeCppString(n.text());
        if (decoded.find('\0') != std::string::npos) {
            if (auto cpp = m_driver.m_names.emitTypeName(n.typeState); cpp.has_value() && !cpp->empty()) {
                m_ectx.append(std::format("{}(\"{}\", {})", *cpp, escapeCppStringBody(n.text()), decoded.size()));
                return;
            }
        }
    }
    // C++-литерал семейства: тело копируется с экранированием `\` и `\"` (escape-последовательности
    // trust валидны в C++ как есть). Префикс семейства — у вызывающего (std::string — пустой).
    m_ectx.append(std::format("{}\"{}\"", prefix, escapeCppStringBody(n.text())));
}

void ExprEmitter::visit_StrChar(const Literal& n) {
    emitStringLiteral("", n);
}

void ExprEmitter::visit_StrWChar(const Literal& n) {
    emitStringLiteral("L", n);
}

void ExprEmitter::visit_StrTChar(const Literal& n) {
    // Литерал '…' — выбираемое семейство: префикс задаёт ЦЕЛЕВОЙ C++-тип TChar (факт `target`):
    // wchar_t → L, char16_t → u, char32_t → U. Отдельного поля-хардкода нет.
    const TypeReadModel& types = m_ectx.m_services.readTypes();
    const TypeId tchar = types.store().desugaredTypeId(types.getType(type::TChar));
    const std::string_view cpp = m_ectx.m_services.target().typeCppFacts().cppNameOf(types.store().cppFactsKeyOf(tchar));
    if (cpp == "wchar_t") {
        emitStringLiteral("L", n);
    } else if (cpp == "char16_t") {
        emitStringLiteral("u", n);
    } else if (cpp == "char32_t") {
        emitStringLiteral("U", n);
    } else {
        // Контракт провайдера TChar нарушен (не символьный C++-тип): явная диагностика кодогена.
        FAULT("TChar must be implemented as wchar_t, char16_t or char32_t (found '{}')", std::string(cpp));
    }
}

void ExprEmitter::visit_StrChar8(const Literal& n) {
    emitStringLiteral("u8", n);
}

void ExprEmitter::visit_StrChar16(const Literal& n) {
    emitStringLiteral("u", n);
}

void ExprEmitter::visit_StrChar32(const Literal& n) {
    emitStringLiteral("U", n);
}

void ExprEmitter::visit_FloatLiteral(const Literal& n) {
    m_ectx.append(n.text());
}

// Контекст-макросы (@_NAMESPACE_, @::, @_FUNCTION_, @_FUNCSIG_, @_FUNCDNAME_)
// раскрываются анализатором (заменяются на Literal/StrChar или имя) до транспиляции.
// До транспилятора такие узлы доходить не должны - это недостижимая ветка (сигнал бага).
void ExprEmitter::visit_ContextMacro(const ContextMacro&) {
    FAULT("ContextMacro reached the transpiler (must be expanded by the analyzer)");
}

// Имя сущности для C++-манглинга: у алиаса имя ссылки (`f`) отличается от имени объявления-цели
// (`g`), а C++-символ принадлежит цели. Квалифицированный spelling сохраняется - его разбирает
// `cppName` (`ns::x` → `ns::x`).
static std::string_view declEntityName(const IdentName& node) {
    const AstNodeBase* decl = node.resolvedDecl;
    if (decl == nullptr || utils::isQualifiedName(node.text()) || !(decl->is<FuncDecl>() || decl->is<VarDecl>())) {
        return node.text();
    }
    const HasText* text = decl->as_text();
    return text != nullptr && !text->text().empty() ? text->text() : node.text();
}

// EmbedExpr - raw text: statement с маппингом, выражение - только текст.
void ExprEmitter::visit_EmbedExpr(const RawText& n) {
    // Узкий чек ТОЛЬКО по тексту вставки: рантайм-функции/символы → запись их заголовков
    // (нужно для заголовков, которые физически отсутствуют в каталоге подключаемых файлов
    // и должны быть извлечены из trust-runtime).
    m_driver.m_includes.recordRuntimeSymbolsInText(n.text());
    if (m_ectx.m_mode.exprDepth > 0) {
        // trust-маркеры `$x`/`@ns::x` → C++-имена (`x`/`ns::x`): модуль в имя не входит.
        m_driver.emitEmbedText(utils::transformEmbedCpp(n.text()));
    } else {
        MapperScope scope(m_ectx.m_services.source(), n.range(), m_ectx.m_output.out);
        m_driver.emitExpr(&n);
    }
}

// Document - документирующий комментарий: эмитится в statement-позиции. Trust-доки `##`/`##<`
// невалидны в C++ (префикс '#' - препроцессор), поэтому нормализуются в однострочные C++ `///`/`///<`;
// `/** … */` и `///` выводится как есть. Подавление (флаг -fno-comments) - на уровне обхода.
void ExprEmitter::visit_Document(const RawText& n) {
    if (m_ectx.m_mode.exprDepth > 0) {
        return;
    }
    // Комментарий всегда с новой строки: если текущая позиция НЕ в начале строки (напр. сразу после
    // '}' функции — комментарий раскрытого макроса `/// expanded macro ...`), добавляем перевод ПЕРЕД
    // комментарием. Отступ (пробелы после '\n') строкой не считается — лишний перевод не дублируется.
    const std::string_view body = m_ectx.m_services.source().outputBody(m_ectx.m_output.out);
    if (!outputAtLineStart(body)) {
        m_ectx.append("\n");
    }
    m_ectx.append(cppDocLine(n.text()));
}

void ExprEmitter::visit_Ident(const IdentName& n) {
    // Пост-условие функции: имя функции = возвращаемое значение (temp, см. visit_ReturnStmt).
    if (!m_ectx.m_result.cpp.empty() && n.text() == m_ectx.m_result.name) {
        m_driver.emitExprText(m_ectx.m_result.cpp);
        return;
    }
    // Нативный импорт-алиас: ключ — ОБЪЯВЛЕНИЕ ссылки (`resolvedDecl`), а не текст: одноимённые импорты
    // разных модулей дают разные записи.
    if (const std::string_view native = m_ectx.nativeCppNameOf(n.resolvedDecl); !native.empty()) {
        m_driver.emitExprText(native);
        return;
    }
    // Квалифицированный статический член `Type::member` (напр. `std::string::npos`): семантика
    // материализовала тип-владелец (`resolvedStaticOwner`), C++-имя — проекция этого владельца.
    if (n.resolvedStaticOwner != INVALID_TYPE_ID) {
        emitNativeStaticMember(n.resolvedStaticOwner, n.text());
        return;
    }
    // Статический член нативного класса: C++-имя — проекция владельца (`std::string::npos`), а не
    // манглинг trust-имени. Работает для плоского имени через `using` и для вызванной статики.
    if (const TypeId owner = nativeStaticOwner(n); owner != INVALID_TYPE_ID) {
        emitNativeStaticMember(owner, n.text());
        return;
    }
    // Идентификатор в выражении: единый C++-манглинг (значение/статический член TRUST-класса,
    // `ns::x` → `ns::x`; короткое имя → `x`). Внутренний (file-private) символ получает
    // модуль-уникальный суффикс — та же формула, что и у объявления (decl_func_emit/decl_var_emit).
    std::string cpp = m_ectx.cppName(declEntityName(n), CppEntityKind::kValue);
    if (n.resolvedDecl != nullptr && n.resolvedDecl->isFilePrivate()) {
        cpp += m_ectx.internalNameSuffix(n.resolvedDecl->module);
    } else if (n.resolvedDecl != nullptr && n.resolvedDecl->visibility == AstNodeBase::Visibility::Protected) {
        cpp += m_ectx.internalProtectedNameSuffix(n.resolvedDecl->module);
    }
    m_driver.emitExprText(cpp);
}

void ExprEmitter::visit_TypeName(const IdentType& n) {
    m_driver.emitExprText(n.text());
}

// Expression-kind'ы без реализованной генерации: как statement - no-op,
// как выражение - placeholder "{}" (default-поведение emitExpr).
void ExprEmitter::visit_VarRef(const AstNodeAttr&) {
    m_driver.emitPlaceholderExpr(m_ectx.m_output.out);
}

} // namespace trust
