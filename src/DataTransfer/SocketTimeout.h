#pragma once

namespace LSX_LIB::DataTransfer::detail {

template <typename Socket>
bool setSocketTimeout(Socket socket, int option, int milliseconds)
{
    const int duration = milliseconds > 0 ? milliseconds : 0;
#ifdef _WIN32
    const DWORD timeout = static_cast<DWORD>(duration);
    return ::setsockopt(socket, SOL_SOCKET, option, reinterpret_cast<const char*>(&timeout),
                       sizeof(timeout)) == 0;
#else
    const timeval timeout{duration / 1000, (duration % 1000) * 1000};
    return ::setsockopt(socket, SOL_SOCKET, option, &timeout, sizeof(timeout)) == 0;
#endif
}

// A factory constructs transports before create() and a server may accept
// several clients over its lifetime. Keep the last successful settings.
template <typename Socket>
bool configureTimeout(Socket socket, int option, int milliseconds, int& saved)
{
#ifdef _WIN32
    const bool open = socket != INVALID_SOCKET;
#else
    const bool open = socket >= 0;
#endif
    if (open && !setSocketTimeout(socket, option, milliseconds)) return false;
    saved = milliseconds > 0 ? milliseconds : 0;
    return true;
}

template <typename Socket>
bool applyTimeouts(Socket socket, int sendMs, int receiveMs)
{
    return (sendMs < 0 || setSocketTimeout(socket, SO_SNDTIMEO, sendMs)) &&
           (receiveMs < 0 || setSocketTimeout(socket, SO_RCVTIMEO, receiveMs));
}

}
