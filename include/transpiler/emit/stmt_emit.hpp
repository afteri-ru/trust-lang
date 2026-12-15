#pragma once

// Компонент кодогенерации: StmtEmitter. Разделяет CppEmitContext с драйвером CppTranspiler;
// рекурсия/вызовы других компонентов идут через драйвер (friend).

#include "transpiler/emit/emit_ctx.hpp"
#include "ast/ast_nodes.hpp"
#include "location/location.hpp"
#include "types/type_id.hpp"
#include "target/runtime_symbols.hpp"
#include "types/intrinsics.hpp"
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace trust {

class CppTranspiler;

class StmtEmitter {
  public:
    explicit StmtEmitter(CppEmitContext& ectx, CppTranspiler& driver)
    : m_ectx(ectx)
    , m_driver(driver) {}
    void emitBlockBodyToFile(const std::vector<AstNodePtr>& body, MapperRange blockRange, MapperFile output_idx, bool mapBlock,
                             const std::string& beforeCloseLabel, const std::string& afterOpen, const std::vector<AstNodePtr>* preTrust = nullptr,
                             const std::vector<AstNodePtr>* postTrust = nullptr);
    void generateIfToFile(const IfStmt& node, MapperFile output_idx, bool continuation = false);
    void generateWhileToFile(const WhileStmt& node, MapperFile output_idx);
    void generateDoWhileToFile(const DoWhileStmt& node, MapperFile output_idx);
    void generateMatchToFile(const MatchStmt& node, MapperFile output_idx);
    void generateWithToFile(const WithStmt& node, MapperFile output_idx);
    void emitCompoundScope(const ScopeBlock& n);
    void emitNamespaceScope(const ScopeBlock& n, const std::string& name);

    /// Целочисленный тип (kIntegers/kUnsigned/kLogical) после канонизации.
    bool isIntegralTypeId(TypeId tid) const;
    /// Можно ли эмитировать match как C++ switch: значение - целое (шаблоны - целые литералы)
    /// ИЛИ enum с целочисленным типом значений и всеми шаблонами-членами, разрешимыми в константы.
    bool canEmitMatchSwitch(const MatchStmt& node) const;
    /// Скалярная C++-константа для enum-шаблона `Color.RED` (из EnumTypeData + memberValueCpp).
    /// std::nullopt - не enum-член / не разрешимо. Только для switch (статическая case-метка).
    std::optional<std::string> enumMemberConstant(const AstNodeBase* pattern) const;
    /// Эмиссия switch-ветки (scrutinee-временная уже создана lowering; `tmp` - её C++-имя,
    /// `valueType` - её тип из VarDecl::inferredType; enumValue - switch по tmp.value).
    void emitMatchSwitch(const MatchStmt& node, const std::string& tmp, TypeId valueType, MapperFile output_idx);
    /// Эмиссия if/else-if/else веток (значение уже посчитано в `tmp`).
    /// `matcherCpp` - C++-символ переопределённой функции сравнения @[matcher(...)@] (непусто -
    /// в каждой ветке эмитится matcher(tmp, pattern) вместо (tmp == pattern)).
    void emitMatchIfElse(const MatchStmt& node, const std::string& tmp, bool typeMatch, const std::string& matcherCpp, MapperFile output_idx);
    /// Эмитит объявление синтетической временной VarDecl (созданной LOWERING): `<const?> <CppType>
    /// <c_name> = <initializer>;` + перевод строки. Без собственного source-map (у синтетического узла
    /// невалидный range, mapStart это запрещает; вызывающий мапит общим MapperScope). Возвращает
    /// C++-имя переменной или "" (тип не сформирован - вызывающий выдаёт диагностику).
    /// Эмитит синтетическую VarDecl-временную (создана анализатором/lowering) и возвращает её
    /// C++-имя. Тип обязателен (`vd.inferredType`); исключение — Locker-темп (`trust_cap_`), эмитится auto.
    std::string emitSyntheticVar(const VarDecl& vd, MapperFile output_idx);
    void visit_ScopeBlock(const ScopeBlock& n);
    void visit_DestructureDecl(const DestructureDecl& n);
    void emitDestructureDict(const DestructureDecl& n);
    void emitDestructureTuple(const DestructureDecl& n);
    void visit_ReturnStmt(const JumpStmt& n);
    void visit_ThrowStmt(const JumpStmt& n);
    void visit_CoroutineYield(const JumpStmt& n);
    /// `|**| (a, b)` / `|***| (a, b)` — ожидание набора: `co_await trust::when_all/when_any(...)`.
    void visit_When(const Sequence& n);
    void visit_BreakStmt(const JumpStmt& n);
    void visit_ContinueStmt(const JumpStmt& n);
    void visit_GotoStmt(const LabelRef& n);
    void visit_LabelStmt(const LabelRef& n);
    void visit_SemicolonStmt(const SemicolonStmt& n);
    void visit_IfStmt(const IfStmt& n);
    void visit_WhileStmt(const WhileStmt& n);
    void visit_DoWhileStmt(const DoWhileStmt& n);
    void visit_MatchingStmt(const MatchStmt& n);
    void visit_WithStmt(const WithStmt& n);
    void visit_AssignmentStmt(const AstNodeAttr&);
    void visit_BlockStmt(const AstNodeAttr&);
    void visit_ThenBlock(const AstNodeAttr&);
    void visit_ElseBlock(const AstNodeAttr&);
    void visit_WhileElseBlock(const AstNodeAttr&);
    void visit_TryCatchStmt(const TryCatchStmt&);
    void visit_CatchBlock(const CatchBlock&);
    void visit_MatchingCase(const AstNodeAttr&);
    void visit_MatchingElseBlock(const AstNodeAttr&);

  private:
    /// RAII-страж ветки finally: эмитит локальную лямбду с телом finally и объект, чей деструктор
    /// вызывает лямбду при любом выходе (нормальном/return/throw) до разрушения ранее объявленных
    /// объектов. Один механизм для `try`-finally и `with`-finally.
    void emitFinallyGuard(const AstNodePtr& finallyNode);
    /// Эмитит только лямбду с телом finally (тело мапится ОДИН раз). Возвращает C++-имя лямбды.
    std::string emitFinallyLambda(const AstNodePtr& finallyNode);
    /// Эмитит объект-страж, вызывающий лямбду `fn` из деструктора.
    void emitFinallyGuardObject(const std::string& fn);

    CppEmitContext& m_ectx;
    CppTranspiler& m_driver;
    std::size_t m_finallySeq{0};
    /// Глубина вложенности ветвей `catch` во время эмиссии: `%|%` (rethrow → C++ `throw;`)
    /// допустим только внутри `catch` (активное исключение).
    std::size_t m_catchDepth{0};
};

} // namespace trust
