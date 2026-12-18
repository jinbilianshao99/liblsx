#include "../tests/test_framework.h"
#include "DataTransfer/WebSocket.h"
#include "WebSocket/WebSocket.h" // v0.8.3 source compatibility

#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <type_traits>

#include <future>
#include <utility>

using namespace LSX_LIB::DataTransfer::WebSocket;
static_assert(std::is_same_v<LSX_LIB::WebSocket::Session, Session>);
using namespace std::chrono_literals;

namespace {
template<class T>
T take(Result<T> r) {
    if (r.isErr()) throw std::runtime_error(r.error().detail);
    return std::move(r.value());
}

void require(Result<void> r) {
    if (r.isErr()) throw std::runtime_error(r.error().detail);
}

template<class T>
void expectError(Result<T> r, ErrorCode code) {
    LSX_EXPECT_TRUE(r.isErr());
    LSX_EXPECT_EQ(r.error().code, code);
}

ClientOptions clientFor(const Listener& listener) {
    ClientOptions o;
    o.port = listener.port();
    o.session.timeout = 2s;
    return o;
}
} // namespace

LSX_TEST(WebSocket, RoundTripTextBinaryEmptyAndClose) {
    ServerOptions options;
    options.target = "/echo?mode=test";
    options.session.timeout = 2s;
    auto listener = take(Listener::listen(options));
    auto clientOptions = clientFor(listener);
    clientOptions.target = options.target;
    std::string binary(70000, '\0');
    binary[65536] = static_cast<char>(0xff);
    auto server = std::async(std::launch::async, [&] {
        auto session = take(listener.accept());
        auto text = take(session.receive());
        LSX_EXPECT_EQ(text.type, MessageType::Text);
        LSX_EXPECT_EQ(text.payload, u8"\u8bbe\u5907\u5728\u7ebf");
        require(session.sendText(text.payload));
        auto blob = take(session.receive());
        LSX_EXPECT_EQ(blob.type, MessageType::Binary);
        LSX_EXPECT_EQ(blob.payload, binary);
        require(session.sendBinary(blob.payload));
        auto empty = take(session.receive());
        LSX_EXPECT_EQ(empty.type, MessageType::Text);
        LSX_EXPECT_TRUE(empty.payload.empty());
        require(session.sendBinary({}));
        auto close = take(session.receive());
        LSX_EXPECT_EQ(close.type, MessageType::Closed);
        LSX_EXPECT_EQ(close.closeCode, 1000);
        LSX_EXPECT_TRUE(!session.isOpen());
    });

    auto client = take(Session::connect(clientOptions));
    require(client.sendText(u8"\u8bbe\u5907\u5728\u7ebf"));
    auto text = take(client.receive());
    LSX_EXPECT_EQ(text.type, MessageType::Text);
    LSX_EXPECT_EQ(text.payload, u8"\u8bbe\u5907\u5728\u7ebf");
    require(client.sendBinary(binary));
    auto blob = take(client.receive());
    LSX_EXPECT_EQ(blob.type, MessageType::Binary);
    LSX_EXPECT_EQ(blob.payload, binary);
    require(client.sendText({}));
    auto empty = take(client.receive());
    LSX_EXPECT_EQ(empty.type, MessageType::Binary);
    LSX_EXPECT_TRUE(empty.payload.empty());
    require(client.close());
    require(client.close());
    expectError(client.receive(), ErrorCode::NotOpen);
    server.get();
}

LSX_TEST(WebSocket, InvalidOptionsAndAcceptTimeout) {
    ClientOptions c;
    c.port = 0;
    expectError(Session::connect(c), ErrorCode::InvalidArgument);
    c.port = 1;
    c.target = "/bad\r\n";
    expectError(Session::connect(c), ErrorCode::InvalidArgument);

    ServerOptions s;
    s.session.maxMessageBytes = 0;
    expectError(Listener::listen(s), ErrorCode::InvalidArgument);
    s.session = {};
    s.session.timeout = 500ms;
    auto listener = take(Listener::listen(s));
    const auto port = listener.port();
    LSX_EXPECT_TRUE(port > 0);
    expectError(listener.accept(), ErrorCode::Timeout);
    LSX_EXPECT_EQ(listener.port(), port);
    auto route = clientFor(listener);
    auto server = std::async(std::launch::async, [&] {
        auto peer = take(listener.accept());
        LSX_EXPECT_EQ(take(peer.receive()).type, MessageType::Closed);
    });
    auto client = take(Session::connect(route));
    require(client.close());
    server.get();
    listener.close();
    LSX_EXPECT_EQ(listener.port(), 0);
    expectError(listener.accept(), ErrorCode::NotOpen);
}

LSX_TEST(WebSocket, PathAndOriginPolicy) {
    ServerOptions s;
    s.target = "/v1";
    s.allowedOrigin = "https://example.test";
    s.session.timeout = 2s;
    auto listener = take(Listener::listen(s));
    auto client = clientFor(listener);
    auto server = std::async(std::launch::async, [&] {
        auto result = listener.accept();
        LSX_EXPECT_TRUE(result.isErr());
        LSX_EXPECT_EQ(result.error().code, ErrorCode::Rejected);
        LSX_EXPECT_EQ(result.error().detail, "HTTP 404");
        result = listener.accept();
        LSX_EXPECT_TRUE(result.isErr());
        LSX_EXPECT_EQ(result.error().code, ErrorCode::Rejected);
        LSX_EXPECT_EQ(result.error().detail, "HTTP 403");
        auto accepted = take(listener.accept());
        LSX_EXPECT_EQ(take(accepted.receive()).type, MessageType::Closed);
    });
    expectError(Session::connect(client), ErrorCode::Rejected);
    client.target = s.target;
    expectError(Session::connect(client), ErrorCode::Rejected);
    client.origin = s.allowedOrigin;
    auto accepted = take(Session::connect(client));
    require(accepted.close());
    server.get();
}

LSX_TEST(WebSocket, EnforcesMessageLimitAndRejectsInvalidLocalText) {
    ServerOptions s;
    s.session.maxMessageBytes = 16;
    s.session.timeout = 2s;
    auto listener = take(Listener::listen(s));
    auto clientOptions = clientFor(listener);
    auto server = std::async(std::launch::async, [&] {
        auto session = take(listener.accept());
        auto exact = take(session.receive());
        LSX_EXPECT_EQ(exact.payload, std::string(16, 'x'));
        expectError(session.sendBinary(std::string(17, 'x')), ErrorCode::MessageTooLarge);
        expectError(session.receive(), ErrorCode::MessageTooLarge);
        LSX_EXPECT_TRUE(!session.isOpen());
    });
    auto client = take(Session::connect(clientOptions));
    expectError(client.sendText(std::string("\xc0\xaf", 2)), ErrorCode::InvalidArgument);
    require(client.sendText(std::string(16, 'x')));
    require(client.sendBinary(std::string(17, 'x')));
    auto close = take(client.receive());
    LSX_EXPECT_EQ(close.type, MessageType::Closed);
    LSX_EXPECT_EQ(close.closeCode, 1009);
    server.get();
}

LSX_TEST(WebSocket, ReceiveDeadlineClosesSession) {
    ServerOptions options;
    options.session.timeout = 2s;
    auto listener = take(Listener::listen(options));
    auto c = clientFor(listener);
    std::promise<void> idle;
    auto idleFuture = idle.get_future();
    auto server = std::async(std::launch::async, [&] {
        auto s = take(listener.accept());
        LSX_EXPECT_TRUE(idleFuture.wait_for(2s) == std::future_status::ready);
    });
    c.session.timeout = 250ms;
    auto client = take(Session::connect(c));
    auto result = client.receive();
    idle.set_value();
    expectError(std::move(result), ErrorCode::Timeout);
    LSX_EXPECT_TRUE(!client.isOpen());
    server.get();
}

LSX_TEST(WebSocket, ExplicitNumericRoute) {
    ServerOptions options;
    options.session.timeout = 2s;
    auto listener = take(Listener::listen(options));
    auto route = clientFor(listener);
    route.host = "example.test";
    route.connectAddress = "not-an-ip";
    expectError(Session::connect(route), ErrorCode::InvalidArgument);
    route.connectAddress = "127.0.0.1";
    auto server = std::async(std::launch::async, [&] {
        auto peer = take(listener.accept());
        LSX_EXPECT_EQ(take(peer.receive()).type, MessageType::Closed);
    });
    auto client = take(Session::connect(route));
    require(client.close());
    server.get();
}

LSX_TEST(WebSocket, HandshakeEofIsIo) {
    ServerOptions options;
    options.session.timeout = 2s;
    auto listener = take(Listener::listen(options));
    const auto fd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#ifdef _WIN32
    LSX_EXPECT_TRUE(fd != INVALID_SOCKET);
#else
    LSX_EXPECT_TRUE(fd >= 0);
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(listener.port());
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const int connected = ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    // A peer may leave before transmitting any HTTP bytes.
#ifdef _WIN32
    ::closesocket(fd);
#else
    ::close(fd);
#endif
    LSX_EXPECT_EQ(connected, 0);
    expectError(listener.accept(), ErrorCode::Io);
    LSX_EXPECT_TRUE(listener.port() != 0);
}

// Every length form must work in both directions (client masks, server does not).
LSX_TEST(WebSocket, PayloadLengthTransitions) {
    ServerOptions options;
    options.session.timeout = 4s;
    auto listener = take(Listener::listen(options));
    auto route = clientFor(listener);
    route.session.timeout = 4s;
    constexpr std::size_t sizes[] = {0, 1, 125, 126, 127, 65535, 65536};
    const auto payload = [](std::size_t size) {
        std::string bytes(size, '\0');
        for (std::size_t i = 0; i < size; ++i)
            bytes[i] = static_cast<char>(i % 251);
        return bytes;
    };
    auto server = std::async(std::launch::async, [&] {
        auto session = take(listener.accept());
        for (auto size : sizes) {
            auto msg = take(session.receive());
            LSX_EXPECT_EQ(msg.type, MessageType::Binary);
            LSX_EXPECT_EQ(msg.payload, payload(size));
            require(session.sendBinary(msg.payload));
        }
        LSX_EXPECT_EQ(take(session.receive()).type, MessageType::Closed);
    });
    auto client = take(Session::connect(route));
    for (auto size : sizes) {
        const auto bytes = payload(size);
        require(client.sendBinary(bytes));
        auto reply = take(client.receive());
        LSX_EXPECT_EQ(reply.type, MessageType::Binary);
        LSX_EXPECT_EQ(reply.payload, bytes);
    }
    require(client.close());
    server.get();
}

// Stopping the listener must not invalidate an accepted, moved session.
LSX_TEST(WebSocket, SessionOutlivesListenerAndServerInitiatesClose) {
    ServerOptions options;
    options.session.timeout = 3s;
    auto listener = take(Listener::listen(options));
    auto route = clientFor(listener);
    route.session.timeout = 3s;
    auto server = std::async(std::launch::async, [acceptor = std::move(listener)]() mutable {
        auto session = take(acceptor.accept());
        acceptor.close();
        LSX_EXPECT_EQ(acceptor.port(), 0);
        require(session.sendText(u8"ready \U0001f4e1"));
        require(session.sendBinary(std::string("b\0c", 3)));
        require(session.sendText("done"));
        require(session.close());
        LSX_EXPECT_TRUE(!session.isOpen());
    });
    auto client = take(Session::connect(route));
    Session incoming(std::move(client));
    auto hello = take(incoming.receive());
    LSX_EXPECT_EQ(hello.type, MessageType::Text);
    LSX_EXPECT_EQ(hello.payload, u8"ready \U0001f4e1");
    auto bytes = take(incoming.receive());
    LSX_EXPECT_EQ(bytes.type, MessageType::Binary);
    LSX_EXPECT_EQ(bytes.payload, std::string("b\0c", 3));
    auto end = take(incoming.receive());
    LSX_EXPECT_EQ(end.type, MessageType::Text);
    LSX_EXPECT_EQ(end.payload, "done");
    auto close = take(incoming.receive());
    LSX_EXPECT_EQ(close.type, MessageType::Closed);
    LSX_EXPECT_EQ(close.closeCode, 1000);
    LSX_EXPECT_TRUE(!incoming.isOpen());
    server.get();
}
