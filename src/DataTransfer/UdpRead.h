#pragma once
#include "DataTransfer/UdpReceive.h"
#include "SocketSession.h"
#include <climits>
#ifndef _WIN32
#include <poll.h>
#include <sys/uio.h>
#endif

namespace LSX_LIB::DataTransfer::detail {

// Keep the session alive across the wait without blocking sends or close().
// Poll in bounded slices only when waiting so unconnected UDP does not rely on
// platform-specific shutdown() behaviour. No user-supplied flags or extra copy.
inline UdpReceive readDatagram(const std::shared_ptr<SocketSession>& session,
                               std::uint8_t* buffer, std::size_t capacity,
                               sockaddr_in& peer, int timeoutMs)
{
    using namespace std::chrono;
    peer = {};
    if (!session || !buffer || capacity == 0 || capacity > INT_MAX) return {};
    const auto deadline = steady_clock::now() + milliseconds(timeoutMs > 0 ? timeoutMs : 0);
    // A queued receiver shares one deadline between reader admission and I/O.
    // A previous call may have captured a much longer (or unlimited) timeout.
    std::unique_lock<std::timed_mutex> read(session->reading, std::defer_lock);
    if (timeoutMs <= 0) {
        read.lock();
    } else if (!read.try_lock_until(deadline)) {
        return session->cancelled.load() ? UdpReceive{} : UdpReceive{UdpStatus::Timeout};
    }
    while (!session->cancelled.load()) {
        int slice = 50;
        if (timeoutMs > 0) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) return {UdpStatus::Timeout};
            if (left < slice) slice = static_cast<int>(left);
        }
        sockaddr_in source{};
#ifdef _WIN32
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(session->handle, &ready);
        timeval wait{0, slice * 1000};
        const int readyCount = ::select(0, &ready, nullptr, nullptr, &wait);
        if (readyCount == 0) continue;
        if (readyCount < 0) {
            if (WSAGetLastError() == WSAEINTR) continue;
            return {};
        }
        if (session->cancelled.load()) return {};
        int len = sizeof(source);
        const int n = ::recvfrom(session->handle, reinterpret_cast<char*>(buffer),
                                 static_cast<int>(capacity), 0,
                                 reinterpret_cast<sockaddr*>(&source), &len);
        if (n < 0) {
            const int error = WSAGetLastError();
            if (error == WSAEMSGSIZE) return {UdpStatus::Truncated};
            if (error == WSAEINTR || error == WSAEWOULDBLOCK) continue;
            if (error == WSAETIMEDOUT) return {UdpStatus::Timeout};
            return {};
        }
#else
        pollfd ready{session->handle, POLLIN, 0};
        const int readyCount = ::poll(&ready, 1, slice);
        if (readyCount == 0) continue;
        if (readyCount < 0) {
            if (errno == EINTR) continue;
            return {};
        }
        if (session->cancelled.load()) return {};
        if (!(ready.revents & (POLLIN | POLLERR))) return {};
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
#endif
        peer = source;
        return {UdpStatus::Complete, static_cast<int>(n)};
    }
    return {};
}
}
