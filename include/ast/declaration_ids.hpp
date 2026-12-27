// Назначение `DeclId` объявлениям дерева ([identity.declaration-determinism]): единственный именованный путь — `assignDeclarationIds`.
// Идемпотентно: id определяется позицией объявления (pre-order) в модуле-владельце, а не счётчиком сессии.
#pragma once

#include "ast/token_base.hpp"
#include "location/decl_id.hpp"
#include "location/decl_node_index.hpp"

#include <string_view>
#include <vector>

namespace trust {

class DeclCppFacts;

/// Присвоить `DeclId` каждому объявлению (`VarDecl`/`FuncDecl`/`ClassDecl`/`RecordDecl`) дерева в
/// детерминированном pre-order порядке. `moduleLogicalName` — логическое имя модуля-владельца (стабильно
/// между прогонами). Повторный вызов на том же дереве даёт те же id (идемпотентность); порядок загрузки
/// независимых модулей на id не влияет.
/// `declFacts` (необязательный sink) — целевые C++-факты объявлений: временный носитель
/// `Decl::m_pendingNativeCppName` (заполнен конвертером Term→AST до появления id) переносится под ключ
/// `DeclId` и очищается; узлового ключа (адреса) нет — переиспользование адреса дало бы ложную привязку ([fact.owner]).
/// `declIndex` (необязательный sink) — производный индекс `DeclId → узел` для адресации объявлений
/// потребителями, у которых есть только id.
void assignDeclarationIds(const std::vector<AstNodePtr>& roots, std::string_view moduleLogicalName, DeclCppFacts* declFacts = nullptr,
                          DeclNodeIndex* declIndex = nullptr);

/// Есть ли уже назначенный `DeclId` хотя бы у одного объявления дерева (любой `ownerHash`):
/// предикат идемпотентности/проверки «идентичности назначены владельцем представления» ([identity.declaration-determinism]).
[[nodiscard]] bool hasAssignedDeclarationIds(const std::vector<AstNodePtr>& roots) noexcept;

/// Идентичность объявления узла ([identity.declaration-determinism]): `DeclId` носителя-объявления (`VarDecl`/`FuncDecl`/
/// `ClassDecl`/`RecordDecl`) либо `TypeDecl`-обёртки, когда она сама является объявлением (alias —
/// без объявления-ребёнка); у типа с телом id принадлежит объявлению-ребёнку. `DeclId{}`
/// (невалидный) — узел объявлением не является либо id не назначен (синтетика).
/// Адресная/текстовая идентичность не используется.
[[nodiscard]] DeclId declarationIdOf(const AstNodeBase& node) noexcept;

} // namespace trust
