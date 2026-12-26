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

#include <condition_variable>
#include <cstring>
#include <future>
#include <mutex>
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

LSX_TEST(WebSocket, ReceiveIdleTimeoutKeepsSession) {
    ServerOptions options;
    options.session.timeout = 2s;
    auto listener = take(Listener::listen(options));
    auto c = clientFor(listener);
    std::promise<void> sendLater;
    auto sendFuture = sendLater.get_future();
    auto server = std::async(std::launch::async, [&] {
        auto s = take(listener.accept());
        LSX_EXPECT_TRUE(sendFuture.wait_for(2s) == std::future_status::ready);
        require(s.sendText("after-idle"));
        LSX_EXPECT_EQ(take(s.receive()).type, MessageType::Closed);
    });
    c.session.timeout = 250ms;
    auto client = take(Session::connect(c));
    auto result = client.receive();
    expectError(std::move(result), ErrorCode::Timeout);
    LSX_EXPECT_TRUE(client.isOpen());
    sendLater.set_value();
    auto msg = take(client.receive());
    LSX_EXPECT_EQ(msg.type, MessageType::Text);
    LSX_EXPECT_EQ(msg.payload, "after-idle");
    require(client.close());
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

LSX_TEST(WebSocket, PingCustomCloseAndByteStreamAttach) {
    // Pair of in-memory synchronous ByteStreams for testing wss://-style attachment.
    struct Pipe {
        std::mutex mtx;
        std::condition_variable cv;
        std::string data;
        bool closed = false;
    };
    struct MemStream : ByteStream {
        std::shared_ptr<Pipe> rx, tx;
        bool open = true;
        MemStream(std::shared_ptr<Pipe> r, std::shared_ptr<Pipe> t) : rx(std::move(r)), tx(std::move(t)) {}
        bool isOpen() const noexcept override { return open && !tx->closed; }
        void close() noexcept override {
            open = false;
            std::lock_guard<std::mutex> lock(tx->mtx);
            tx->closed = true;
            tx->cv.notify_all();
            std::lock_guard<std::mutex> rlock(rx->mtx);
            rx->closed = true;
            rx->cv.notify_all();
        }
        Result<void> waitReadable(std::chrono::steady_clock::time_point deadline) override {
            std::unique_lock<std::mutex> lock(rx->mtx);
            if (!rx->cv.wait_until(lock, deadline, [&] { return !rx->data.empty() || rx->closed; })) {
                return LSX_LIB::Result::Err(Error{ErrorCode::Timeout, "timeout"});
            }
            return {};
        }
        Result<std::size_t> readSome(void* dst, std::size_t cap, std::chrono::steady_clock::time_point deadline) override {
            std::unique_lock<std::mutex> lock(rx->mtx);
            if (!rx->cv.wait_until(lock, deadline, [&] { return !rx->data.empty() || rx->closed; })) {
                return LSX_LIB::Result::Err(Error{ErrorCode::Timeout, "timeout"});
            }
            if (rx->data.empty()) return LSX_LIB::Result::Err(Error{ErrorCode::Io, "closed"});
            const std::size_t n = (std::min)(cap, rx->data.size());
            std::memcpy(dst, rx->data.data(), n);
            rx->data.erase(0, n);
            return LSX_LIB::Result::Ok(n);
        }
        Result<void> writeAll(const void* src, std::size_t len, std::chrono::steady_clock::time_point) override {
            std::lock_guard<std::mutex> lock(tx->mtx);
            if (tx->closed) return LSX_LIB::Result::Err(Error{ErrorCode::Io, "closed"});
            tx->data.append(static_cast<const char*>(src), len);
            tx->cv.notify_all();
            return {};
        }
    };
    auto c2s = std::make_shared<Pipe>();
    auto s2c = std::make_shared<Pipe>();
    ClientOptions co; co.host = "example.test"; co.port = 443; co.target = "/ws";
    ServerOptions so; so.target = "/ws";

    auto serverTask = std::async(std::launch::async, [&] {
        auto s = take(Session::attachServer(std::make_unique<MemStream>(c2s, s2c), so));
        auto msg = take(s.receive()); // Auto-replies Pong to client's Ping and returns "hello"
        LSX_EXPECT_EQ(msg.type, MessageType::Text);
        LSX_EXPECT_EQ(msg.payload, "hello");
        auto cl = take(s.receive());
        LSX_EXPECT_EQ(cl.type, MessageType::Closed);
        LSX_EXPECT_EQ(cl.closeCode, 1001);
        LSX_EXPECT_EQ(cl.payload, "bye");
    });

    auto c = take(Session::attachClient(std::make_unique<MemStream>(s2c, c2s), co));
    LSX_EXPECT_TRUE(c.sendPing("ping").isOk());
    LSX_EXPECT_TRUE(c.sendText("hello").isOk());
    // Invalid close code rejected
    LSX_EXPECT_TRUE(c.close(1005, "").isErr());
    LSX_EXPECT_TRUE(c.close(1001, "bye").isOk());
    serverTask.get();
}
