// Генерация текста интерфейсного модуля TrustLang. Нативные классы/типы выводятся формой `::=`;
// `@[include]`/`@[link]`/`@[cpp_std]` и перенесённые атрибуты ставятся отдельными строками
// перед объявлением.
#pragma once

#include <string>
#include <vector>

#include "trust_import/model.hpp"

namespace trust_import {

/// Правило проекции члена C++: явное исключение непредставимого члена и/или синтез wrapper-члена
/// с нативной привязкой. Ключ — C++ владелец (`ns::Cls`) и имя члена.
struct ProjectionRule {
    enum class Kind { Exclude, Wrapper };
    Kind m_kind = Kind::Exclude;
    std::string m_owner;
    std::string m_member;
    std::string m_declaration; ///< для Wrapper: строка trust-объявления члена (без отступа)
    std::string m_comment;     ///< для Wrapper: поясняющий ##-комментарий
};

/// Параметры вывода.
struct EmitOptions {
    bool m_emit_full_ranges = false;           ///< писать `cpp_std` даже для полного покрытия
    std::vector<ProjectionRule> m_projections; ///< явные правила проекций (пусто — без правил)
};

/// Текст модуля `.src`.
[[nodiscard]] std::string emitModule(const ImportModule& module, const EmitOptions& options);

} // namespace trust_import