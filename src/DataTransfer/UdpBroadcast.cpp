#include "UdpBroadcast.h"
#ifdef _WIN32
#include <winsock2.h>
#include "DataTransfer/WinsockManager.h"
#endif

namespace LSX_LIB::DataTransfer
{
    UdpBroadcast::UdpBroadcast(uint16_t port)
        : UdpClient("255.255.255.255", port)
    {
    }

    bool UdpBroadcast::create()
    {
#ifdef _WIN32
        if (!detail::ensureWinsock()) return false;
#endif
        // 同一把锁内原子完成 socket 创建、SO_BROADCAST 配置与 session 发布，消除 TOCTOU。
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
        return createUnlocked(true);
    }
} // namespace LSX_LIB::DataTransfer
