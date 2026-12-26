#pragma once
#include "DataTransfer/UdpReceive.h"
#include "SocketSession.h"
#include <climits>
#ifndef _WIN32
#include <poll.h>
#include <sys/uio.h>
#endif

namespace LSX_LIB::DataTransfer::detail {

#ifdef _WIN32
inline void disableUdpConnReset(SOCKET s) {
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
    BOOL enable = FALSE;
    DWORD bytes = 0;
    (void)::WSAIoctl(s, SIO_UDP_CONNRESET, &enable, sizeof(enable), nullptr, 0, &bytes, nullptr, nullptr);
}
#endif

// Keep the session alive across the wait without blocking sends or close().
// POSIX uses poll({fd, wake}) with zero idle wakeups.
// Windows uses nonblocking sockets + WSAEventSelect/WSAWaitForMultipleEvents({readEvent, wake})
// to eliminate blocking recvfrom() hangs on close().
inline UdpReceive readDatagram(const std::shared_ptr<SocketSession>& session,
                               std::uint8_t* buffer, std::size_t capacity,
                               sockaddr_in& peer, int timeoutMs)
{
    using namespace std::chrono;
    peer = {};
    if (!session || !buffer || capacity == 0 || capacity > INT_MAX) return {};
    const bool hasTimeout = timeoutMs > 0;
    const auto deadline = hasTimeout
        ? steady_clock::now() + milliseconds(timeoutMs)
        : (steady_clock::time_point::max)();

    std::unique_lock<std::timed_mutex> read(session->reading, std::defer_lock);
    if (!hasTimeout) {
        read.lock();
    } else if (!read.try_lock_until(deadline)) {
        return session->cancelled.load() ? UdpReceive{} : UdpReceive{UdpStatus::Timeout};
    }

#ifdef _WIN32
    if (!session->ensureReadEvent(FD_READ | FD_CLOSE) || !session->wake.valid()) return {};
    while (!session->cancelled.load()) {
        sockaddr_in source{};
        int len = sizeof(source);
        const int n = ::recvfrom(session->handle, reinterpret_cast<char*>(buffer),
                                 static_cast<int>(capacity), 0,
                                 reinterpret_cast<sockaddr*>(&source), &len);
        if (n >= 0) {
            peer = source;
            return {UdpStatus::Complete, n};
        }
        const int error = WSAGetLastError();
        if (error == WSAEMSGSIZE) return {UdpStatus::Truncated};
        if (error == WSAEINTR) continue;
        if (error == WSAETIMEDOUT) return {UdpStatus::Timeout};
        if (error != WSAEWOULDBLOCK) return {};

        DWORD waitMs = WSA_INFINITE;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return {UdpStatus::Timeout};
            waitMs = static_cast<DWORD>(left);
        }
        WSAEVENT events[2]{session->readEvent, session->wake.handle()};
        const DWORD waited = ::WSAWaitForMultipleEvents(2, events, FALSE, waitMs, FALSE);
        if (waited == WSA_WAIT_TIMEOUT) return {UdpStatus::Timeout};
        if (waited == WSA_WAIT_EVENT_0 + 1) return {};
        if (waited == WSA_WAIT_EVENT_0) {
            WSANETWORKEVENTS ne{};
            (void)::WSAEnumNetworkEvents(session->handle, session->readEvent, &ne);
            continue;
        }
        return {};
    }
    return {};
#else
    while (!session->cancelled.load()) {
        int waitMs = -1;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return {UdpStatus::Timeout};
            waitMs = static_cast<int>(left > INT_MAX ? INT_MAX : left);
        }
        pollfd pfds[2]{
            {session->handle, POLLIN, 0},
            {session->wake.fd(), POLLIN, 0}
        };
        const nfds_t nfds = session->wake.valid() ? 2 : 1;
        const int readyCount = ::poll(pfds, nfds, waitMs);
        if (readyCount == 0) return {UdpStatus::Timeout};
        if (readyCount < 0) {
            if (errno == EINTR) continue;
            return {};
        }
        if (session->cancelled.load() || (nfds == 2 && (pfds[1].revents & POLLIN))) return {};
        if (!(pfds[0].revents & (POLLIN | POLLERR))) return {};
        sockaddr_in source{};
        iovec payload{buffer, capacity};
        msghdr message{};
        message.msg_name = &source;
        message.msg_namelen = sizeof(source);
        message.msg_iov = &payload;
        message.msg_iovlen = 1;
        const auto n = ::recvmsg(session->handle, &message, MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return {};
        }
        if (message.msg_flags & MSG_TRUNC) return {UdpStatus::Truncated};
        peer = source;
        return {UdpStatus::Complete, static_cast<int>(n)};
    }
    return {};
#endif
}

// Snapshot-safe datagram send helper used outside object mutex.
inline bool sendDatagram(const std::shared_ptr<SocketSession>& session,
                         const std::uint8_t* data, std::size_t size,
                         const sockaddr_in& dest, int timeoutMs)
{
    using namespace std::chrono;
    if (!session || (!data && size != 0) || size > 65507u) return false;
    if (session->cancelled.load()) return false;
    const bool hasTimeout = timeoutMs > 0;
    const auto deadline = hasTimeout
        ? steady_clock::now() + milliseconds(timeoutMs)
        : (steady_clock::time_point::max)();
    const char empty = 0;
    const char* buf = data ? reinterpret_cast<const char*>(data) : &empty;

    for (;;) {
        if (session->cancelled.load()) return false;
        const auto sent = ::sendto(session->handle, buf, static_cast<int>(size), 0,
                                   reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));
        if (sent >= 0) return static_cast<std::size_t>(sent) == size;
#ifdef _WIN32
        const int error = WSAGetLastError();
        if (error == WSAEINTR) continue;
        if (error != WSAEWOULDBLOCK) return false;
        int sliceMs = 50;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return false;
            if (left < sliceMs) sliceMs = static_cast<int>(left);
        }
        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(session->handle, &writeSet);
        timeval tv{sliceMs / 1000, (sliceMs % 1000) * 1000};
        const int ready = ::select(0, nullptr, &writeSet, nullptr, &tv);
        if (ready < 0 && WSAGetLastError() != WSAEINTR) return false;
#else
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return false;
        int waitMs = -1;
        if (hasTimeout) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return false;
            waitMs = static_cast<int>(left > INT_MAX ? INT_MAX : left);
        }
        pollfd pfds[2]{
            {session->handle, POLLOUT, 0},
            {session->wake.fd(), POLLIN, 0}
        };
        const nfds_t nfds = session->wake.valid() ? 2 : 1;
        const int ready = ::poll(pfds, nfds, waitMs);
        if (ready <= 0) {
            if (ready < 0 && errno == EINTR) continue;
            return false;
        }
        if (session->cancelled.load() || (nfds == 2 && (pfds[1].revents & POLLIN))) return false;
#endif
    }
}

} // namespace LSX_LIB::DataTransfer::detail
