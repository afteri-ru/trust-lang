// Слияние фрагментов прогонов: сущность, видимая в разных стандартах, получает диапазоны
// видимости. Ключ идентичности — `entityKey`: квалифицированное C++-имя + сигнатура.
#pragma once

#include <string>
#include <vector>

#include "trust_import/model.hpp"

namespace trust_import {

/// Итог слияния: модель модуля и признак успеха (ошибки невыразимых разрывов — в stderr).
struct MergeResult {
    bool ok = false;
    ImportModule module;
    std::vector<AttributeFinding> m_findings; ///< неперенесённые атрибуты, без повторов
};

/// Слияние фрагментов. `header_paths`/`module_path`/`links` задают шапку модуля, `availability`
/// — окна доступности заголовков и стандартов.
[[nodiscard]] MergeResult mergeFragments(const std::vector<Fragment>& fragments, const std::vector<std::string>& header_paths, const std::string& module_path,
                                         const std::vector<std::string>& links, const std::vector<CppStandard>& requested_standards,
                                         const std::vector<HeaderAvailability>& availability);

} // namespace trust_import