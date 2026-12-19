#pragma once

// Статический анализатор рекурсивных/циклических ссылок в определениях полей классов -
// гарантия модели памяти (types/type/REFType.md §11.11: сильные циклические ссылки запрещены).
// Строит граф "record-тип держит record-тип" по полям (и базовым классам), где ребро несёт вид
// владения/вложения (inline value, unique-указатель, shared) и сообщает циклы:
//   * есть owning 'shared'-ребро            -> -Wrecursive-shared на каждое owning-поле участника
//     SCC (refcount-утечка; разрыв - weak);
//   * все рёбра 'unique'-указательные (>=2 типов) -> -Wrecursive-unique (взаимное эксклюзивное
//     владение неконструируемо: каждый обязан быть единственным владельцем другого);
//   * все рёбра inline (value / array / tuple / база) -> -Wrecursive-value (бесконечный размер типа).
// Смешанный цикл unique-указатель + value конструктивен (указатель рвёт размер) и НЕ диагностируется.
// Self-ссылка unique-указателем (`Node` владеет другим `Node`) - легальный owned-список, не цикл.
// Реализация - finalize-постпроход по реестру типов (все типы уже зарегистрированы, включая
// forward-доопределённые и шаблон-инстанциации). Диагностики - severity-опции (default Error).

#include "semantic/core/inline_hook.hpp"
#include "semantic/core/pass.hpp"
#include "ast/ast_nodes.hpp"
#include "location/decl_id.hpp"
#include "types/type_system.hpp"
#include "types/type_id.hpp"

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class RefCycleHook : public InlineAnalysisHook {
  public:
    explicit RefCycleHook(AnalysisContext& actx);

    [[nodiscard]] std::string_view name() const override { return "ref-cycle"; }

    void finalize() override;

  private:
    /// Вид ребра владения/вложения между record-типами.
    enum class EdgeKind {
        Inline,     ///< вложение по значению (value-поле, `:Array^`/std::array, tuple, база)
        HeapInline, ///< вложение через heap-контейнер (`:Array`=std::vector): элементы не inline (конечный размер)
        UniquePtr,  ///< эксклюзивное владение через указатель (unique<T,D>)
        Shared,     ///< совместное владение (shared/guarded AccessShared),
        Intrusive,  ///< intrusive-владение (счётчик в объекте; strong-ребро, цикл = утечка)
    };

    struct Edge {
        TypeId target;
        EdgeKind kind;
        /// Объявление поля-источника ребра (для owning-`shared`-ребра: диагностика выдаётся на
        /// это поле — свой диапазон). Невалиден у ребра базового класса/синтетических источников.
        DeclId fieldDecl{};
    };

    AnalysisContext& m_actx;
    /// Кэш рёбер по исходному record-типу (строится лениво).
    std::map<TypeId, std::vector<Edge>> m_adj;

    /// Рёбра исходящие из record-типа (кэш).
    const std::vector<Edge>& edgesOf(TypeId rec);
    /// Собирает рёбра из типа поля, рекурсивно спускаясь по структурным обёрткам
    /// (ref-вид, Array/Range/Tuple/native-template). kind - накопленный вид ребра.
    /// isConst - квалификатор ОБЪЯВЛЕННОГО поля (для `:Array^` -> inline std::array).
    /// origin - `DeclId` поля-источника (протаскивается сквозь вложенные обёртки).
    void collectHolds(TypeId type, EdgeKind kind, std::vector<Edge>& out, bool isConst = false, DeclId origin = DeclId{}) const;
    /// Плоское имя типа для сообщения.
    std::string typeName(TypeId id) const;
};

} // namespace trust
