#pragma once

// Рендеринг C++-имени типа: разбор AST-аннотации, активные template-параметры, выбор C++-формы
// по TypeId. Побочные эффекты включений делегируются TypeIncludeCollector.

#include "transpiler/emit/emit_ctx.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/types.hpp"
#include "types/type_id.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace trust {

class TypeIncludeCollector;

class TypeNameResolver {
  public:
    TypeNameResolver(CppEmitContext& ectx, TypeIncludeCollector& includes)
    : m_ectx(ectx)
    , m_includes(includes) {}

    bool isRecordTemplateAnnotation(const AstNodeBase* type_node) const;
    std::optional<std::string> emitTypeName(TypeId type_id);
    std::optional<std::string> emitTypeName(QualType state);
    /// C++-имя типа из AST-аннотации. `nullopt` — узел не является аннотацией типа (нет факта);
    /// неразрешённая/невыразимая аннотация — ICE ([codegen.not-validator]).
    std::optional<std::string> emitTypeNameForNode(const AstNodeBase* type_node);
    using CppTypeName = std::pair<std::string, std::string_view>;
    /// C++-имя типа или ICE ([codegen.not-validator]: невыразимый тип в валидной программе недостижим).
    CppTypeName resolveCppTypeId(TypeId type_id);
    CppTypeName resolveCppTypeId(QualType state);

    /// C++-имя обёртки вида ссылки над готовым C++-именем pointee (шаблон — целевой факт `target`;
    /// единый владелец спэллинга — `refTypeCppName`). Для типов, чей владелец не представлен TypeId
    /// (например, pointee образца рантайм-проверки).
    std::string refWrapperName(RefType kind, std::string_view pointeeCpp) const;

    /// Приводит identity к рантайм-форме для границы контракта `trust::Any`: у встроенных типов
    /// (и их прозрачных алиасов) identity — только TypeKind (registry_index = 0), т.к. слот
    /// реестра компилятора в рантайме не воспроизводим; у пользовательских (номинальных) типов
    /// index входит в identity и сохраняется. Квалификаторы (const/inferred) сохраняются всегда.
    QualType toRuntimeType(QualType state) const;

    /// C++-имя материализуемого `Any` — ЕДИНЫЙ источник (реализация из `builtin/any.src` через
    /// declaredCppName); без реализации — FAULT (провайдер-гейт обязан отработать до кодогена).
    std::string anyTypeName();

  private:
    using CppTypeNameResult = CppTypeName;

    CppTypeNameResult resolveViaPrinter(QualType state, TypeId type_id, TypeId canonical, std::optional<RefType> refKind);
    CppTypeNameResult renderSimple(QualType state, TypeId type_id, TypeId canonical, std::optional<RefType> refKind);
    CppTypeNameResult renderTensor(QualType state, TypeId canonical, std::optional<RefType> refKind);
    CppTypeNameResult renderTuple(QualType state, TypeId canonical, std::optional<RefType> refKind);
    CppTypeNameResult renderTypeSet(QualType state, TypeId canonical, std::optional<RefType> refKind);
    CppTypeNameResult renderNominal(QualType state, TypeId canonical);
    CppTypeNameResult renderRecord(QualType state, TypeId canonical);
    CppTypeNameResult renderNativeTemplate(QualType state, TypeId canonical, std::optional<RefType> refKind);
    /// Квалификатор ТИПА (top-level `^`/`@[const@]`) — лидирующий `const ` (для любой категории, как
    /// `CppTypeRenderer::render(QualType)`). НЕ путать с pointee-const (bit 26), который применяет
    /// `wrapRefKind`/`printCppName`. C++ стирает top-level const by-value параметра из типа функции
    /// ([dcl.fct]/5), поэтому эмиссия во всех случаях безвредна и единообразна.
    static std::string applyValueConst(const QualType& state, std::string name);
    std::string wrapRefKind(std::optional<RefType> refKind, std::string base, TypeId canonical);

    CppEmitContext& m_ectx;
    TypeIncludeCollector& m_includes;
};

} // namespace trust
