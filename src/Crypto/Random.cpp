#include "Crypto/Random.h"

#include <stdexcept>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <limits>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#endif

namespace LSX_LIB {
namespace Crypto {

bool randomFill(std::uint8_t* out, std::size_t size) noexcept
{
    if (size == 0) return true;
    if (!out) return false;
#ifdef _WIN32
    while (size) {
        const auto chunk = size > static_cast<std::size_t>((std::numeric_limits<ULONG>::max)())
                               ? (std::numeric_limits<ULONG>::max)()
                               : static_cast<ULONG>(size);
        if (::BCryptGenRandom(nullptr, out, chunk, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            return false;
        out += chunk;
        size -= chunk;
    }
    return true;
#else
#if defined(__linux__) && defined(SYS_getrandom)
    // Use the syscall to keep the library buildable with older embedded libc.
    // GRND_NONBLOCK = 1: fail closed when boot-time entropy is not ready.
    while (size) {
        const auto n = ::syscall(SYS_getrandom, out, size, 1u);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == ENOSYS) break;
        if (n <= 0) return false;
        out += n;
        size -= static_cast<std::size_t>(n);
    }
    if (!size) return true;
#endif
    int fd;
    do {
        fd = ::open("/dev/urandom", O_RDONLY
#ifdef O_CLOEXEC
                    | O_CLOEXEC
#endif
        );
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;
    while (size) {
        const auto n = ::read(fd, out, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        out += n;
        size -= static_cast<std::size_t>(n);
    }
    ::close(fd);
    return size == 0;
#endif
}

std::vector<std::uint8_t> randomBytes(std::size_t n)
{
    std::vector<std::uint8_t> result(n);
    if (n > 0 && !randomFill(result.data(), result.size()))
        throw std::runtime_error("OS random source unavailable");
    return result;
}

} // namespace Crypto
} // namespace LSX_LIB
