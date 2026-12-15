// Контракт линковки generated-программы: разрешение `[[artifact]]`/`[[link.headers]]`
// манифестов пакетов в флаги компоновки и include-пути.
// Владелец модели — `package/manifest.hpp`; здесь — только ПРОЕКЦИЯ манифеста в план линковки.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace trust::toolchain {

/// План линковки, вычисленный из манифестов провайдеров ОДИН раз на сборку.
struct LinkPlan {
    /// Флаги компоновки в порядке разрешения: `-l<name>`, package-relative пути к `.a/.so`.
    std::vector<std::string> libs;
    /// Флаги, которые должны попасть и в компиляцию, и в компоновку (`-pthread` и т.п.).
    std::vector<std::string> linkOptions;
    /// Дополнительные include-пути (package-relative, относительно каталога сборки).
    std::vector<std::string> includes;
    /// Package-relative C++-источники (`kind = "source"`), компилируемые вместе с программой.
    std::vector<std::string> sources;
};

/// Разрешает план линковки для реально использованных заголовков и логических библиотек.
/// `root` — каталог сборки (для package-relative путей `packages/<pkg>-<md5>/...`),
/// `stdlib_root` — распакованный stdlib (владелец линковочного контракта stdlib),
/// `headers` — пути `#include`, реально использованные кодом,
/// `linkLibs` — логические имена из `@[link("...")@]`. Неизвестное логическое имя — системная
/// библиотека `-l<name>`. false + out_error: дубль провайдера, неизвестный kind/capability,
/// отсутствующий package-relative файл.
bool resolveLinkPlan(const std::filesystem::path& root, const std::filesystem::path& stdlib_root, const std::vector<std::string>& headers,
                     const std::vector<std::string>& linkLibs, LinkPlan& out, std::string& out_error);

} // namespace trust::toolchain