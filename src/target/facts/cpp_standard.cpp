// Разбор написания целевого стандарта C++ — ЕДИНСТВЕННОЕ вычисление ([target.facts-owner]). Перечень уровней и
// написаний — X-macro таблица `TRUST_CPP_STANDARD_TABLE` (`target/cpp_standard.hpp`); второй
// таблицы написаний нет.
#include "target/cpp_standard.hpp"

namespace trust {

std::optional<CppStandard> parseCppStandard(std::string_view spelling) noexcept {
#define TRUST_CPP_STANDARD_PARSE(name, spell, year) \
    if (spelling == spell) {                        \
        return CppStandard::name;                   \
    }
    TRUST_CPP_STANDARD_TABLE(TRUST_CPP_STANDARD_PARSE)
#undef TRUST_CPP_STANDARD_PARSE
    return std::nullopt;
}

std::string cppStandardSpellingList(char separator) {
    std::string list;
#define TRUST_CPP_STANDARD_APPEND(name, spell, year) \
    if (!list.empty()) {                             \
        list += separator;                           \
    }                                                \
    list += spell;
    TRUST_CPP_STANDARD_TABLE(TRUST_CPP_STANDARD_APPEND)
#undef TRUST_CPP_STANDARD_APPEND
    return list;
}

} // namespace trust
