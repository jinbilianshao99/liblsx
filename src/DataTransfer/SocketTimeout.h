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

}
