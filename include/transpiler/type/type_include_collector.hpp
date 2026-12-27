#pragma once

// Сбор C++-заголовков, link-библиотек и POD-проверок, требуемых использованными типами.
// Побочные эффекты включений отделены от рендеринга имён типов (`TypeNameResolver`).

#include "transpiler/emit/emit_ctx.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "target/runtime_symbols.hpp"
#include "types/type_id.hpp"
#include <optional>
#include <string>
#include <string_view>

namespace trust {

class TypeIncludeCollector {
  public:
    explicit TypeIncludeCollector(CppEmitContext& ectx)
    : m_ectx(ectx) {}

    void collectLinkLib(const AstNodeAttr& node);
    void collectInclude(const AstNodeAttr& node);
    void recordRequiredInclude(std::string_view include, bool userInclude = false);
    void recordUsedType(TypeId type_id);
    void collectTypeIncludes();
    /// POD-проверка конкретной инстанциации Struct-шаблона (при первом использовании типа).
    void emitStructPodAsserts(MapperFile output_idx) const;
    /// static_assert-проверки интерфейсных границ native-шаблонов (эмиссия после POD-проверок).
    void emitNativeInterfaceAsserts(MapperFile output_idx) const;
    void recordRuntimeSymbolHeaders(RuntimeSymbolId id);
    void recordRuntimeSymbolsInText(std::string_view text);
    void emitCollectedIncludes(MapperFile output_idx);

  private:
    /// Регистрация POD-проверки при первом использовании типа ([determinism.reproducibility]: порядок объявлений).
    void recordStructPodAssert(TypeId id);
    /// Регистрация static_assert интерфейсных границ инстанцированного native-шаблона.
    void recordNativeInterfaceAsserts(TypeId id);

    CppEmitContext& m_ectx;
};

} // namespace trust
