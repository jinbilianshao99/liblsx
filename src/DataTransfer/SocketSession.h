#pragma once

// Internal only. One connection owns the native handle for as long as an I/O
// operation has a snapshot. Never close a descriptor that another thread is using.
#include "WakeSignal.h"
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#ifdef _WIN32
#include "DataTransfer/WinsockManager.h"
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace LSX_LIB::DataTransfer::detail {
#ifdef _WIN32
using SocketHandle = SOCKET;
inline constexpr SocketHandle invalidHandle = INVALID_SOCKET;

inline bool setSocketNonblocking(SOCKET s, bool nonblocking) noexcept {
    u_long mode = nonblocking ? 1 : 0;
    return ::ioctlsocket(s, FIONBIO, &mode) == 0;
}

inline SOCKET createSocket(int domain, int type, int protocol) noexcept {
    return ::socket(domain, type, protocol);
}
#else
using SocketHandle = int;
inline constexpr SocketHandle invalidHandle = -1;

inline bool setSocketNonblocking(int s, bool nonblocking) noexcept {
    const int flags = ::fcntl(s, F_GETFL, 0);
    if (flags == -1) return false;
    const int next = nonblocking ? (flags | O_NONBLOCK) : (flags & ~O_NONBLOCK);
    return ::fcntl(s, F_SETFL, next) != -1;
}

inline int createSocket(int domain, int type, int protocol) noexcept {
#ifdef SOCK_CLOEXEC
    const int fd = ::socket(domain, type | SOCK_CLOEXEC, protocol);
    if (fd >= 0) return fd;
    if (errno != EINVAL) return -1;
#endif
    const int fd2 = ::socket(domain, type, protocol);
    if (fd2 >= 0) (void)::fcntl(fd2, F_SETFD, FD_CLOEXEC);
    return fd2;
}
#endif

struct SocketSession {
    SocketHandle handle = invalidHandle;
    std::atomic_bool cancelled{false};
    std::timed_mutex reading;
    std::timed_mutex writing;
    WakeSignal wake;
    int sendTimeoutMs = 0; // TCP only; protected by writing once published.
#ifdef _WIN32
    WSAEVENT readEvent = WSA_INVALID_EVENT; // Protected by reading mutex.
    bool readEventBound = false;

    bool ensureReadEvent(long networkEvents) noexcept {
        if (handle == invalidHandle) return false;
        if (readEvent == WSA_INVALID_EVENT) {
            readEvent = ::WSACreateEvent();
            if (readEvent == WSA_INVALID_EVENT) return false;
        }
        if (!readEventBound) {
            if (::WSAEventSelect(handle, readEvent, networkEvents) != 0) return false;
            readEventBound = true;
        }
        return true;
    }
#endif

    SocketSession() = default;
    SocketSession(const SocketSession&) = delete;
    SocketSession& operator=(const SocketSession&) = delete;
    ~SocketSession() {
#ifdef _WIN32
        if (readEvent != WSA_INVALID_EVENT) {
            ::WSACloseEvent(readEvent);
            readEvent = WSA_INVALID_EVENT;
        }
        if (handle != invalidHandle) ::closesocket(handle);
#else
        if (handle != invalidHandle) ::close(handle);
#endif
    }
};

inline void detach(std::shared_ptr<SocketSession>& owner, SocketHandle& handle, bool tcp) {
    if (handle == invalidHandle) return;
    if (owner) {
        owner->cancelled.store(true);
        owner->wake.signal();
        if (tcp) {
#ifdef _WIN32
            ::shutdown(handle, SD_BOTH);
#else
            ::shutdown(handle, SHUT_RDWR);
#endif
        }
        owner.reset();
    } else {
        // Failure before create()/accept() published the session.
        SocketSession failed;
        failed.handle = handle;
    }
    handle = invalidHandle;
}
}
