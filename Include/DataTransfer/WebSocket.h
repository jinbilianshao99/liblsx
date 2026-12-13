#pragma once

#include "Result/Result.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace LSX_LIB::DataTransfer::WebSocket {

enum class ErrorCode { InvalidArgument, NotOpen, Timeout, Io, Protocol, Rejected, MessageTooLarge };

struct Error {
    ErrorCode code;
    std::string detail;
};

template<class T>
using Result = LSX_LIB::Result::Result<T, Error>;

struct Options {
    // Deadlines are positive; no infinite blocking mode.
    std::chrono::milliseconds timeout{5000};
    std::size_t maxMessageBytes = 1024 * 1024;
};

struct ClientOptions {
    std::string host = "127.0.0.1";
    std::uint16_t port = 80;
    std::string target = "/";
    std::string origin; // Optional Origin header; do not use as a credential.
    Options session;
    // Optional numeric route. Keeps host in the HTTP Host header but skips DNS.
    // Otherwise a nonnumeric host uses the synchronous platform resolver whose
    // latency counts against timeout but cannot be interrupted by this library.
    std::string connectAddress;
};

struct ServerOptions {
    std::string address = "127.0.0.1"; // Numeric IPv4/IPv6. Port 0 selects a free port.
    std::uint16_t port = 0;
    std::string target = "/";         // Exact path and query match.
    std::string allowedOrigin;        // Exact match when nonempty; not authentication.
    Options session;
};

enum class MessageType { Text, Binary, Closed };

struct Message {
    MessageType type;
    std::string payload; // Binary-safe; for Closed, the peer's UTF-8 reason.
    std::uint16_t closeCode = 0; // 0 means no status code was supplied.
};

// One caller at a time per object. Independent sessions may run on distinct threads.
// No internally owned threads or deferred callbacks. Plain ws:// only.
class Session {
public:
    static Result<Session> connect(const ClientOptions& options);
    Session(Session&&) noexcept;
    Session& operator=(Session&&) noexcept;
    ~Session();

    bool isOpen() const noexcept;
    Result<void> sendText(std::string_view text);
    Result<void> sendBinary(std::string_view bytes);
    Result<Message> receive();
    // Perform the close handshake with a deadline. Idempotent when already closed.
    Result<void> close();

private:
    struct Impl;
    explicit Session(std::unique_ptr<Impl>);
    Result<void> send(std::string_view bytes, bool text);
    std::unique_ptr<Impl> impl_;
    friend class Listener;
};

class Listener {
public:
    static Result<Listener> listen(const ServerOptions& options);
    Listener(Listener&&) noexcept;
    Listener& operator=(Listener&&) noexcept;
    ~Listener();

    std::uint16_t port() const noexcept;
    // TCP accept and HTTP upgrade share one timeout. A timeout leaves the listener open.
    Result<Session> accept();
    void close() noexcept;

private:
    struct Impl;
    explicit Listener(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};

} // namespace LSX_LIB::DataTransfer::WebSocket
