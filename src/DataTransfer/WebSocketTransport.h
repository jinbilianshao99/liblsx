#pragma once

// Private transport for a synchronous, single-caller WebSocket session.
// Sockets stay nonblocking; every retry uses the original operation deadline.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "Crypto/Random.h"
#include "DataTransfer/WebSocket.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace LSX_LIB::DataTransfer::WebSocket {
namespace {
using Clock = std::chrono::steady_clock;
using Deadline = Clock::time_point;
using LSX_LIB::Result::Err;
using LSX_LIB::Result::Ok;
using Byte = std::uint8_t;

auto failure(ErrorCode code, std::string detail) {
    return Err(Error{code, std::move(detail)});
}

auto timedOut() { return failure(ErrorCode::Timeout, "WebSocket deadline expired"); }

#ifdef _WIN32
using Handle = SOCKET;
using AddressLength = int;
constexpr Handle invalid = INVALID_SOCKET;
int lastError() { return ::WSAGetLastError(); }
bool interrupted(int e) { return e == WSAEINTR; }
bool blocked(int e) { return e == WSAEWOULDBLOCK; }
bool pending(int e) { return blocked(e) || e == WSAEINPROGRESS || e == WSAEALREADY; }
bool networkReady() {
    // This target is also usable without the other DataTransfer components.
    struct WindowsSockets {
        WSADATA data{};
        bool ready = ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
        ~WindowsSockets() { if (ready) ::WSACleanup(); }
    };
    static WindowsSockets sockets;
    return sockets.ready;
}
#else
using Handle = int;
using AddressLength = socklen_t;
constexpr Handle invalid = -1;
int lastError() { return errno; }
bool interrupted(int e) { return e == EINTR; }
bool blocked(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
bool pending(int e) { return e == EINPROGRESS || e == EALREADY || e == EINTR; }
bool networkReady() { return true; }
#endif

auto ioError(const char* operation, int e = lastError()) {
#ifdef _WIN32
    if (e == WSAETIMEDOUT) return timedOut();
#else
    if (e == ETIMEDOUT) return timedOut();
#endif
    return failure(ErrorCode::Io, std::string(operation) + " (socket error " + std::to_string(e) + ")");
}

// Client nonce and per-frame masking key must be unpredictable. No weak fallback.
bool randomBytes(Byte* out, std::size_t size) {
    return LSX_LIB::Crypto::randomFill(out, size);
}

class Socket : public ByteStream {
    Handle fd_ = invalid;

    Result<void> wait(bool writing, Deadline end) const {
        for (;;) {
            const auto now = Clock::now();
            if (now >= end) return timedOut();
            const auto ms = std::chrono::ceil<std::chrono::milliseconds>(end - now).count();
#ifdef _WIN32
            fd_set handles, errors;
            FD_ZERO(&handles);
            FD_ZERO(&errors);
            FD_SET(fd_, &handles);
            FD_SET(fd_, &errors);
            timeval timeout{static_cast<long>(ms / 1000), static_cast<long>((ms % 1000) * 1000)};
            const int ready = ::select(0, writing ? nullptr : &handles, writing ? &handles : nullptr,
                                       &errors, &timeout);
#else
            pollfd event{fd_, static_cast<short>(writing ? POLLOUT : POLLIN), 0};
            const int ready = ::poll(&event, 1, static_cast<int>(ms));
#endif
            if (ready < 0) {
                const auto e = lastError();
                if (interrupted(e)) continue;
                return ioError("wait", e);
            }
            if (!ready || Clock::now() >= end) return timedOut();
            // On hangup the following recv/send or SO_ERROR supplies the result.
            return {};
        }
    }

    Result<void> prepare(Handle handle) {
        reset();
        fd_ = handle;
        if (!open()) return ioError("socket");
#ifdef _WIN32
        u_long on = 1;
        if (::ioctlsocket(fd_, FIONBIO, &on) != 0) return ioError("nonblocking");
#else
        const auto flags = ::fcntl(fd_, F_GETFL);
        if (flags < 0 || ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK) < 0 ||
            ::fcntl(fd_, F_SETFD, FD_CLOEXEC) < 0) return ioError("fcntl");
#if defined(SO_NOSIGPIPE) && !defined(MSG_NOSIGNAL)
        const int noSigpipe = 1;
        if (::setsockopt(fd_, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe)) != 0)
            return ioError("SO_NOSIGPIPE");
#endif
#endif
        const int noDelay = 1;
        ::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY,
                     reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        return {};
    }

public:
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { reset(); }
    bool open() const noexcept { return fd_ != invalid; }
    bool isOpen() const noexcept override { return open(); }
    void close() noexcept override { reset(); }
    Result<void> waitReadable(Deadline end) override { return wait(false, end); }
    void reset() noexcept {
        if (!open()) return;
#ifdef _WIN32
        ::closesocket(fd_);
#else
        ::close(fd_);
#endif
        fd_ = invalid;
    }

    Result<void> connectTo(const addrinfo& addr, Deadline end) {
        if (Clock::now() >= end) return timedOut();
        auto r = prepare(::socket(addr.ai_family, SOCK_STREAM, IPPROTO_TCP));
        if (r.isErr()) return r;
        if (::connect(fd_, addr.ai_addr, static_cast<AddressLength>(addr.ai_addrlen)) == 0) return {};
        const auto e = lastError();
        if (!pending(e)) return ioError("connect", e);
        r = wait(true, end);
        if (r.isErr()) return r;
        int status = 0;
        AddressLength len = sizeof(status);
        if (::getsockopt(fd_, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&status), &len) != 0)
            return ioError("SO_ERROR");
        if (status) return ioError("connect", status);
        return {};
    }

    Result<void> listenOn(const addrinfo& addr, std::uint16_t& port) {
        auto r = prepare(::socket(addr.ai_family, SOCK_STREAM, IPPROTO_TCP));
        if (r.isErr()) return r;
#ifndef _WIN32
        const int reuse = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
#endif
        if (::bind(fd_, addr.ai_addr, static_cast<AddressLength>(addr.ai_addrlen)) != 0)
            return ioError("bind");
        if (::listen(fd_, SOMAXCONN) != 0) return ioError("listen");
        sockaddr_storage local{};
        AddressLength size = sizeof(local);
        if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&local), &size) != 0)
            return ioError("getsockname");
        port = local.ss_family == AF_INET
            ? ntohs(reinterpret_cast<const sockaddr_in*>(&local)->sin_port)
            : ntohs(reinterpret_cast<const sockaddr_in6*>(&local)->sin6_port);
        return {};
    }

    Result<void> acceptInto(Socket& peer, Deadline end) const {
        for (;;) {
            if (Clock::now() >= end) return timedOut();
            const auto fd = ::accept(fd_, nullptr, nullptr);
            if (fd != invalid) return peer.prepare(fd);
            const auto e = lastError();
            if (interrupted(e)) continue;
#ifdef _WIN32
            if (e == WSAECONNRESET) continue;
#else
            if (e == ECONNABORTED
#ifdef EPROTO
                || e == EPROTO
#endif
            ) continue;
#endif
            if (!blocked(e)) return ioError("accept", e);
            auto r = wait(false, end);
            if (r.isErr()) return r;
        }
    }

    Result<void> writeAll(const void* data, std::size_t size, Deadline end) override {
        auto p = static_cast<const char*>(data);
        while (size) {
            if (Clock::now() >= end) return timedOut();
#ifdef MSG_NOSIGNAL
            constexpr int flags = MSG_NOSIGNAL;
#else
            constexpr int flags = 0;
#endif
            const auto n = ::send(fd_, p, static_cast<int>(size), flags);
            if (n > 0) {
                p += n;
                size -= static_cast<std::size_t>(n);
                continue;
            }
            if (!n) return failure(ErrorCode::Io, "socket write made no progress");
            const auto e = lastError();
            if (interrupted(e)) continue;
            if (!blocked(e)) return ioError("send", e);
            auto r = wait(true, end);
            if (r.isErr()) return r;
        }
        return {};
    }

    Result<std::size_t> readSome(void* data, std::size_t size, Deadline end) override {
        for (;;) {
            if (Clock::now() >= end) return timedOut();
            const auto n = ::recv(fd_, static_cast<char*>(data), static_cast<int>(size), 0);
            if (n > 0) return Ok(static_cast<std::size_t>(n));
            if (!n) return failure(ErrorCode::Io, "peer closed the TCP stream");
            const auto e = lastError();
            if (interrupted(e)) continue;
            if (!blocked(e)) return ioError("recv", e);
            auto r = wait(false, end);
            if (r.isErr()) return Err(std::move(r).error());
        }
    }
};

// Retain data received after the HTTP header, including a first frame that
// arrived in the same TCP read as the server upgrade response.
class Wire {
    std::array<Byte, 4096> input_{};
    std::size_t pos_ = 0;
    std::size_t used_ = 0;
    std::unique_ptr<ByteStream> owned_;
    ByteStream* stream_ = nullptr;

public:
    Wire() : owned_(std::make_unique<Socket>()), stream_(owned_.get()) {}
    explicit Wire(std::unique_ptr<ByteStream> custom)
        : owned_(std::move(custom)), stream_(owned_.get()) {}

    ByteStream& stream() noexcept { return *stream_; }
    const ByteStream& stream() const noexcept { return *stream_; }
    Socket* rawSocket() noexcept { return dynamic_cast<Socket*>(stream_); }
    bool isOpen() const noexcept { return stream_ && stream_->isOpen(); }
    void close() noexcept { if (stream_) stream_->close(); }
    bool buffered() const noexcept { return pos_ < used_; }

    Result<void> readHeaderChunk(std::string& storage, std::size_t limit, Deadline end) {
        for (;;) {
            if (buffered()) {
                const std::size_t avail = used_ - pos_;
                const auto* begin = reinterpret_cast<const char*>(input_.data() + pos_);
                const std::size_t room = limit - storage.size();
                const std::size_t scan = std::min(avail, room);
                storage.append(begin, scan);
                const auto found = storage.find("\r\n\r\n");
                if (found != std::string::npos) {
                    const std::size_t endPos = found + 4;
                    const std::size_t prevLen = storage.size() - scan;
                    const std::size_t consumedFromChunk = endPos > prevLen ? (endPos - prevLen) : 0;
                    pos_ += consumedFromChunk;
                    storage.resize(endPos);
                    return {};
                }
                pos_ += scan;
                if (storage.size() >= limit) {
                    return failure(ErrorCode::Protocol, "WebSocket HTTP header limit exceeded");
                }
                continue;
            }
            if (Clock::now() >= end) return timedOut();
            auto n = stream_->readSome(input_.data(), input_.size(), end);
            if (n.isErr()) return Err(std::move(n).error());
            pos_ = 0;
            used_ = n.value();
        }
    }

    Result<void> readExact(void* data, std::size_t size, Deadline end) {
        auto p = static_cast<Byte*>(data);
        while (size) {
            if (Clock::now() >= end) return timedOut();
            if (!buffered()) {
                const bool direct = size >= input_.size();
                auto n = direct ? stream_->readSome(p, size, end)
                                : stream_->readSome(input_.data(), input_.size(), end);
                if (n.isErr()) return Err(std::move(n).error());
                if (direct) {
                    p += n.value();
                    size -= n.value();
                    continue;
                }
                pos_ = 0;
                used_ = n.value();
            }
            const auto n = std::min(size, used_ - pos_);
            std::memcpy(p, input_.data() + pos_, n);
            pos_ += n;
            p += n;
            size -= n;
        }
        return {};
    }
};
} // namespace
} // namespace LSX_LIB::DataTransfer::WebSocket
