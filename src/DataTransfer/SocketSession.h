#pragma once

// Internal only. One connection owns the native handle for as long as an I/O
// operation has a snapshot. Never close a descriptor that another thread is using.
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#ifdef _WIN32
#include "DataTransfer/WinsockManager.h"
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace LSX_LIB::DataTransfer::detail {
#ifdef _WIN32
using SocketHandle = SOCKET;
inline constexpr SocketHandle invalidHandle = INVALID_SOCKET;
#else
using SocketHandle = int;
inline constexpr SocketHandle invalidHandle = -1;
#endif

struct SocketSession {
    SocketHandle handle = invalidHandle;
    std::atomic_bool cancelled{false};
    std::timed_mutex reading;
    std::timed_mutex writing;
    int sendTimeoutMs = 0; // TCP only; protected by writing once published.

    SocketSession() = default;
    SocketSession(const SocketSession&) = delete;
    SocketSession& operator=(const SocketSession&) = delete;
    ~SocketSession() {
        if (handle == invalidHandle) return;
#ifdef _WIN32
        ::closesocket(handle);
#else
        ::close(handle);
#endif
    }
};

inline void detach(std::shared_ptr<SocketSession>& owner, SocketHandle& handle, bool tcp) {
    if (handle == invalidHandle) return;
    if (owner) {
        owner->cancelled.store(true);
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
