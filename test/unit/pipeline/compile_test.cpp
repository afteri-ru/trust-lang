#include "pipeline/pipeline.hpp"
#include "toolchain/build.hpp"
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include "test_data.hpp"

using namespace trust;

namespace {

// Временная директория для тестовых файлов - внутри _build/test_data,
// фиксированная (уникальные временные имена не используются).
struct TestDir {
    std::string path;

    TestDir() { path = trust::test::makeTestDataDir("compile_test").string(); }

    ~TestDir() {
        // files are left for debugging on failure
    }

    std::string srcPath() const { return path + "/input.src"; }

    std::string objPath() const { return path + "/input.o"; }
    std::string libPath() const { return path + "/input.a"; }
    std::string soPath() const { return path + "/input.so"; }
    std::string exePath() const { return path + "/input"; }

    std::string cpptPath() const { return path + "/input.cppt"; }
    std::string trustPath() const { return path + "/input.src_map"; }
    std::string makefilePath() const { return path + "/Makefile"; }
    std::string buildConfPath() const { return path + "/build.conf"; }

    void writeSrc() const {
        std::ofstream ofs(srcPath());
        ofs << "x := 42;\n";
    }

    void writeExeSrc() const {
        std::ofstream ofs(srcPath());
        ofs << "{% int input__main__() { return 42; } %}\n";
    }
};

} // anonymous namespace

// -- Единый builder main-обёртка (buildEntryMainSource): используется многофайловым путём
