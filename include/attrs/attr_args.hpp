#pragma once

#include "attrs/attr_pool.hpp"
#include "utils/error.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

/// Первый аргумент атрибута `attr_name` у узла. nullptr - атрибута нет, аргументов нет или
/// первый аргумент пуст.
template <typename Node>
[[nodiscard]] const std::string* firstAttrArg(const AttrPool& pool, const Node& node, std::string_view attr_name) {
    const auto id = pool.lookup(attr_name);
    if (!id.has_value() || !node.has_attr(*id)) {
        return nullptr;
    }
    const std::vector<std::string>* args = node.attr_args(*id);
    if (args == nullptr || args->empty() || args->at(0).empty()) {
        return nullptr;
    }
    return &args->at(0);
}

/// Директива из аргумента `@[include(...)@]` по контракту `attr::Include`:
///   '@'-префикс (пакетный заголовок) - возвращается как есть (путь резолвит потребитель);
///   аргумент, ЗАКЛЮЧЁННЫЙ в `<...>`/`"..."` (ведущий И замыкающий разделители), - директива целиком;
///   голое имя - КАВЫЧНЫЙ инклуд по умолчанию (`vector` → `#include "vector"`).
/// Пустой заголовок недопустим (гарантия `firstAttrArg`) - молчаливой пустой директивы нет.
[[nodiscard]] inline std::string includeDirective(std::string_view header) {
    EXPECT(!header.empty() && "include header must not be empty");
    if (header.front() == '@') {
        return std::string(header);
    }
    // Директива целиком - только при ПОЛНОМ обрамлении (`<...>`/`"..."`). Проверка одного ведущего
    // символа пропускала бы незакрытый `<foo`/`"foo` как «директиву» и давала невалидный инклуд.
    const bool wrappedInAngle = header.size() >= 2 && header.front() == '<' && header.back() == '>';
    const bool wrappedInQuotes = header.size() >= 2 && header.front() == '"' && header.back() == '"';
    if (wrappedInAngle || wrappedInQuotes) {
        return "#include " + std::string(header);
    }
    return "#include \"" + std::string(header) + "\"";
}

/// true - аргумент `@[include@]` открыт разделителем (`<`/`"`), но НЕ закрыт соответствующим: это
/// ошибка ввода (не «голое имя»). Голое имя (без ведущего `<`/`"`) и корректное полное обрамление -
/// `false`. Пустой аргумент сюда не относится (`firstAttrArg` его отсекает).
[[nodiscard]] inline bool includeArgumentIsMalformed(std::string_view header) noexcept {
    if (header.empty()) {
        return false;
    }
    if (header.front() == '<') {
        return header.size() < 2 || header.back() != '>';
    }
    if (header.front() == '"') {
        return header.size() < 2 || header.back() != '"';
    }
    return false;
}

} // namespace trust
