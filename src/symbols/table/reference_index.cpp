// Проекция ссылок имя→объявление для LSP: один обход AST после семантики.
#include "types/type_read.hpp"
#include "symbols/reference_index.hpp"

#include "ast/ast_nodes.hpp"
#include "sourcemap/writer.hpp"
#include "location/decl_node_index.hpp"
#include "symbols/scope_path.hpp"
#include "utils/strings.hpp"
#include <optional>
#include <string>
#include <string_view>

namespace trust {

namespace {

// Диапазон ссылки расширяется до конца qualified-токена: AST-диапазон модульной ссылки может
// покрывать только префикс, а текст нормализован до короткого имени.
MapperRange referenceRange(const IdentName& ident, const SourceMapWriter& source) {
    MapperRange ref = ident.range();
    if (ref.isInvalid() || ref.begin.fileIdx().isOutput()) {
        return ref;
    }
    const std::string_view file = source.source(ref.begin.fileIdx());
    std::size_t next = ref.end.offset();
    while (next > 0 && next <= file.size() && utils::isQualifiedNameExtentByte(file[next - 1])) {
        ++next;
    }
    if (next > ref.end.offset()) {
        ref.end = source.makeLoc(ref.begin.fileIdx(), static_cast<uint32_t>(next - 1));
    }
    return ref;
}

void recordIdent(const IdentName& ident, MapperFile rootFile, const TypeReadModel& types, const SourceMapWriter& source, ReferenceIndex& out) {
    const MapperRange ref = referenceRange(ident, source);
    if (ref.isInvalid() || ref.begin.fileIdx() != rootFile) {
        return;
    }
    MapperRange target{};
    if (ident.resolvedTypeId != INVALID_TYPE_ID) {
        // Имя типа: цель — объявление типа в реестре (у встроенных/native диапазона нет).
        target = types.store().getTypeSourceRange(ident.resolvedTypeId);
    } else if (ident.resolvedDecl != nullptr) {
        target = ident.resolvedDecl->range();
    }
    if (target.isInvalid() || target.begin.fileIdx().isOutput()) {
        return;
    }
    if (target.begin.fileIdx().as_index() == ref.begin.fileIdx().as_index() && target.begin.offset() == ref.begin.offset()) {
        return; // ссылка сама на себя (не объявление)
    }
    out.push_back(SymbolReference{ref, target});
}

std::string namespacePathOfBlock(const ScopeBlock& block, std::string_view enclosing) {
    const std::string_view text = block.text();
    const bool absolute = text.size() >= 2 && text[0] == ':' && text[1] == ':';
    std::string path = absolute ? std::string{} : std::string(enclosing);
    for (const std::string_view segment : namespaceSegmentsOf(text)) {
        if (!path.empty()) {
            path += "::";
        }
        path += segment;
    }
    return path;
}

// Диапазон имени namespace-области: ScopeBlock::range() указывает на `{`, а имя области
// стоит перед ним. Берём текст области из AST и проверяем его наличие в исходнике.
MapperRange namespaceHeaderRange(const ScopeBlock& block, const SourceMapWriter& source) {
    const MapperRange range = block.range();
    if (range.isInvalid() || range.begin.fileIdx().isOutput()) {
        return {};
    }
    const std::string_view text = block.text();
    const std::string_view file = source.source(range.begin.fileIdx());
    if (text.empty() || range.begin.offset() == 0 || range.begin.offset() > file.size()) {
        return {};
    }
    const std::size_t anchor = range.begin.offset() - 1; // 0-based позиция начала range
    auto matchAt = [&](std::size_t start) -> bool { return start + text.size() <= file.size() && file.substr(start, text.size()) == text; };
    std::size_t begin = std::string_view::npos;
    if (matchAt(anchor)) {
        begin = anchor;
    } else {
        // Обычный случай: range начинается с `{` (или пробела перед ним), имя области стоит левее.
        std::size_t end = anchor;
        while (end > 0 && (file[end - 1] == ' ' || file[end - 1] == '\t' || file[end - 1] == '\n' || file[end - 1] == '\r')) {
            --end;
        }
        if (end >= text.size() && matchAt(end - text.size())) {
            begin = end - text.size();
        } else if (anchor >= text.size() && matchAt(anchor - text.size())) {
            begin = anchor - text.size();
        }
    }
    if (begin == std::string_view::npos) {
        return {};
    }
    return source.makeRange(source.makeLoc(range.begin.fileIdx(), static_cast<uint32_t>(begin + 1)),
                            source.makeLoc(range.begin.fileIdx(), static_cast<uint32_t>(begin + text.size())));
}

void recordNamespaceScope(const ScopeBlock& block, std::string_view enclosing, MapperFile rootFile, const TypeReadModel& types, const SourceMapWriter& source,
                          ReferenceIndex& out, const NamespaceTypeTargetRangeOf& namespaceTypeTargetRangeOf, const DeclNodeIndex* declNodes) {
    if (!block.isNamespaceScope() || block.is_hidden() || block.isModuleInterface()) {
        return;
    }
    const std::string path = namespacePathOfBlock(block, enclosing);
    if (path.empty()) {
        return;
    }
    const MapperRange ref = namespaceHeaderRange(block, source);
    if (ref.isInvalid() || ref.begin.fileIdx() != rootFile) {
        return;
    }
    const std::size_t sep = path.rfind("::");
    const std::string_view parent = sep == std::string::npos ? std::string_view{} : std::string_view(path).substr(0, sep);
    const std::string_view last = sep == std::string::npos ? std::string_view(path) : std::string_view(path).substr(sep + 2);
    if (!types.hasCppTypeInScope(parent, last)) {
        return;
    }
    const auto targetOfType = [&](TypeId typeId) -> MapperRange {
        MapperRange target = types.store().getTypeSourceRange(typeId);
        if (target.isInvalid() && declNodes != nullptr) {
            const DeclId declId = types.store().typeDeclarationId(typeId);
            if (declId.isValid()) {
                if (const AstNodeBase* node = declNodes->find(declId); node != nullptr) {
                    target = node->range();
                }
            }
        }
        return target;
    };
    auto targetOf = [&](std::string_view qualified) -> MapperRange {
        if (const auto typeId = types.findType(qualified); typeId.has_value()) {
            return targetOfType(*typeId);
        }
        return {};
    };
    MapperRange target = namespaceTypeTargetRangeOf ? namespaceTypeTargetRangeOf(parent, last) : MapperRange{};
    if (target.isInvalid()) {
        target = targetOf(path);
    }
    if (target.isInvalid()) {
        target = targetOf(last);
    }
    if (target.isInvalid()) {
        // Публичный findType может вернуть builtin-алиас без исходного диапазона; ищем
        // зарегистрированное объявление того же имени с валидным диапазоном в исходнике.
        types.forEachType([&](const StorageKey& key, std::string_view displayName, bool) {
            if (!target.isInvalid()) {
                return;
            }
            const std::string qualified =
                key.namespacePath.empty() ? std::string(displayName) : std::string(key.namespacePath) + "::" + std::string(displayName);
            if (qualified != path && qualified != last) {
                return;
            }
            if (const auto typeId = types.findType(key); typeId.has_value()) {
                target = targetOfType(*typeId);
            }
        });
    }
    if (target.isInvalid() || target.begin.fileIdx().isOutput()) {
        return;
    }
    out.push_back(SymbolReference{ref, target});
}

void recordModuleReference(const ModuleNode& module, MapperFile rootFile, const SourceMapWriter& source, ReferenceIndex& out,
                           const ModuleTargetRangeOf& moduleTargetRangeOf) {
    if (!module.isImport() || !moduleTargetRangeOf) {
        return;
    }
    const MapperRange ref = module.range();
    if (ref.isInvalid() || ref.begin.fileIdx() != rootFile) {
        return;
    }
    for (const ModuleIndex index : module.moduleIndices()) {
        const MapperRange target = moduleTargetRangeOf(index);
        if (!target.isInvalid()) {
            out.push_back(SymbolReference{ref, target});
            return;
        }
    }
}

void walk(AstNodeBase& node, MapperFile rootFile, const TypeReadModel& types, const SourceMapWriter& source, ReferenceIndex& out,
          std::string_view enclosingNamespace, const ModuleTargetRangeOf& moduleTargetRangeOf, const NamespaceTypeTargetRangeOf& namespaceTypeTargetRangeOf,
          const DeclNodeIndex* declNodes) {
    const ParserToken::Kind kind = node.kind();
    if (kind == ParserToken::Kind::Ident || kind == ParserToken::Kind::TypeName) {
        recordIdent(static_cast<const IdentName&>(node), rootFile, types, source, out);
    } else if (kind == ParserToken::Kind::ScopeBlock) {
        recordNamespaceScope(static_cast<const ScopeBlock&>(node), enclosingNamespace, rootFile, types, source, out, namespaceTypeTargetRangeOf, declNodes);
    } else if (kind == ParserToken::Kind::ModuleDecl) {
        recordModuleReference(static_cast<const ModuleNode&>(node), rootFile, source, out, moduleTargetRangeOf);
    }
    std::string_view childNamespace = enclosingNamespace;
    std::string computedNamespace;
    if (kind == ParserToken::Kind::ScopeBlock) {
        const auto& block = static_cast<const ScopeBlock&>(node);
        if (block.isNamespaceScope() && !block.is_hidden() && !block.isModuleInterface()) {
            computedNamespace = namespacePathOfBlock(block, enclosingNamespace);
            childNamespace = computedNamespace;
        }
    }
    std::vector<AstNodePtr*> slots;
    node.collectChildren(slots);
    for (AstNodePtr* slot : slots) {
        if (slot != nullptr && *slot != nullptr) {
            walk(**slot, rootFile, types, source, out, childNamespace, moduleTargetRangeOf, namespaceTypeTargetRangeOf, declNodes);
        }
    }
}

} // namespace

void collectReferences(AstNodeBase& root, MapperFile rootFile, const TypeReadModel& types, const SourceMapWriter& source, ReferenceIndex& out,
                       const ModuleTargetRangeOf& moduleTargetRangeOf, const NamespaceTypeTargetRangeOf& namespaceTypeTargetRangeOf,
                       const DeclNodeIndex* declNodes) {
    walk(root, rootFile, types, source, out, {}, moduleTargetRangeOf, namespaceTypeTargetRangeOf, declNodes);
}

} // namespace trust
