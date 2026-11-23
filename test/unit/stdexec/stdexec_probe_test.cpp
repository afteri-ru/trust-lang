// Proves the std::execution (P2300) reference implementation (NVIDIA/stdexec) is wired into the
// project build: <stdexec/execution.hpp> resolves and the sender concept holds. Consumer
// integration (unifying the async/stdlib execution model on std::execution) is a separate task.
#include <stdexec/execution.hpp>

#include <gtest/gtest.h>

namespace trust {
namespace {

TEST(StdexecProbe, SenderConceptHolds) {
    static_assert(stdexec::sender<decltype(stdexec::just(42))>, "stdexec::just must model the sender concept");
    SUCCEED();
}

} // namespace
} // namespace trust