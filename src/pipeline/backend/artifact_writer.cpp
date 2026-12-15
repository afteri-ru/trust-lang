#include "pipeline/backend/artifact_writer.hpp"

#include "utils/utils.hpp"

#include <fstream>
#include <string_view>

namespace trust {

bool writeTextArtifact(const std::filesystem::path& path, std::string_view text, std::string_view label) {
    std::ofstream ofs(path);
    if (!ofs) {
        trust::errs() << "error: cannot write " << label << ": " << path << "\n";
        return false;
    }
    ofs << text;
    trust::errs() << "info: wrote " << label << ": " << path << "\n";
    return true;
}

} // namespace trust
