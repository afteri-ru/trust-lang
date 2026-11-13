// Контракт чтения LSP-пакета: «нет ввода» (закрытие транспорта) и «битый JSON» — РАЗНЫЕ
// состояния. Слитый null-json завершал сервер на одном некорректном пакете клиента.
#include "lsp/lsp_protocol.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>

namespace {

class StubInputTransport : public trust::transport::Transport {
  public:
    std::string input;

    std::string readPacket() override { return input; }
    void send(const std::string& /*payload*/) override {}
};

TEST(LspProtocol, EmptyInputIsEndOfStream) {
    StubInputTransport transport;
    EXPECT_EQ(readLspPacket(transport).status, LspPacketStatus::kNoData);
}

TEST(LspProtocol, MalformedBodyIsClientErrorNotEndOfStream) {
    StubInputTransport transport;
    transport.input = "{\"jsonrpc\": \"2.0\", oops";
    const LspPacket packet = readLspPacket(transport);
    EXPECT_EQ(packet.status, LspPacketStatus::kMalformed);
    EXPECT_TRUE(packet.message.is_null());
}

TEST(LspProtocol, ValidObjectIsParsed) {
    StubInputTransport transport;
    transport.input = "{\"jsonrpc\": \"2.0\", \"id\": 7, \"method\": \"initialize\"}";
    const LspPacket packet = readLspPacket(transport);
    EXPECT_EQ(packet.status, LspPacketStatus::kOk);
    EXPECT_EQ(packet.message.value("id", 0), 7);
}

} // namespace