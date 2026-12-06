#include "semantic/core/reflect/reflect_value.hpp"

#include "ast/ast_nodes.hpp"
#include "types/names.hpp"

#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace trust::reflect_internal {

namespace {
using Kind = ParserToken::Kind;
} // namespace

AstNodePtr makeStringLiteral(std::string value) {
    return std::make_shared<Literal>(Kind::StrChar, std::move(value));
}

AstNodePtr makeStringArray(std::vector<std::string> values) {
    auto array = std::make_shared<DictLiteralNode>(Kind::ArrayInit);
    array->m_type = std::make_shared<IdentType>(type::StrChar);
    array->m_body.reserve(values.size());
    for (std::string& value : values) {
        array->m_body.push_back(std::make_shared<ArgNode>(std::string{}, nullptr, makeStringLiteral(std::move(value)), nullptr));
    }
    return array;
}

AstNodePtr makeTypeInfoRef(TypeId type, std::string name) {
    auto node = std::make_shared<ArgNode>(std::move(name), nullptr, nullptr, nullptr);
    node->setKind(Kind::TypeInfoRef);
    node->referentTypeId = type;
    return node;
}

AstNodePtr makeMetaInfoMap(std::vector<std::tuple<std::string, TypeId, std::string>> entries) {
    auto dict = std::make_shared<DictLiteralNode>(Kind::DictLiteral);
    dict->m_body.reserve(entries.size());
    for (auto& [key, type, name] : entries) {
        dict->m_body.push_back(std::make_shared<ArgNode>(std::move(key), nullptr, makeTypeInfoRef(type, std::move(name)), nullptr));
    }
    return dict;
}

AstNodePtr makeMetaInfoArray(std::vector<std::pair<TypeId, std::string>> types) {
    auto array = std::make_shared<DictLiteralNode>(Kind::ArrayInit);
    array->m_type = std::make_shared<IdentType>(type::MetaInfo);
    array->m_body.reserve(types.size());
    for (auto& [type, name] : types) {
        array->m_body.push_back(std::make_shared<ArgNode>(std::string{}, nullptr, makeTypeInfoRef(type, std::move(name)), nullptr));
    }
    return array;
}

AstNodePtr makeIntLiteral(std::string value) {
    auto literal = std::make_shared<Literal>(Kind::IntLiteral, value.empty() ? std::string{"0"} : std::move(value));
    literal->typeAnnotation = std::make_shared<IdentType>(type::Int64);
    return literal;
}

AstNodePtr makeBoolLiteral(bool value) {
    auto literal = std::make_shared<Literal>(Kind::IntLiteral, value ? "1" : "0");
    literal->typeAnnotation = std::make_shared<IdentType>(type::Bool);
    return literal;
}

} // namespace trust::reflect_internal
