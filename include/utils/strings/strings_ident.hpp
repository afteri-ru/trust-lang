#pragma once

#include "utils/error.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "utils/strings/strings_utf8.hpp"

namespace trust::utils {

inline std::string_view extractName(std::string_view s, size_t offset) {
    if (s.empty() || offset >= s.size()) {
        return {};
    }

    // Если offset указывает на continuation-байт UTF8, откатываемся
    // к началу последовательности
    while (offset > 0 && isUtf8ContinuationByte(static_cast<uint8_t>(s[offset]))) {
        --offset;
    }

    // Проверяет, может ли символ быть первым в идентификаторе
    auto is_ident_start = [](uint32_t cp) -> bool {
        if (cp < 0x80) {
            return std::isalpha(static_cast<int>(cp)) || cp == '_' || cp == ':';
        }
        return true; // UTF8 буквы
    };
    // Проверяет, может ли символ быть внутри идентификатора (первые и последующие)
    auto is_ident_cont = [](uint32_t cp) -> bool {
        if (cp < 0x80) {
            return std::isalnum(static_cast<int>(cp)) || cp == '_' || cp == ':';
        }
        return true;
    };

    size_t pos = offset;
    uint32_t cp;
    size_t tmp = pos;
    cp = decodeUtf8At(s, tmp);
    if (cp == 0xFFFFFFFF) {
        return {};
    }

    // Если символ не может быть началом, но может быть продолжением - ищем начало слева
    if (!is_ident_start(cp)) {
        if (!is_ident_cont(cp)) {
            return {};
        }
        size_t search_pos = offset;
        bool found_start = false;
        while (search_pos > 0) {
            size_t prev = search_pos - 1;
            while (prev > 0 && isUtf8ContinuationByte(static_cast<uint8_t>(s[prev]))) {
                --prev;
            }
            size_t tmp2 = prev;
            uint32_t prev_cp = decodeUtf8At(s, tmp2);
            if (prev_cp == 0xFFFFFFFF || !is_ident_cont(prev_cp)) {
                break;
            }
            if (is_ident_start(prev_cp)) {
                search_pos = prev;
                found_start = true;
                break;
            }
            search_pos = prev;
        }
        if (!found_start) {
            return {};
        }
        // Переустанавливаем offset на начало и начинаем заново
        offset = search_pos;
        tmp = offset;
        cp = decodeUtf8At(s, tmp);
    }

    // Расширяем влево до начала идентификатора
    size_t begin = offset;
    while (begin > 0) {
        // откатываемся на один символ UTF8
        size_t prev = begin - 1;
        while (prev > 0 && isUtf8ContinuationByte(static_cast<uint8_t>(s[prev]))) {
            --prev;
        }
        size_t tmp2 = prev;
        uint32_t prev_cp = decodeUtf8At(s, tmp2);
        if (prev_cp == 0xFFFFFFFF || !is_ident_cont(prev_cp)) {
            break;
        }
        begin = prev;
    }

    // Расширяем вправо до конца идентификатора
    size_t end = tmp; // tmp продвинут после decodeUtf8At на первой проверке
    while (end < s.size()) {
        size_t tmp3 = end;
        uint32_t next_cp = decodeUtf8At(s, tmp3);
        if (next_cp == 0xFFFFFFFF || !is_ident_cont(next_cp)) {
            break;
        }
        end = tmp3;
    }

    return std::string_view(s.data() + begin, end - begin);
}

/// Сигил trust-имени: единственный источник набора ([fact.owner]/[fact.canonicalizer]). Один и тот же символ открывает
/// домен имени (`@` макрос, `$` локальная, `%` нативная, `:` тип); срез — stripLeadingSigil.
[[nodiscard]] inline bool isSigilChar(char c) noexcept {
    return c == '@' || c == '$' || c == '%' || c == ':';
}

/// Срезает ЛЮБОЙ ведущий сигил trust-имени. Частные срезы (`strip*Sigil`) — ниже.
[[nodiscard]] inline std::string_view stripLeadingSigil(std::string_view name) noexcept {
    if (!name.empty() && isSigilChar(name.front())) {
        name.remove_prefix(1);
    }
    return name;
}

/// Байт идентификатора trust-имени (ASCII-буква/цифра/`_` либо начало UTF-8 последовательности).
[[nodiscard]] inline bool isIdentifierByte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// Слово макроса в тексте буфера (sourcemap `wordAt`): ASCII-идентификатор + `@`.
[[nodiscard]] inline bool isMacroNameByte(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '@';
}

/// Extent qualified-имени в исходнике (LSP-курсор, диапазон ссылки): идентификатор + сигилы + `:`/`\`.
[[nodiscard]] inline bool isQualifiedNameExtentByte(char c) noexcept {
    return isIdentifierByte(c) || c == ':' || c == '\\' || c == '@' || c == '%' || c == '$';
}

/// Срезает ведущий '%' (native-маркер) у trust-имени. Нативные имена (%add, %std::max)
/// - уже C++-символы рантайма; '%' используется для маркировки и при кодогенерации
/// срезается, а имя остаётся как есть. Единый источник среза для транспилятора
/// (расчёт длины trust-range) и анализатора (funcShortName).
inline std::string_view stripNativePrefix(std::string_view name) noexcept {
    if (!name.empty() && name.front() == '%') {
        name.remove_prefix(1);
    }
    return name;
}

/// Срезает ведущий '@' (сигил макроса) у trust-имени. Имена макросов в потоке токенов могут
/// быть с '@' (return, @trust_pre) или без (return, trust_pre); единый источник среза для
/// классификации макросов (форматтер, LSP).
inline std::string_view stripMacroSigil(std::string_view name) noexcept {
    if (!name.empty() && name.front() == '@') {
        name.remove_prefix(1);
    }
    return name;
}

/// Срезает ведущий ':' (сигил типа) у текстового имени типа (`:combi` → `combi`). Единый
/// источник среза для мест, где тип представлен текстом (резолв типа, разбор наборов типов).
inline std::string_view stripTypeSigil(std::string_view name) noexcept {
    if (!name.empty() && name.front() == ':') {
        name.remove_prefix(1);
    }
    return name;
}

/// Срезает ведущий '.' (dot-сигил ЭКЗЕМПЛЯРНОГО члена класса, `.name`) у trust-имени члена.
/// Единый источник среза: КЛЮЧ метода — без сигила (`.size`/`.data^` → `size`/`data`), как для
/// статики/операторов (сигил необязателен). Имя без ведущей точки возвращается как есть.
inline std::string_view stripMemberDotSigil(std::string_view name) noexcept {
    if (!name.empty() && name.front() == '.') {
        name.remove_prefix(1);
    }
    return name;
}

/// Полный ключ метода кодирует нативность (ведущий '%') и константность (хвостовой '^'),
/// напр. "%count^". bare-имя - ключ без '%'/'^' (идентичность метода при поиске и проверке
/// дубликатов). '%' срезается единым источником stripNativePrefix; '^' - хвостовой
/// квалификатор ключа-идентичности (это НЕ нормализация AST-текста).
inline std::string bareName(std::string_view name) {
    std::string s(stripNativePrefix(name));
    if (!s.empty() && s.back() == '^') {
        s.pop_back();
    }
    return s;
}
/// Имя константное (хвостовой '^') - квалификатор ключа-идентичности.
inline bool isConstName(std::string_view name) {
    return !name.empty() && name.back() == '^';
}
/// Имя - СТАТИЧЕСКИЙ член класса (содержит '::'; статика задаётся `@::name` → ns::Class::name,
/// ключ = полное имя с '::'). Проверяется по ЗАРЕГИСТРИРОВАННОМУ имени (ключу), а не по имени члена.
inline bool isStaticName(std::string_view name) {
    return name.find("::") != std::string_view::npos;
}

/// Имя модуля (\file — файл программы, \\module, \\\pkg): ведущий обратный слэш.
inline bool isModuleName(std::string_view name) noexcept {
    return !name.empty() && name.front() == '\\';
}

/// Локальное имя: сигил локальности — только ведущий '$' ($name).
inline bool isLocalName(std::string_view name) noexcept {
    return !name.empty() && name.front() == '$';
}

/// Имя макроса (@name): ведущий '@'.
inline bool isMacroName(std::string_view name) noexcept {
    return !name.empty() && name.front() == '@';
}

/// Квалифицированное C++-имя-путь (`f`, `A::b`, `ns::Class::field`): сегменты через '::', каждый —
/// непустой идентификатор (ASCII-буква/'_'/байт >= 0x80 в начале, далее ещё цифры).
/// ЕДИНСТВЕННАЯ проверка формы spelling, попадающего в C++-текст из пользовательского ввода
/// (`--stack-check-functions`, `stack_check_set_limit`): имя остаётся дословным (данные для
/// линкера, [antipatterns.forbidden] — определение может быть в другой единице трансляции), поэтому валидной обязана
/// быть именно ЕГО ФОРМА, иначе артефакт не собирается.
inline bool isCppQualifiedName(std::string_view name) noexcept {
    if (name.empty()) {
        return false;
    }
    std::size_t pos = 0;
    while (pos < name.size()) {
        const auto first = static_cast<unsigned char>(name[pos]);
        if (!(first >= 0x80 || first == '_' || std::isalpha(static_cast<int>(first)))) {
            return false;
        }
        ++pos;
        while (pos < name.size()) {
            const auto c = static_cast<unsigned char>(name[pos]);
            if (c >= 0x80 || c == '_' || std::isalnum(static_cast<int>(c))) {
                ++pos;
                continue;
            }
            break;
        }
        if (pos == name.size()) {
            return true;
        }
        if (pos + 1 >= name.size() || name[pos] != ':' || name[pos + 1] != ':') {
            return false; // разделитель сегментов — ровно '::'
        }
        pos += 2;
        if (pos == name.size()) {
            return false; // висящий '::'
        }
    }
    return false;
}

/// Имя с ЛЮБЫМ служебным сигилом (локальное, макрос, тип, native, модуль).
inline bool isLocalAnyName(std::string_view name) noexcept {
    return !name.empty() && (name.front() == '$' || name.front() == '@' || name.front() == ':' || name.front() == '%' || name.front() == '\\');
}

/// Имя в ЗАРЕЗЕРВИРОВАННОМ компилятором пространстве `_..._` (одиночные подчёркивания):
/// `_eq_`, `_name_of_`, `_main_`. ЕДИНСТВЕННЫЙ предикат этого пространства: операторы
/// (`types/call`) и встроенные рефлекторы (`types/reflect`) проверяют его только здесь
/// ([fact.owner] — один владелец факта).
inline constexpr bool isCompilerReservedName(std::string_view name) noexcept {
    return name.size() > 2 && name.front() == '_' && name.back() == '_';
}

/// C++-идентификатор в зарезервированной зоне языка ([lex.name]/3, НЕЗАВИСИМО от области
/// видимости): содержит `__` где угодно, либо начинается с `_` и содержит заглавную латинскую
/// букву (`_` + Прописная). Единственный предикат этой проверки ([fact.owner]) — используется
/// семантической диагностикой `-Wreserved-identifier`.
inline bool isCppReservedIdent(std::string_view s) noexcept {
    if (s.find("__") != std::string_view::npos) {
        return true;
    }
    if (!s.empty() && s.front() == '_') {
        for (std::size_t i = 1; i < s.size(); ++i) {
            if (s[i] >= 'A' && s[i] <= 'Z') {
                return true;
            }
        }
    }
    return false;
}

/// Зарезервированное служебное имя (none/parent/args/last-result/global-scope и т.п.).
inline bool isTrustReservedName(std::string_view name) {
    if (name.empty()) {
        return false;
    }
    if (name.size() > 3 || !(name[0] == '$' || name[0] == '@' || name[0] == '%')) {
        return name == "_";
    }
    return name == "$" || name == "@" || name == "%" || name == "$$" || name == "@$" || name == "$^" || name == "$?" || name == "@::" || name == "$*" ||
           name == "$#";
}

} // namespace trust::utils
