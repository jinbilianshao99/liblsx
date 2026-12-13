#include "WinsockManager.h"

#ifdef _WIN32
namespace LSX_LIB::DataTransfer::detail {
bool ensureWinsock()
{
    static WinsockManager manager;
    return manager.ready();
}
}
#endif
