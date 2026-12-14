// Internal POSIX listener primitives. No public headers or SDK dependencies.
#pragma once

#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <mutex>
#include <unistd.h>

namespace LSX_LIB::IPC::detail {

// Socket owns both ends, including on a partial setup failure.
inline bool openWakePipe(int (&wake)[2])
{
#ifdef __linux__
    return ::pipe2(wake, O_CLOEXEC | O_NONBLOCK) == 0;
#else
    if (::pipe(wake) != 0) return false;
    const int flags = ::fcntl(wake[1], F_GETFL);
    return flags >= 0 && ::fcntl(wake[1], F_SETFL, flags | O_NONBLOCK) >= 0 &&
           ::fcntl(wake[0], F_SETFD, FD_CLOEXEC) >= 0 &&
           ::fcntl(wake[1], F_SETFD, FD_CLOEXEC) >= 0;
#endif
}

// The listener retains the read end. Never drain the byte: stop is permanent
// for this listener, even when a forked process still holds a writer.
inline void interruptListener(int& writer) noexcept
{
    if (writer < 0) return;
    const char stop = 1;
    while (::write(writer, &stop, 1) < 0 && errno == EINTR) {}
    // EAGAIN also means the pipe is already readable.
    ::close(writer);
    writer = -1;
}

class AcceptDeadline {
    using Clock = std::chrono::steady_clock;
    Clock::time_point end_;
public:
    AcceptDeadline(Clock::time_point start, int timeoutMs)
        : end_(timeoutMs > 0 ? start + std::chrono::milliseconds(timeoutMs)
                             : Clock::time_point::max()) {}

    bool acquire(std::unique_lock<std::timed_mutex>& slot) const
    {
        if (end_ != Clock::time_point::max()) return slot.try_lock_until(end_);
        slot.lock();
        return true;
    }

    // poll uses -1 for infinite; 0 means the caller must stop, not restart.
    int remainingMs() const
    {
        if (end_ == Clock::time_point::max()) return -1;
        const auto left = end_ - Clock::now();
        if (left <= Clock::duration::zero()) return 0;
        return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(left).count());
    }
};

} // namespace LSX_LIB::IPC::detail
