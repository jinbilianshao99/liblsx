#include "SerialPort.h"
#include "EndpointText.h"
#include "WakeSignal.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstring>
#include <iostream>
#include <limits>
#ifndef _WIN32
#include <poll.h>
#endif

namespace LSX_LIB::DataTransfer
{
#ifdef _WIN32
    struct SerialPort::WinSession {
        HANDLE handle = INVALID_HANDLE_VALUE;
        DCB saved{};
        bool hasSaved = false;
        std::atomic_bool cancelled{false};
        std::timed_mutex reading;
        std::timed_mutex writing;
        detail::WakeSignal wake;

        ~WinSession() {
            if (handle != INVALID_HANDLE_VALUE) {
                if (hasSaved) (void)SetCommState(handle, &saved);
                CloseHandle(handle);
                handle = INVALID_HANDLE_VALUE;
            }
        }
    };

    namespace {
        struct EventHandle {
            HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            ~EventHandle() { if (h) CloseHandle(h); }
        };

        int waitOverlapped(HANDLE port, OVERLAPPED& ov, const detail::WakeSignal& wake,
                           DWORD& transferred, std::chrono::steady_clock::time_point deadline,
                           bool hasTimeout)
        {
            using namespace std::chrono;
            DWORD waitMs = INFINITE;
            if (hasTimeout) {
                const auto left = ceil<milliseconds>(deadline - steady_clock::now()).count();
                if (left <= 0) {
                    (void)CancelIoEx(port, &ov);
                    (void)GetOverlappedResult(port, &ov, &transferred, TRUE);
                    return 0;
                }
                waitMs = static_cast<DWORD>(left);
            }
            HANDLE events[2]{ov.hEvent, wake.handle()};
            const DWORD res = WaitForMultipleObjects(2, events, FALSE, waitMs);
            if (res == WAIT_OBJECT_0) {
                return GetOverlappedResult(port, &ov, &transferred, FALSE) ? 1 : -1;
            }
            // 超时或取消均须 CancelIoEx + 同步等待完成，防止栈上 OVERLAPPED 悬垂。
            (void)CancelIoEx(port, &ov);
            (void)GetOverlappedResult(port, &ov, &transferred, TRUE);
            if (res == WAIT_TIMEOUT) return 0;
            return -1;
        }
    } // namespace
#else
    struct SerialPort::PosixSession {
        using Clock = std::chrono::steady_clock;
        int fd = -1;
        termios saved{};
        std::atomic_bool cancelled{false};
        std::timed_mutex reading, writing;
        detail::WakeSignal wake;

        ~PosixSession() {
            if (fd >= 0) ::close(fd);
        }

        int wait(short events, Clock::time_point deadline = Clock::time_point::max()) const {
            using namespace std::chrono;
            while (!cancelled.load()) {
                int waitMs = -1;
                if (deadline != Clock::time_point::max()) {
                    const auto left = ceil<milliseconds>(deadline - Clock::now()).count();
                    if (left <= 0) return 0;
                    waitMs = static_cast<int>(left > INT_MAX ? INT_MAX : left);
                }
                pollfd pfds[2]{
                    {fd, events, 0},
                    {wake.fd(), POLLIN, 0}
                };
                const nfds_t nfds = wake.valid() ? 2 : 1;
                const int n = ::poll(pfds, nfds, waitMs);
                if (n == 0) return 0;
                if (n < 0) {
                    if (errno == EINTR) continue;
                    return -1;
                }
                if (cancelled.load() || (nfds == 2 && (pfds[1].revents & POLLIN))) return -1;
                if (!(pfds[0].revents & events)) return -1;
                return 1;
            }
            return -1;
        }
    };
#endif

    SerialPort::SerialPort(const std::string& port, int baud)
        : portName(port), baudRate(baud)
    {
        config_.baudRate = baud;
    }

    SerialPort::SerialPort(const std::string& port, const SerialConfig& config)
        : portName(port), baudRate(config.baudRate), config_(config)
    {
    }

    int SerialPort::getPlatformBaudRate(int rate)
    {
#ifdef _WIN32
        switch (rate)
        {
        case 0: return 0;
        case 110: return CBR_110;
        case 300: return CBR_300;
        case 600: return CBR_600;
        case 1200: return CBR_1200;
        case 2400: return CBR_2400;
        case 4800: return CBR_4800;
        case 9600: return CBR_9600;
        case 14400: return CBR_14400;
        case 19200: return CBR_19200;
        case 38400: return CBR_38400;
        case 57600: return CBR_57600;
        case 115200: return CBR_115200;
        case 128000: return CBR_128000;
        case 256000: return CBR_256000;
        default:
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
                std::cerr << "[LIBLSX] SerialPort::getPlatformBaudRate: Unsupported baud rate on Windows: " << rate << std::endl;
            }
            return -1;
        }
#else
        switch (rate)
        {
        case 0: return 0;
        case 50: return B50;
        case 75: return B75;
        case 110: return B110;
        case 134: return B134;
        case 150: return B150;
        case 200: return B200;
        case 300: return B300;
        case 600: return B600;
        case 1200: return B1200;
        case 1800: return B1800;
        case 2400: return B2400;
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
#ifdef B57600
        case 57600: return B57600;
#endif
#ifdef B115200
        case 115200: return B115200;
#endif
#ifdef B230400
        case 230400: return B230400;
#endif
#ifdef B460800
        case 460800: return B460800;
#endif
#ifdef B500000
        case 500000: return B500000;
#endif
#ifdef B576000
        case 576000: return B576000;
#endif
#ifdef B921600
        case 921600: return B921600;
#endif
#ifdef B1000000
        case 1000000: return B1000000;
#endif
#ifdef B1152000
        case 1152000: return B1152000;
#endif
#ifdef B1500000
        case 1500000: return B1500000;
#endif
#ifdef B2000000
        case 2000000: return B2000000;
#endif
#ifdef B2500000
        case 2500000: return B2500000;
#endif
#ifdef B3000000
        case 3000000: return B3000000;
#endif
#ifdef B3500000
        case 3500000: return B3500000;
#endif
#ifdef B4000000
        case 4000000: return B4000000;
#endif
        default:
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
                std::cerr << "[LIBLSX] SerialPort::getPlatformBaudRate: Unsupported baud rate on POSIX: " << rate << std::endl;
            }
            return -1;
        }
#endif
    }

    bool SerialPort::create()
    {
        if (!detail::validEndpointText(portName)) return false;
        if (config_.dataBits < 5 || config_.dataBits > 8) return false;
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);

#ifdef _WIN32
        if (winSession_) return true;

        std::string fullPortName = portName;
        if (portName.size() > 3 && (portName.substr(0, 3) == "COM" || portName.substr(0, 3) == "com"))
        {
            try
            {
                int portNum = std::stoi(portName.substr(3));
                if (portNum > 9) fullPortName = "\\\\.\\" + portName;
            }
            catch (const std::invalid_argument&) {}
            catch (const std::out_of_range&) { return false; }
        }

        auto pending = std::make_shared<WinSession>();
        if (!pending->wake.valid()) return false;
        pending->handle = CreateFileA(fullPortName.c_str(),
                                      GENERIC_READ | GENERIC_WRITE,
                                      0,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_OVERLAPPED,
                                      nullptr);
        if (pending->handle == INVALID_HANDLE_VALUE)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] SerialPort::create: CreateFile failed for " << portName
                      << ". Error: " << GetLastError() << std::endl;
            return false;
        }

        DCB original{};
        original.DCBlength = sizeof(original);
        if (!GetCommState(pending->handle, &original)) return false;
        const int platformBaud = getPlatformBaudRate(baudRate > 0 ? baudRate : 0);
        if (platformBaud < 0) return false;

        DCB cfg = original;
        if (baudRate > 0) cfg.BaudRate = static_cast<DWORD>(platformBaud);
        cfg.ByteSize = static_cast<BYTE>(config_.dataBits);
        cfg.StopBits = config_.stopBits == StopBits::Two ? TWOSTOPBITS : ONESTOPBIT;
        switch (config_.parity) {
            case Parity::None: cfg.Parity = NOPARITY; cfg.fParity = FALSE; break;
            case Parity::Even: cfg.Parity = EVENPARITY; cfg.fParity = TRUE; break;
            case Parity::Odd:  cfg.Parity = ODDPARITY; cfg.fParity = TRUE; break;
        }
        cfg.fBinary = TRUE;
        cfg.fNull = FALSE;
        cfg.fErrorChar = FALSE;
        cfg.fAbortOnError = FALSE;
        cfg.fInX = FALSE;
        cfg.fOutX = FALSE;
        cfg.fOutxCtsFlow = config_.rtsCts ? TRUE : FALSE;
        cfg.fOutxDsrFlow = FALSE;
        cfg.fDsrSensitivity = FALSE;
        if (cfg.fDtrControl == DTR_CONTROL_HANDSHAKE) cfg.fDtrControl = DTR_CONTROL_ENABLE;
        cfg.fRtsControl = config_.rtsCts ? RTS_CONTROL_HANDSHAKE : RTS_CONTROL_ENABLE;
        if (!SetCommState(pending->handle, &cfg)) return false;
        pending->saved = original;
        pending->hasSaved = true;

        // 重叠 I/O 超时统一由 WaitForMultipleObjects 精确控制。
        COMMTIMEOUTS timeouts{};
        timeouts.ReadIntervalTimeout = MAXDWORD;
        timeouts.ReadTotalTimeoutMultiplier = 0;
        timeouts.ReadTotalTimeoutConstant = 0;
        timeouts.WriteTotalTimeoutMultiplier = 0;
        timeouts.WriteTotalTimeoutConstant = 0;
        if (!SetCommTimeouts(pending->handle, &timeouts)) return false;

        PurgeComm(pending->handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
        winSession_ = std::move(pending);
        return true;
#else
        if (session_) return true;
        const int speed = getPlatformBaudRate(baudRate > 0 ? baudRate : 0);
        if (speed < 0) return false;

        auto pending = std::make_shared<PosixSession>();
        if (!pending->wake.valid()) return false;
        int openFlags = O_RDWR | O_NOCTTY | O_NONBLOCK;
#ifdef O_CLOEXEC
        openFlags |= O_CLOEXEC;
#endif
        const int fd = pending->fd = ::open(portName.c_str(), openFlags);
        if (fd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] SerialPort::create: open failed for " << portName
                      << ". Error: " << strerror(errno) << std::endl;
            return false;
        }
#ifndef O_CLOEXEC
        (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

        if (::tcgetattr(fd, &pending->saved) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] SerialPort::create: tcgetattr failed. Error: " << strerror(errno) << std::endl;
            return false;
        }

        termios newtio = pending->saved;
        ::cfmakeraw(&newtio);
        newtio.c_cflag |= (CLOCAL | CREAD);
        newtio.c_cflag &= ~static_cast<tcflag_t>(CSIZE | PARENB | PARODD | CSTOPB);
        switch (config_.dataBits) {
            case 5: newtio.c_cflag |= CS5; break;
            case 6: newtio.c_cflag |= CS6; break;
            case 7: newtio.c_cflag |= CS7; break;
            case 8: newtio.c_cflag |= CS8; break;
            default: return false;
        }
        if (config_.parity == Parity::Even) newtio.c_cflag |= PARENB;
        else if (config_.parity == Parity::Odd) newtio.c_cflag |= (PARENB | PARODD);
        if (config_.stopBits == StopBits::Two) newtio.c_cflag |= CSTOPB;
#ifdef CRTSCTS
        if (config_.rtsCts) newtio.c_cflag |= CRTSCTS;
        else newtio.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
#else
        if (config_.rtsCts) return false;
#endif
        const speed_t inputRate = baudRate > 0 ? static_cast<speed_t>(speed) : ::cfgetispeed(&pending->saved);
        const speed_t outputRate = baudRate > 0 ? static_cast<speed_t>(speed) : ::cfgetospeed(&pending->saved);
        if (::cfsetospeed(&newtio, outputRate) < 0 || ::cfsetispeed(&newtio, inputRate) < 0)
            return false;
        newtio.c_cc[VTIME] = 0;
        newtio.c_cc[VMIN] = 1;

        if (::tcsetattr(fd, TCSANOW, &newtio) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);
            std::cerr << "[LIBLSX] SerialPort::create: tcsetattr failed. Error: " << strerror(errno) << std::endl;
            return false;
        }

        // 回读校验波特率（Linux PTY 忽略 CSIZE/PARENB/CSTOPB，因此不强校验帧格式位）。
        termios actual{};
        if (::tcgetattr(fd, &actual) < 0) return false;
        if (::cfgetospeed(&actual) != outputRate || ::cfgetispeed(&actual) != inputRate)
        {
            (void)::tcsetattr(fd, TCSANOW, &pending->saved);
            return false;
        }

        (void)::tcflush(fd, TCIOFLUSH);
        session_ = std::move(pending);
        return true;
#endif
    }

    bool SerialPort::send(const uint8_t* data, size_t size)
    {
        if (!data && size) return false;
#ifdef _WIN32
        std::shared_ptr<WinSession> session;
        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = winSession_;
            timeoutMs = sendTimeoutMs_;
        }
        if (!session) return false;
        if (size == 0) return true;
        const bool hasTimeout = timeoutMs > 0;
        const auto deadline = hasTimeout
            ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs)
            : std::chrono::steady_clock::time_point::max();
        std::unique_lock<std::timed_mutex> writer(session->writing, std::defer_lock);
        if (!hasTimeout) writer.lock();
        else if (!writer.try_lock_until(deadline)) return false;

        EventHandle ev;
        if (!ev.h) return false;
        size_t totalSent = 0;
        while (totalSent < size && !session->cancelled.load())
        {
            ResetEvent(ev.h);
            OVERLAPPED ov{};
            ov.hEvent = ev.h;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - totalSent, 64 * 1024));
            DWORD written = 0;
            BOOL ok = WriteFile(session->handle, data + totalSent, chunk, &written, &ov);
            if (!ok) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                if (waitOverlapped(session->handle, ov, session->wake, written, deadline, hasTimeout) <= 0)
                    return false;
            }
            if (written == 0) return false;
            totalSent += written;
        }
        return totalSent == size;
#else
        std::shared_ptr<PosixSession> session;
        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = session_;
            timeoutMs = sendTimeoutMs_;
        }
        if (!session) return false;
        if (size == 0) return true;
        const bool hasTimeout = timeoutMs > 0;
        const auto deadline = hasTimeout
            ? PosixSession::Clock::now() + std::chrono::milliseconds(timeoutMs)
            : PosixSession::Clock::time_point::max();
        std::unique_lock<std::timed_mutex> writer(session->writing, std::defer_lock);
        if (!hasTimeout) writer.lock();
        else if (!writer.try_lock_until(deadline)) return false;
        if (session->cancelled.load()) return false;
        for (size_t sent = 0; sent < size; ) {
            if (session->cancelled.load()) return false;
            const auto count = std::min<size_t>(size - sent, 64 * 1024);
            const ssize_t n = ::write(session->fd, data + sent, count);
            if (n > 0) {
                sent += static_cast<size_t>(n);
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) &&
                session->wait(POLLOUT, deadline) > 0) continue;
            return false;
        }
        return true;
#endif
    }

    int SerialPort::receive(uint8_t* buffer, size_t size)
    {
        if (!buffer && size) return -1;
#ifdef _WIN32
        std::shared_ptr<WinSession> session;
        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = winSession_;
            timeoutMs = receiveTimeoutMs_;
        }
        if (!session) return -1;
        if (size == 0) return 0;
        const bool hasTimeout = timeoutMs > 0;
        const auto deadline = hasTimeout
            ? std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs)
            : std::chrono::steady_clock::time_point::max();
        std::unique_lock<std::timed_mutex> reader(session->reading, std::defer_lock);
        if (!hasTimeout) reader.lock();
        else if (!reader.try_lock_until(deadline)) return session->cancelled.load() ? -1 : 0;
        if (session->cancelled.load()) return -1;

        EventHandle ev;
        if (!ev.h) return -1;
        const DWORD bytesToRead = static_cast<DWORD>(std::min<size_t>(size, std::numeric_limits<int>::max()));
        while (!session->cancelled.load())
        {
            ResetEvent(ev.h);
            OVERLAPPED ov{};
            ov.hEvent = ev.h;
            DWORD bytesRead = 0;
            BOOL ok = ReadFile(session->handle, buffer, bytesToRead, &bytesRead, &ov);
            if (ok) {
                if (bytesRead > 0) return static_cast<int>(bytesRead);
                // MAXDWORD ReadIntervalTimeout 立即返回 0 字节时使用 WaitCommEvent 等待到达或取消。
                DWORD mask = 0;
                if (!SetCommMask(session->handle, EV_RXCHAR)) return -1;
                ResetEvent(ev.h);
                OVERLAPPED evOv{};
                evOv.hEvent = ev.h;
                if (!WaitCommEvent(session->handle, &mask, &evOv)) {
                    if (GetLastError() != ERROR_IO_PENDING) return -1;
                    const int w = waitOverlapped(session->handle, evOv, session->wake, bytesRead, deadline, hasTimeout);
                    if (w <= 0) return w;
                }
                continue;
            }
            if (GetLastError() != ERROR_IO_PENDING) return -1;
            const int w = waitOverlapped(session->handle, ov, session->wake, bytesRead, deadline, hasTimeout);
            if (w <= 0) return w;
            if (bytesRead > 0) return static_cast<int>(bytesRead);
        }
        return -1;
#else
        std::shared_ptr<PosixSession> session;
        int timeoutMs = 0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            session = session_;
            timeoutMs = receiveTimeoutMs_;
        }
        if (!session) return -1;
        if (size == 0) return 0;
        const bool hasTimeout = timeoutMs > 0;
        const auto deadline = hasTimeout
            ? PosixSession::Clock::now() + std::chrono::milliseconds(timeoutMs)
            : PosixSession::Clock::time_point::max();
        std::unique_lock<std::timed_mutex> reader(session->reading, std::defer_lock);
        if (!hasTimeout) reader.lock();
        else if (!reader.try_lock_until(deadline)) return session->cancelled.load() ? -1 : 0;
        if (session->cancelled.load()) return -1;
        for (;;) {
            const auto ready = session->wait(POLLIN, deadline);
            if (ready <= 0) return ready;
            const auto count = std::min<size_t>(size, std::numeric_limits<int>::max());
            const auto n = ::read(session->fd, buffer, count);
            if (n > 0) return static_cast<int>(n);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            return -1;
        }
#endif
    }

    void SerialPort::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx);
#ifdef _WIN32
        auto session = std::move(winSession_);
        if (!session) return;
        session->cancelled.store(true);
        session->wake.signal();
        (void)CancelIoEx(session->handle, nullptr);
        std::scoped_lock drain(session->reading, session->writing);
        if (session->hasSaved) {
            (void)SetCommState(session->handle, &session->saved);
            session->hasSaved = false;
        }
        CloseHandle(session->handle);
        session->handle = INVALID_HANDLE_VALUE;
#else
        auto session = std::move(session_);
        if (!session) return;
        session->cancelled.store(true);
        session->wake.signal();
        std::scoped_lock drain(session->reading, session->writing);
        while (::tcsetattr(session->fd, TCSANOW, &session->saved) < 0 && errno == EINTR) {}
        ::close(session->fd);
        session->fd = -1;
#endif
    }

    SerialPort::~SerialPort()
    {
        close();
    }

    bool SerialPort::setSendTimeout(int timeout_ms)
    {
        if (timeout_ms < -1) return false;
        std::lock_guard<std::mutex> lock(mtx);
        sendTimeoutMs_ = timeout_ms > 0 ? timeout_ms : 0;
        return true;
    }

    bool SerialPort::setReceiveTimeout(int timeout_ms)
    {
        if (timeout_ms < -1) return false;
        std::lock_guard<std::mutex> lock(mtx);
        receiveTimeoutMs_ = timeout_ms > 0 ? timeout_ms : 0;
        return true;
    }
} // namespace LSX_LIB::DataTransfer
