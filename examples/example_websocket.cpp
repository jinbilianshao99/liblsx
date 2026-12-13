#include "DataTransfer/WebSocket.h"

#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

using namespace LSX_LIB::DataTransfer::WebSocket;
using namespace std::chrono_literals;

template<class T>
T take(Result<T> result) {
    if (result.isErr()) throw std::runtime_error(result.error().detail);
    return std::move(result.value());
}

void check(Result<void> result) {
    if (result.isErr()) throw std::runtime_error(result.error().detail);
}

void expect(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

int main() try {
    // 默认 127.0.0.1:0，只在本机监听；Origin 检查不是身份认证。
    ServerOptions options;
    options.target = "/echo?mode=example";
    options.allowedOrigin = "https://example.test";
    options.session.timeout = 2s;
    options.session.maxMessageBytes = 1024;
    auto listener = take(Listener::listen(options));

    ClientOptions route;
    route.host = "example.test";                // 保留 HTTP Host
    route.connectAddress = "127.0.0.1";         // 本机直连，不做 DNS 查询
    route.port = listener.port();
    route.target = options.target;
    route.origin = options.allowedOrigin;
    route.session = options.session;

    // 每个对象同时只有一个调用者。这里的服务端线程由应用显式创建。
    auto server = std::async(std::launch::async, [&] {
        auto peer = take(listener.accept());
        for (;;) {
            auto message = take(peer.receive());
            if (message.type == MessageType::Closed) {
                expect(message.closeCode == 1000 && !peer.isOpen(), "unexpected close");
                break;
            }
            if (message.type == MessageType::Text) check(peer.sendText(message.payload));
            else check(peer.sendBinary(message.payload));
        }
    });

    auto client = take(Session::connect(route));
    auto tooLarge = client.sendBinary(std::string(options.session.maxMessageBytes + 1, 'x'));
    expect(tooLarge.isErr() && tooLarge.error().code == ErrorCode::MessageTooLarge &&
           client.isOpen(), "local size check must preserve the connection");

    const std::string text = u8"你好，WebSocket";
    check(client.sendText(text));
    auto echo = take(client.receive());
    expect(echo.type == MessageType::Text && echo.payload == text, "text mismatch");

    const std::string frame("A\0B", 3);
    check(client.sendBinary(frame));
    echo = take(client.receive());
    expect(echo.type == MessageType::Binary && echo.payload == frame, "binary mismatch");

    check(client.sendText({})); // 空消息不是关闭帧
    echo = take(client.receive());
    expect(echo.type == MessageType::Text && echo.payload.empty(), "empty message mismatch");
    check(client.close());
    server.get();
    listener.close();
    expect(!client.isOpen() && listener.port() == 0, "shutdown incomplete");
    std::cout << text << "：文本、二进制、空消息、长度限制及关闭握手验证通过\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
