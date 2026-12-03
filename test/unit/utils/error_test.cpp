// Test file: public runtime error/abort helpers (trust/assert.hpp).
//   - trust::formatMessage - форматирование диагностического сообщения.
//   - _abort_ - печать в errs() и завершение через SIGABRT (в дочернем
//     процессе, с захватом stderr через pipe).

#include "trust/assert.hpp"

#include <gtest/gtest.h>

#include <csignal>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace {

// -- formatMessage -------------------------------------------

TEST(FormatMessageTest, PrefixBasenameAndArgs) {
    auto s = trust::formatMessage("/a/b/file.cpp", 42, "val={}", 7);
    EXPECT_EQ(s, "file.cpp:42: val=7");
}

TEST(FormatMessageTest, NoDirectory) {
    auto s = trust::formatMessage("file.cpp", 3, "msg");
    EXPECT_EQ(s, "file.cpp:3: msg");
}

TEST(FormatMessageTest, MultipleArgs) {
    auto s = trust::formatMessage("x", 1, "{} {} {}", "a", 2, "c");
    EXPECT_EQ(s, "x:1: a 2 c");
}

// -- _abort_ (дочерний процесс) ----------------------

// Запускает _abort_ в дочернем процессе, захватывая stderr через pipe.
// Возвращает raw wait-статус; текст stderr - в capturedErr.
int runAbort(const std::string& msg, bool trace, std::string& capturedErr) {
    int fds[2];
    if (::pipe(fds) != 0) {
        return -1;
    }
    pid_t pid = ::fork();
    if (pid == 0) {
        // Дочерний: перенаправляем stderr в pipe и вызываем _abort_.
        ::dup2(fds[1], STDERR_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        trust::_abort_("error_test.cpp", 0, msg, trace);
        ::_exit(0); // не достижимо (_abort_ завершает через std::_Exit)
    }
    ::close(fds[1]);
    char buf[4096];
    ssize_t n;
    while ((n = ::read(fds[0], buf, sizeof(buf))) > 0) {
        capturedErr.append(buf, static_cast<std::size_t>(n));
    }
    ::close(fds[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    return status;
}

TEST(AbortTest, PrintsMessageAndAborts) {
    std::string err;
    int status = runAbort("boom", false, err);
    // _abort_ завершается graceful (std::_Exit(EXIT_FAILURE)) БЕЗ SIGABRT/core-dump;
    // сообщение печатается в stderr, код возврата ненулевой.
    EXPECT_TRUE(WIFEXITED(status)) << "expected normally-exited child";
    EXPECT_EQ(WEXITSTATUS(status), EXIT_FAILURE);
    EXPECT_NE(err.find("boom"), std::string::npos);
}

TEST(AbortTest, TraceAddsBacktrace) {
    std::string err;
    int status = runAbort("boom", true, err);
    EXPECT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), EXIT_FAILURE);
    EXPECT_NE(err.find("boom"), std::string::npos);
    EXPECT_NE(err.find('#'), std::string::npos) << "backtrace should contain frames";
}

} // namespace
