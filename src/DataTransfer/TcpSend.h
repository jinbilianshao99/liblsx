#pragma once

#include <chrono>
#include <cstdint>
#include <climits>
#include "DataTransfer/TcpReceive.h"
#include "SocketSession.h"
#include "SocketTimeout.h"
#ifndef _WIN32
#include <poll.h>
#endif

namespace LSX_LIB::DataTransfer::detail {

// Separate directions and hold a snapshot: blocked reads cannot stall a reply;
// WakeSignal wakes outstanding calls instantaneously without relying on
// platform-specific shutdown() semantics.
inline TcpReceive receiveTcpWithStatus(const std::shared_ptr<SocketSession>& session,
                                       std::uint8_t* buffer, std::size_t size,
                                       int timeoutMs)
{
    using namespace std::chrono;
    if (!session || !buffer || !size || size > INT_MAX) return {TcpStatus::Error, 0};
    const bool hasTimeout = timeoutMs > 0;
    const auto deadline = hasTimeout
        ? steady_clock::now() + milliseconds(timeoutMs)
        : (steady_clock::time_point::max)();

    std::unique_lock<std::timed_mutex> read(session->reading, std::defer_lock);
    if (!hasTimeout) {
        read.lock();
    } else if (!read.try_lock_until(deadline)) {
        return session->cancelled.load()
            ? TcpReceive{TcpStatus::Cancelled, 0}
            : TcpReceive{TcpStatus::Timeout, 0};
    }

    if (session->cancelled.load()) return {TcpStatus::Cancelled, 0};

#ifdef _WIN32
    // Windows TCP sockets are nonblocking once connected/accepted.
    // Bind WSAEventSelect exclusively on the reading path; sending uses select().
    if (!session->ensureReadEvent(FD_READ | FD_CLOSE) || !session->wake.valid()) {
        return {TcpStatus::Error, 0};
    }
    while (!session->cancelled.load()) {
        const int received = ::recv(session->handle, reinterpret_cast<char*>(buffer),
                                    static_cast<int>(size), 0);
        if (received > 0) return {TcpStatus::Data, received};
        if (received == 0) {
            return session->cancelled.load()
                ? TcpReceive{TcpStatus::Cancelled, 0}
                : TcpReceive{TcpStatus::PeerClosed, 0};
        }
        const int error = WSAGetLastError();
        if (error == WSAEINTR) continue;
        if (error != WSAEWOULDBLOCK) {
            return session->cancelled.load()
                ? TcpReceive{TcpStatus::Cancelled, 0}
                : TcpReceive{TcpStatus::Error, 0};
        }

        DWORD waitMs = WSA_INFINITE;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return {TcpStatus::Timeout, 0};
            waitMs = static_cast<DWORD>(left);
        }
        WSAEVENT events[2]{session->readEvent, session->wake.handle()};
        const DWORD waited = ::WSAWaitForMultipleEvents(2, events, FALSE, waitMs, FALSE);
        if (waited == WSA_WAIT_TIMEOUT) return {TcpStatus::Timeout, 0};
        if (waited == WSA_WAIT_EVENT_0 + 1) return {TcpStatus::Cancelled, 0};
        if (waited == WSA_WAIT_EVENT_0) {
            WSANETWORKEVENTS ne{};
            (void)::WSAEnumNetworkEvents(session->handle, session->readEvent, &ne);
            continue;
        }
        if (waited == WSA_WAIT_FAILED) return {TcpStatus::Error, 0};
    }
    return {TcpStatus::Cancelled, 0};
#else
    while (!session->cancelled.load()) {
        int waitMs = -1;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return {TcpStatus::Timeout, 0};
            waitMs = static_cast<int>(left > INT_MAX ? INT_MAX : left);
        }
        pollfd pfds[2]{
            {session->handle, POLLIN, 0},
            {session->wake.fd(), POLLIN, 0}
        };
        const nfds_t nfds = session->wake.valid() ? 2 : 1;
        const int ready = ::poll(pfds, nfds, waitMs);
        if (ready == 0) return {TcpStatus::Timeout, 0};
        if (ready < 0) {
            if (errno == EINTR) continue;
            return {TcpStatus::Error, 0};
        }
        if (session->cancelled.load() || (nfds == 2 && (pfds[1].revents & POLLIN))) {
            return {TcpStatus::Cancelled, 0};
        }
        if (pfds[0].revents & POLLNVAL) return {TcpStatus::Error, 0};

#ifdef MSG_DONTWAIT
        constexpr int recvFlags = MSG_DONTWAIT;
#else
        constexpr int recvFlags = 0;
#endif
        const auto received = ::recv(session->handle, reinterpret_cast<char*>(buffer),
                                     static_cast<int>(size), recvFlags);
        if (received > 0) return {TcpStatus::Data, static_cast<int>(received)};
        if (received == 0) {
            return session->cancelled.load()
                ? TcpReceive{TcpStatus::Cancelled, 0}
                : TcpReceive{TcpStatus::PeerClosed, 0};
        }
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        return session->cancelled.load()
            ? TcpReceive{TcpStatus::Cancelled, 0}
            : TcpReceive{TcpStatus::Error, 0};
    }
    return {TcpStatus::Cancelled, 0};
#endif
}

inline int receiveTcp(const std::shared_ptr<SocketSession>& session,
                      std::uint8_t* buffer, std::size_t size, int timeoutMs = 0)
{
    return receiveTcpWithStatus(session, buffer, size, timeoutMs).legacyCount();
}

inline bool sendTcp(const std::shared_ptr<SocketSession>& session,
                    const std::uint8_t* data, std::size_t size, int timeoutMs,
                    std::chrono::steady_clock::time_point started)
{
    using namespace std::chrono;
    if (!session || (!data && size) || size > INT_MAX) return false;
    const bool hasTimeout = timeoutMs > 0;
    const auto deadline = hasTimeout ? started + milliseconds(timeoutMs) : (steady_clock::time_point::max)();
    std::unique_lock<std::timed_mutex> write(session->writing, std::defer_lock);
    if (hasTimeout) {
        if (!write.try_lock_until(deadline)) return false;
    } else {
        write.lock();
    }
    if (session->cancelled.load()) return false;
    const auto socket = session->handle;
#ifdef _WIN32
    std::size_t total = 0;
    while (total < size && !session->cancelled.load()) {
        const int sent = ::send(socket, reinterpret_cast<const char*>(data + total),
                                static_cast<int>(size - total), 0);
        if (sent > 0) {
            total += static_cast<std::size_t>(sent);
            continue;
        }
        if (sent == 0) break;
        const int error = WSAGetLastError();
        if (error == WSAEINTR) continue;
        if (error != WSAEWOULDBLOCK) break;

        int sliceMs = 50;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) break;
            if (left < sliceMs) sliceMs = static_cast<int>(left);
        }
        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(socket, &writeSet);
        timeval tv{sliceMs / 1000, (sliceMs % 1000) * 1000};
        const int ready = ::select(0, nullptr, &writeSet, nullptr, &tv);
        if (ready < 0 && WSAGetLastError() != WSAEINTR) break;
    }
    return total == size;
#else
#ifdef MSG_NOSIGNAL
    constexpr int baseFlags = MSG_NOSIGNAL;
#else
    constexpr int baseFlags = 0;
#endif
#ifdef MSG_DONTWAIT
    constexpr int sendFlags = baseFlags | MSG_DONTWAIT;
#else
    constexpr int sendFlags = baseFlags;
#endif
    std::size_t total = 0;
    while (total < size && !session->cancelled.load()) {
        const auto sent = ::send(socket, reinterpret_cast<const char*>(data + total),
                                 static_cast<int>(size - total), sendFlags);
        if (sent > 0) {
            total += static_cast<std::size_t>(sent);
            continue;
        }
        if (sent == 0) break;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) break;

        int waitMs = -1;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) break;
            waitMs = static_cast<int>(left > INT_MAX ? INT_MAX : left);
        }
        pollfd pfds[2]{
            {socket, POLLOUT, 0},
            {session->wake.fd(), POLLIN, 0}
        };
        const nfds_t nfds = session->wake.valid() ? 2 : 1;
        const int ready = ::poll(pfds, nfds, waitMs);
        if (ready <= 0) {
            if (ready < 0 && errno == EINTR) continue;
            break;
        }
        if (session->cancelled.load() || (nfds == 2 && (pfds[1].revents & POLLIN))) break;
        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
    }
    return total == size;
#endif
}

// Called with the object lock held.
inline bool configureTcpSend(const std::shared_ptr<SocketSession>& session,
                             int timeoutMs, int& saved) {
    if (timeoutMs < -1) return false;
    const int next = timeoutMs > 0 ? timeoutMs : 0;
    if (session) {
        std::unique_lock<std::timed_mutex> write(session->writing, std::try_to_lock);
        if (!write) return false;
        session->sendTimeoutMs = next;
    }
    saved = next;
    return true;
}

} // namespace LSX_LIB::DataTransfer::detail
