#pragma once

// Предикат-факт «объявление задаёт сущность определением»: тело функции либо инициализатор
// переменной. Единственное определение предиката: module_loader (нужен ли модулю собственный `.cppt`,
// контракт интерфейса «declared but not defined») и pipeline (коллизии экспорта) читают его, а не
// пересобирают из полей узла.

#include "ast/ast_nodes.hpp"

namespace trust {

/// Объявление задаёт сущность определением: тело функции либо инициализатор переменной.
/// Тела record/class — отдельная форма (`isRecordTypeDecl` в module_loader), их определение
/// зависит от контракта интерфейса файла, а не только от наличия тела.
[[nodiscard]] inline bool definesEntity(const AstNodeBase& node) noexcept {
    if (node.is<FuncDecl>()) {
        return node.as<FuncDecl>()->hasBody();
    }
    if (node.is<VarDecl>()) {
        return node.as<VarDecl>()->m_initializer != nullptr;
    }
    return false;
}

} // namespace trust