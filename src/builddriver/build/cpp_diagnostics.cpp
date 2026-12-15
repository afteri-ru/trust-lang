// Разбор JSON-вывода C++-компилятора (`-fdiagnostics-format=json`, GCC): массив(ы) диагностик с
// полями kind/message/option/locations[].caret{file,line,column}/children.
#include "builddriver/build/cpp_diagnostics.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <cstddef>
#include <string_view>
#include <utility>

namespace trust {

namespace {

/// Уровень из вывода компилятора; неизвестное имя не подавляется и трактуется как error.
Severity cppSeverityFromName(std::string_view name) {
    if (const auto parsed = severityFromName(name)) {
        return *parsed;
    }
    return Severity::Error;
}

/// Байтовый столбец позиции JSON-локации (gcc пишет byte-column/column/display-column).
std::uint32_t positionColumn(const nlohmann::json& pos) {
    if (pos.contains("byte-column") && pos["byte-column"].is_number_unsigned()) {
        return pos["byte-column"].get<std::uint32_t>();
    }
    if (pos.contains("column") && pos["column"].is_number_unsigned()) {
        return pos["column"].get<std::uint32_t>();
    }
    return 0;
}

/// Первая позиция локации: caret либо start.
const nlohmann::json* locationPosition(const nlohmann::json& loc) {
    if (loc.contains("caret")) {
        return &loc["caret"];
    }
    if (loc.contains("start")) {
        return &loc["start"];
    }
    return nullptr;
}

/// Преобразование одного JSON-объекта диагностики в запись (рекурсивно по children).
CppDiagnostic diagnosticFromJson(const nlohmann::json& obj) {
    CppDiagnostic diag;
    diag.severity = cppSeverityFromName(obj.value("kind", std::string()));
    diag.message = obj.value("message", std::string());
    diag.option = obj.value("option", std::string());
    if (obj.contains("locations") && obj["locations"].is_array() && !obj["locations"].empty()) {
        const nlohmann::json* pos = locationPosition(obj["locations"][0]);
        if (pos != nullptr) {
            diag.file = pos->value("file", std::string());
            diag.line = pos->value("line", 0u);
            diag.column = positionColumn(*pos);
        }
    }
    if (obj.contains("children") && obj["children"].is_array()) {
        for (const nlohmann::json& child : obj["children"]) {
            if (child.is_object()) {
                diag.children.push_back(diagnosticFromJson(child));
            }
        }
    }
    return diag;
}

/// Пропустить байты до ближайшего открывающего JSON-символа. false — больше нет.
bool seekJsonStart(std::string_view text, std::size_t& pos) {
    while (pos < text.size() && text[pos] != '[' && text[pos] != '{') {
        ++pos;
    }
    return pos < text.size();
}

/// Границы верхнеуровневого JSON-значения от `pos` (учёт строк и экранирования). false — не найдено.
bool jsonValueEnd(std::string_view text, std::size_t start, std::size_t& end) {
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
            continue;
        }
        if (c == '"') {
            inString = true;
        } else if (c == '[' || c == '{') {
            ++depth;
        } else if (c == ']' || c == '}') {
            --depth;
            if (depth == 0) {
                end = i + 1;
                return true;
            }
        }
    }
    return false;
}

} // namespace

std::vector<CppDiagnostic> parseCppDiagnosticsJson(std::string_view compilerOutput) {
    std::vector<CppDiagnostic> result;
    std::size_t pos = 0;
    while (seekJsonStart(compilerOutput, pos)) {
        std::size_t end = 0;
        if (!jsonValueEnd(compilerOutput, pos, end)) {
            break;
        }
        const nlohmann::json value = nlohmann::json::parse(compilerOutput.substr(pos, end - pos), nullptr, /*allow_exceptions=*/false);
        pos = end;
        if (value.is_discarded()) {
            continue; // не-JSON фрагмент (напр. `[Makefile:12: target]` в строке make) — пропускаем.
        }
        if (value.is_array()) {
            for (const nlohmann::json& entry : value) {
                if (entry.is_object()) {
                    result.push_back(diagnosticFromJson(entry));
                }
            }
        } else if (value.is_object()) {
            result.push_back(diagnosticFromJson(value));
        }
    }
    return result;
}

namespace {

/// URI clang (`file:///abs/path`) → путь файла: снять схему `file://`, декодировать `%XX`.
std::string uriToPath(const std::string& uri) {
    std::string path = uri;
    const std::string scheme = "file://";
    if (path.rfind(scheme, 0) == 0) {
        path = path.substr(scheme.size());
    }
    std::string out;
    out.reserve(path.size());
    for (std::size_t i = 0; i < path.size(); ++i) {
        const auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            return c - 'A' + 10;
        };
        if (path[i] == '%' && i + 2 < path.size() && std::isxdigit(static_cast<unsigned char>(path[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(path[i + 2]))) {
            out.push_back(static_cast<char>(hex(path[i + 1]) * 16 + hex(path[i + 2])));
            i += 2;
        } else {
            out.push_back(path[i]);
        }
    }
    return out;
}

/// Файл результата SARIF: `artifactLocation.uri`, иначе — `runs[0].artifacts[index].location.uri`.
std::string sarifResultFile(const nlohmann::json& physical, const nlohmann::json& run) {
    if (physical.contains("artifactLocation") && physical["artifactLocation"].is_object()) {
        const nlohmann::json& art = physical["artifactLocation"];
        if (art.contains("uri") && art["uri"].is_string()) {
            return uriToPath(art["uri"].get<std::string>());
        }
        if (art.contains("index") && art["index"].is_number_unsigned() && run.contains("artifacts") && run["artifacts"].is_array() &&
            art["index"].get<std::size_t>() < run["artifacts"].size()) {
            const nlohmann::json& entry = run["artifacts"][art["index"].get<std::size_t>()];
            if (entry.contains("location") && entry["location"].contains("uri") && entry["location"]["uri"].is_string()) {
                return uriToPath(entry["location"]["uri"].get<std::string>());
            }
        }
    }
    return {};
}

} // namespace

std::vector<CppDiagnostic> parseCppDiagnosticsSarif(std::string_view compilerOutput) {
    std::vector<CppDiagnostic> result;
    std::size_t pos = 0;
    while (seekJsonStart(compilerOutput, pos)) {
        std::size_t end = 0;
        if (!jsonValueEnd(compilerOutput, pos, end)) {
            break;
        }
        const nlohmann::json doc = nlohmann::json::parse(compilerOutput.substr(pos, end - pos), nullptr, /*allow_exceptions=*/false);
        pos = end;
        if (doc.is_discarded() || !doc.contains("runs") || !doc["runs"].is_array() || doc["runs"].empty()) {
            continue;
        }
        const nlohmann::json& run = doc["runs"][0];
        if (!run.contains("results") || !run["results"].is_array()) {
            continue;
        }
        for (const nlohmann::json& entry : run["results"]) {
            if (!entry.is_object()) {
                continue;
            }
            CppDiagnostic diag;
            diag.severity = cppSeverityFromName(entry.value("level", std::string()));
            if (entry.contains("message") && entry["message"].is_object()) {
                diag.message = entry["message"].value("text", std::string());
            }
            diag.option = entry.value("ruleId", std::string());
            diag.column_in_code_points = true;
            if (entry.contains("locations") && entry["locations"].is_array() && !entry["locations"].empty()) {
                const nlohmann::json& loc = entry["locations"][0];
                if (loc.contains("physicalLocation") && loc["physicalLocation"].is_object()) {
                    const nlohmann::json& phys = loc["physicalLocation"];
                    diag.file = sarifResultFile(phys, run);
                    if (phys.contains("region") && phys["region"].is_object()) {
                        diag.line = phys["region"].value("startLine", 0u);
                        diag.column = phys["region"].value("startColumn", 0u);
                    }
                }
            }
            result.push_back(std::move(diag));
        }
    }
    return result;
}

} // namespace trust
