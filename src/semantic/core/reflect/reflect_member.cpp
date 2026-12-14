#include "semantic/core/reflect/reflect_member.hpp"

#include "ast/ast_nodes.hpp"
#include "semantic/core/pass.hpp"
#include "semantic/core/reflect/reflect_diag.hpp"
#include "semantic/diag.hpp"
#include "types/type_data.hpp"
#include "types/type_id.hpp"
#include "utils/error.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace trust::reflect_internal {

namespace {
using Kind = ParserToken::Kind;
} // namespace

const AstNodeBase* recordNodeOf(const AstNodeBase& node) noexcept {
    if (node.kind() == Kind::TypeDecl) {
        const auto& typeDecl = static_cast<const Binary&>(node);
        if (typeDecl.m_right && (typeDecl.m_right->kind() == Kind::StructDecl || typeDecl.m_right->kind() == Kind::ClassDecl)) {
            return typeDecl.m_right.get();
        }
        return nullptr;
    }
    if (node.kind() == Kind::StructDecl || node.kind() == Kind::ClassDecl) {
        return &node;
    }
    return nullptr;
}

const std::vector<AstNodePtr>* recordBodyOf(const AstNodeBase& recordNode) noexcept {
    if (recordNode.kind() == Kind::StructDecl) {
        return static_cast<const RecordDecl&>(recordNode).body();
    }
    if (recordNode.kind() == Kind::ClassDecl) {
        return &static_cast<const ClassDecl&>(recordNode).m_body;
    }
    return nullptr;
}

const AstNodeAttr* attributeOwnerOf(const AstNodeBase& node) {
    const AstNodeAttr* own = node.as_attr();
    if (own == nullptr) {
        return nullptr;
    }
    const AstNodeBase* record = recordNodeOf(node);
    if (record != nullptr && record != &node) {
        if (const AstNodeAttr* inner = record->as_attr(); inner != nullptr && !inner->attrs().empty()) {
            return inner;
        }
    }
    return own;
}

std::vector<std::pair<std::string, std::vector<std::string>>> attributeKeys(const AttrPool& pool, const AstNodeAttr& attrsNode) {
    std::vector<std::pair<std::string, std::vector<std::string>>> keys;
    for (const AttrId id : attrsNode.attrs()) {
        const std::vector<std::string>* args = attrsNode.attr_args(id);
        keys.emplace_back(std::string(pool.get_name(id)), args != nullptr ? *args : std::vector<std::string>{});
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

bool isTypeArgument(const AstNodePtr& arg) noexcept {
    return arg && arg->kind() == Kind::TypeName;
}

std::optional<TypeId> resolveTypeArgument(AnalysisContext& actx, const AstNodePtr& arg) {
    if (!isTypeArgument(arg)) {
        return std::nullopt;
    }
    return actx.types().resolveTypeRef(*arg);
}

bool requireRecord(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type, const TypeReadModel& read) {
    if (read.store().isRecordType(type)) {
        return true;
    }
    (void)fail(actx, node, semantic::DiagId::ReflectUnsupported,
               quotedBuiltinName(builtin) + " applies only to a record (struct/class) type, got '" + read.printer().typeNameOf(type) + "'");
    return false;
}

const std::vector<TupleElementData>* requireRecordFields(AnalysisContext& actx, AstNodePtr& node, reflect::ReflectId builtin, TypeId type,
                                                         const TypeReadModel& read) {
    if (!requireRecord(actx, node, builtin, type, read)) {
        return nullptr;
    }
    const std::vector<TupleElementData>* fields = read.store().fieldsOf(type);
    if (fields == nullptr) {
        (void)fail(actx, node, semantic::DiagId::ReflectUnsupported,
                   "record shape of '" + read.printer().typeNameOf(type) + "' is not materialized (forward declaration?)");
    }
    return fields;
}

void addFieldsOf(const TypeReadModel& read, TypeId type, std::vector<std::tuple<std::string, TypeId, std::string>>& entries,
                 std::vector<std::string>& seenNames, std::vector<TypeId>& visited) {
    const TypeId canonical = read.store().desugaredTypeId(type);
    if (std::find(visited.begin(), visited.end(), canonical) != visited.end()) {
        return;
    }
    visited.push_back(canonical);
    if (const std::vector<TupleElementData>* fields = read.store().fieldsOf(canonical)) {
        for (const TupleElementData& field : *fields) {
            EXPECT(field.type.isValid() && "reflect all-fields: a declared record field must have a resolved type");
            if (std::find(seenNames.begin(), seenNames.end(), field.name) == seenNames.end()) {
                seenNames.push_back(field.name);
                entries.emplace_back(field.name, field.type.getTypeId(), read.printer().typeNameOf(field.type.getTypeId()));
            }
        }
    }
    for (const BaseClass& base : read.store().basesOf(canonical)) {
        addFieldsOf(read, base.type, entries, seenNames, visited);
    }
}

} // namespace trust::reflect_internal
