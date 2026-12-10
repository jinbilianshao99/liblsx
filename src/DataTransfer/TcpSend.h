#pragma once

#include <chrono>
#include <cstdint>
#include <limits>

#include "SocketTimeout.h"

namespace LSX_LIB::DataTransfer::detail {

template <typename Socket>
bool sendTcp(Socket socket, const std::uint8_t* data, std::size_t size, const char* caller)
{
    if (size == 0) return true;
    if (!data || size > static_cast<std::size_t>(std::numeric_limits<int>::max())) return false;

#ifdef _WIN32
    DWORD timeout{};
    int option_size = sizeof(timeout);
#else
    timeval timeout{};
    socklen_t option_size = sizeof(timeout);
#endif
    if (::getsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<char*>(&timeout), &option_size) != 0) return false;

    using namespace std::chrono;
#ifdef _WIN32
    const auto duration = milliseconds(timeout);
#else
    const auto duration = seconds(timeout.tv_sec) + microseconds(timeout.tv_usec);
#endif
    const auto deadline = steady_clock::now() + duration;
    bool timeout_changed = false;
    std::size_t total = 0;
    int error = 0;
    do
    {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        const auto sent = ::send(socket, reinterpret_cast<const char*>(data + total),
                                 static_cast<int>(size - total), flags);
        if (sent > 0)
        {
            total += static_cast<std::size_t>(sent);
            if (total == size) break;
        }
        else if (sent == 0)
        {
            break;
        }
        else
        {
#ifdef _WIN32
            const int interrupted = WSAEINTR;
            error = WSAGetLastError();
#else
            const int interrupted = EINTR;
            error = errno;
#endif
            if (error != interrupted) break;
            error = 0;
        }

        if (duration.count() > 0)
        {
            const auto remaining = ceil<milliseconds>(deadline - steady_clock::now());
            if (remaining.count() <= 0) break;
            if (!setSocketTimeout(socket, SO_SNDTIMEO, static_cast<int>(remaining.count()))) break;
            timeout_changed = true;
        }
    }
    while (total < size);

    if (timeout_changed)
    {
        if (::setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                         reinterpret_cast<const char*>(&timeout), sizeof(timeout)) != 0) return false;
    }
    if (total == size) return true;
    std::lock_guard<std::mutex> lock(g_error_mutex);
    std::cerr << "[LIBLSX] " << caller << ": send incomplete (sent " << total
              << " of " << size << " bytes, socket error " << error << ").\n";
    return false;
}

}
