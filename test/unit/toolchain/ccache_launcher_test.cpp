// Тест резолвера ccache-launcher'а для generated-сборки (toolchain::resolveCcacheLauncher).
// Контракт: явное выключение важнее всего; затем явные пути TRUST_CCACHE/CCACHE; затем
// запечённый путь — только если он реально исполняем; иначе пусто (сборка без кэша).
#include "toolchain/build.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include <unistd.h>

namespace {

namespace fs = std::filesystem;

using trust::toolchain::resolveCcacheLauncher;

// RAII: выставляет/снимает переменную окружения, восстанавливая прежнее значение.
class ScopedEnv {
  public:
    ScopedEnv(const char* name, const char* value)
    : m_name(name) {
        if (const char* previous = std::getenv(name); previous != nullptr) {
            m_previous = previous;
            m_had_previous = true;
        }
        if (value != nullptr) {
            ::setenv(name, value, 1);
        } else {
            ::unsetenv(name);
        }
    }
    ~ScopedEnv() {
        if (m_had_previous) {
            ::setenv(m_name.c_str(), m_previous->c_str(), 1);
        } else {
            ::unsetenv(m_name.c_str());
        }
    }
    ScopedEnv(const ScopedEnv&) = delete;
    ScopedEnv& operator=(const ScopedEnv&) = delete;

  private:
    std::string m_name;
    std::optional<std::string> m_previous;
    bool m_had_previous = false;
};

// Временный исполняемый файл (проверка «baked исполняем»).
class ExecutableFile {
  public:
    ExecutableFile() {
        m_dir = fs::temp_directory_path() / ("trust-ccache-test-" + std::to_string(::getpid()));
        fs::create_directories(m_dir);
        m_path = m_dir / "ccache";
        {
            std::ofstream ofs(m_path);
            ofs << "#!/bin/sh\nexit 0\n";
        }
        fs::permissions(m_path, fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec);
    }
    ~ExecutableFile() {
        std::error_code ec;
        fs::remove_all(m_dir, ec);
    }
    ExecutableFile(const ExecutableFile&) = delete;
    ExecutableFile& operator=(const ExecutableFile&) = delete;

    const fs::path& path() const { return m_path; }

  private:
    fs::path m_dir;
    fs::path m_path;
};

// Снимает все три влияющие переменные, чтобы тест не зависел от окружения прогона.
class ClearCcacheEnv {
  public:
    ClearCcacheEnv()
    : m_use("TRUST_USE_CCACHE", nullptr)
    , m_trust("TRUST_CCACHE", nullptr)
    , m_ccache("CCACHE", nullptr) {}

  private:
    ScopedEnv m_use;
    ScopedEnv m_trust;
    ScopedEnv m_ccache;
};

TEST(ToolchainCcacheLauncherTest, DisabledValuesReturnEmpty) {
    ClearCcacheEnv clear;
    ScopedEnv trustCache("TRUST_CCACHE", "/explicit/ccache");
    for (const char* off : {"off", "OFF", "0", "false", "False", "no"}) {
        ScopedEnv use("TRUST_USE_CCACHE", off);
        EXPECT_TRUE(resolveCcacheLauncher("/explicit/ccache").empty()) << off;
    }
}

TEST(ToolchainCcacheLauncherTest, TrustCcacheWinsOverCcache) {
    ClearCcacheEnv clear;
    ScopedEnv trustCache("TRUST_CCACHE", "/explicit/trust-ccache");
    ScopedEnv ccache("CCACHE", "/explicit/ccache");
    EXPECT_EQ(resolveCcacheLauncher(""), "/explicit/trust-ccache");
}

TEST(ToolchainCcacheLauncherTest, CcacheEnvUsedWhenTrustUnset) {
    ClearCcacheEnv clear;
    ScopedEnv ccache("CCACHE", "/explicit/ccache");
    EXPECT_EQ(resolveCcacheLauncher(""), "/explicit/ccache");
}

TEST(ToolchainCcacheLauncherTest, BakedUsedWhenExecutable) {
    ClearCcacheEnv clear;
    ExecutableFile exe;
    EXPECT_EQ(resolveCcacheLauncher(exe.path().string()), exe.path().string());
}

TEST(ToolchainCcacheLauncherTest, BakedIgnoredWhenNotExecutable) {
    ClearCcacheEnv clear;
    EXPECT_TRUE(resolveCcacheLauncher("/nonexistent/path/to/ccache").empty());
}

TEST(ToolchainCcacheLauncherTest, EmptyWhenNothingResolved) {
    ClearCcacheEnv clear;
    EXPECT_TRUE(resolveCcacheLauncher("").empty());
}

} // namespace