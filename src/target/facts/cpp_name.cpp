// Целевой кодек C++-имени оператора (R37/R5): единственный владелец C++-написания перегружаемого
// оператора. Генерации суффиксов/манглинга имён здесь нет: C++-имена различает C++-ABI.
#include "target/target.hpp"

#include <string>
#include <string_view>

namespace trust {

std::string TargetContract::cppOperatorName(std::string_view symbol) {
    return "operator" + std::string(symbol);
}

bool TargetContract::isArrayUnifiedTemplate(std::string_view cppName) noexcept {
    return cppName == "std::vector" || cppName == "std::array";
}

} // namespace trust
