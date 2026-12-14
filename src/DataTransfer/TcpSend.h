#pragma once

#include <chrono>
#include <cstdint>
#include <climits>
#include "SocketSession.h"
#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer::detail {

// Separate directions and hold a snapshot: blocked reads cannot stall a reply;
// shutdown wakes outstanding calls without racing fd reuse.
inline int receiveTcp(const std::shared_ptr<SocketSession>& session,
                      std::uint8_t* buffer, std::size_t size)
{
    if (!session || !buffer || !size || size > INT_MAX) return -1;
    std::lock_guard<std::timed_mutex> read(session->reading);
    while (!session->cancelled.load()) {
        const auto received = ::recv(session->handle, reinterpret_cast<char*>(buffer),
                                     static_cast<int>(size), 0);
        if (received >= 0) return static_cast<int>(received);
#ifdef _WIN32
        const int error = WSAGetLastError();
        if (error == WSAEINTR) continue;
        if (error == WSAEWOULDBLOCK || error == WSAETIMEDOUT) return 0;
#else
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
#endif
        return -1;
    }
    return -1;
}

// SO_SNDTIMEO controls a single syscall. Reduce it to the remaining send budget
// after queueing or partial progress, and restore the configured value on exit.
inline bool sendTcp(const std::shared_ptr<SocketSession>& session,
                    const std::uint8_t* data, std::size_t size, int timeoutMs,
                    std::chrono::steady_clock::time_point started)
{
    using namespace std::chrono;
    if (!session || (!data && size) || size > INT_MAX) return false;
    const auto deadline = started + milliseconds(timeoutMs > 0 ? timeoutMs : 0);
    std::unique_lock<std::timed_mutex> write(session->writing, std::defer_lock);
    if (timeoutMs > 0) {
        if (!write.try_lock_until(deadline)) return false;
    } else {
        write.lock();
    }
    if (session->cancelled.load()) return false;
    const auto socket = session->handle;
    int current = session->sendTimeoutMs;
    std::size_t total = 0;
    while (total < size && !session->cancelled.load()) {
        int remaining = 0;
        if (timeoutMs > 0) {
            const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (left <= 0) break;
            remaining = static_cast<int>(left);
        }
        if (remaining != current) {
            if (!setSocketTimeout(socket, SO_SNDTIMEO, remaining)) break;
            current = remaining;
        }
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const auto sent = ::send(socket, reinterpret_cast<const char*>(data + total),
                                 static_cast<int>(size - total), flags);
        if (sent > 0) {
            total += static_cast<std::size_t>(sent);
        } else if (sent == 0) {
            break;
        } else {
#ifdef _WIN32
            if (WSAGetLastError() != WSAEINTR) break;
#else
            if (errno != EINTR) break;
#endif
        }
    }
    if (current != session->sendTimeoutMs &&
        !setSocketTimeout(socket, SO_SNDTIMEO, session->sendTimeoutMs)) {
        // Don't assume the socket still has the requested value on the next send.
        session->sendTimeoutMs = current;
        return false;
    }
    return total == size;
}

// Called with the object lock held. A live writer may be adjusting SO_SNDTIMEO;
// refuse a concurrent change rather than hold the state lock across blocked I/O.
inline bool configureTcpSend(const std::shared_ptr<SocketSession>& session,
                             int timeoutMs, int& saved) {
    if (!session) {
        saved = timeoutMs > 0 ? timeoutMs : 0;
        return true;
    }
    std::unique_lock<std::timed_mutex> write(session->writing, std::try_to_lock);
    if (!write || !configureTimeout(session->handle, SO_SNDTIMEO, timeoutMs, saved)) return false;
    session->sendTimeoutMs = saved;
    return true;
}

} // namespace LSX_LIB::DataTransfer::detail
