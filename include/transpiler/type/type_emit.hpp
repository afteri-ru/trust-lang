#pragma once

// Фасад кодогенерации типов: рендеринг C++-имени (TypeNameResolver) и сбор include/link/
// POD-проверок (TypeIncludeCollector). Вызывающий код использует единый TypeEmitter.

#include "transpiler/emit/emit_ctx.hpp"
#include "transpiler/type/type_include_collector.hpp"
#include "transpiler/type/type_name_resolver.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/type_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class CppTranspiler;

class TypeEmitter {
  public:
    TypeEmitter(CppEmitContext& ectx, CppTranspiler& /*driver*/)
    : m_includes(ectx)
    , m_names(ectx, m_includes) {}

    void collectLinkLib(const AstNodeAttr& node);
    void collectInclude(const AstNodeAttr& node);
    void recordRequiredInclude(std::string_view include);
    void recordUsedType(TypeId type_id);
    void collectTypeIncludes();
    void emitStructPodAsserts(MapperFile output_idx) const;
    std::optional<std::string> emitTypeName(TypeId type_id);
    std::optional<std::string> emitTypeName(QualType state);
    /// C++-имя материализуемого `Any` — ЕДИНЫЙ источник (реализация из `builtin/any.src` через
    /// declaredCppName); без реализации — FAULT (провайдер-гейт обязан отработать до кодогена).
    std::string anyTypeName();
    /// Рантайм-форма типа для границы контракта `trust::Any` (см. TypeNameResolver::toRuntimeType).
    QualType toRuntimeType(QualType state) const;
    /// C++-имя типа из AST-аннотации (`nullopt` — нет имени; при невыразимой аннотации диагностика выдана).
    std::optional<std::string> emitTypeNameForNode(const AstNodeBase* type_node);
    bool isRecordTemplateAnnotation(const AstNodeBase* type_node) const;
    void recordRuntimeSymbolHeaders(RuntimeSymbolId id);
    void recordRuntimeSymbolsInText(std::string_view text);
    void emitCollectedIncludes(MapperFile output_idx);
    std::optional<std::pair<std::string, std::string_view>> resolveCppTypeId(TypeId type_id);

  private:
    TypeIncludeCollector m_includes;
    TypeNameResolver m_names;
};

} // namespace trust
