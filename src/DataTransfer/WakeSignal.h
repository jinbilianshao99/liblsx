#pragma once

// Internal cross-platform wake signal used to interrupt blocked poll/WSAWaitForMultipleEvents
// waits instantaneously when closing a socket or serial session.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace LSX_LIB::DataTransfer::detail {

class WakeSignal {
public:
#ifdef _WIN32
    WakeSignal() noexcept {
        event_ = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    }

    ~WakeSignal() noexcept {
        if (event_) {
            ::CloseHandle(event_);
            event_ = nullptr;
        }
    }

    WakeSignal(const WakeSignal&) = delete;
    WakeSignal& operator=(const WakeSignal&) = delete;

    bool valid() const noexcept { return event_ != nullptr; }
    HANDLE handle() const noexcept { return event_; }

    void signal() noexcept {
        if (event_) ::SetEvent(event_);
    }

    void reset() noexcept {
        if (event_) ::ResetEvent(event_);
    }
#else
    WakeSignal() noexcept {
#if defined(__linux__) && defined(O_NONBLOCK) && defined(O_CLOEXEC)
        if (::pipe2(fds_, O_NONBLOCK | O_CLOEXEC) != 0) {
            fds_[0] = -1;
            fds_[1] = -1;
        }
#else
        if (::pipe(fds_) == 0) {
            for (int i = 0; i < 2; ++i) {
                const int fl = ::fcntl(fds_[i], F_GETFL, 0);
                if (fl >= 0) (void)::fcntl(fds_[i], F_SETFL, fl | O_NONBLOCK);
                (void)::fcntl(fds_[i], F_SETFD, FD_CLOEXEC);
            }
        } else {
            fds_[0] = -1;
            fds_[1] = -1;
        }
#endif
    }

    ~WakeSignal() noexcept {
        if (fds_[0] >= 0) ::close(fds_[0]);
        if (fds_[1] >= 0) ::close(fds_[1]);
        fds_[0] = -1;
        fds_[1] = -1;
    }

    WakeSignal(const WakeSignal&) = delete;
    WakeSignal& operator=(const WakeSignal&) = delete;

    bool valid() const noexcept { return fds_[0] >= 0 && fds_[1] >= 0; }
    int fd() const noexcept { return fds_[0]; }

    void signal() noexcept {
        if (fds_[1] < 0) return;
        const unsigned char byte = 1;
        while (::write(fds_[1], &byte, 1) < 0 && errno == EINTR) {}
    }

    void reset() noexcept {
        if (fds_[0] < 0) return;
        unsigned char buf[64];
        while (::read(fds_[0], buf, sizeof(buf)) > 0) {}
    }
#endif

private:
#ifdef _WIN32
    HANDLE event_ = nullptr;
#else
    int fds_[2]{-1, -1};
#endif
};

} // namespace LSX_LIB::DataTransfer::detail
