#include "SerialPort.h"
#include "EndpointText.h"
#include <iostream> // 包含 std::cerr, std::cout
#include <cstring> // 包含 memset
#include <limits> // 包含 numeric_limits
#include <algorithm>
#ifndef _WIN32
#include <atomic>
#include <chrono>
#include <poll.h>
#endif

namespace LSX_LIB::DataTransfer
{
#ifndef _WIN32
    struct SerialPort::PosixSession {
        using Clock = std::chrono::steady_clock;
        int fd = -1;
        termios saved{};
        std::atomic_bool cancelled{false};
        std::mutex reading, writing;

        ~PosixSession() {
            // Also handles errors before create() publishes the session.
            if (fd >= 0) ::close(fd);
        }

        // Nonblocking fd, bounded cancellation latency. No total send limit:
        // very slow baud rates and large transfers must remain possible.
        int wait(short events, Clock::time_point deadline = Clock::time_point::max()) const {
            using namespace std::chrono;
            while (!cancelled.load()) {
                int slice = 20;
                if (deadline != Clock::time_point::max()) {
                    const auto left = ceil<milliseconds>(deadline - Clock::now()).count();
                    if (left <= 0) return 0;
                    if (left < slice) slice = static_cast<int>(left);
                }
                pollfd pfd{fd, events, 0};
                const int n = ::poll(&pfd, 1, slice);
                if (n == 0 || (n < 0 && errno == EINTR)) continue;
                if (n < 0 || cancelled.load() || !(pfd.revents & events)) return -1;
                return 1;
            }
            return -1;
        }
    };
#endif

    SerialPort::SerialPort(const std::string& port, int baud)
        : portName(port), baudRate(baud)
    {
    }

    int SerialPort::getPlatformBaudRate(int baudRate)
    {
#ifdef _WIN32
        switch (baudRate)
        {
        case 0: return 0; // 使用 DCB 中的默认值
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
        // 注意：更高波特率可能需要直接使用数值
        // case 230400: return 230400; // CBR_230400 在某些头文件中有定义
        // case 460800: return 460800;
        default:
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
                std::cerr << "[LIBLSX] SerialPort::getPlatformBaudRate: Unsupported baud rate on Windows: " << baudRate <<
                    std::endl;
            }
            return -1; // 指示不支持的波特率
        }
#else // POSIX
        switch (baudRate)
        {
        case 0: return 0; // 由 create 保留现有波特率，不能将 B0 写入设备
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
        case 57600: return B57600;
        case 115200: return B115200;
        case 230400: return B230400;
        case 460800: return B460800;
        case 500000: return B500000;
        case 576000: return B576000;
        case 921600: return B921600;
        case 1000000: return B1000000;
        case 1152000: return B1152000;
        case 1500000: return B1500000;
        case 2000000: return B2000000;
        case 2500000: return B2500000;
        case 3000000: return B3000000;
        case 3500000: return B3500000;
        case 4000000: return B4000000;
        default:
            {
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
                std::cerr << "[LIBLSX] SerialPort::getPlatformBaudRate: Unsupported baud rate on POSIX: " << baudRate <<
                    std::endl;
            }
            return -1; // 指示不支持的波特率
        }
#endif
    }

    bool SerialPort::create()
    {
        if (!detail::validEndpointText(portName)) return false;
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (hComm != INVALID_HANDLE_VALUE) return true;
#else
        if (session_) return true;
#endif

#ifdef _WIN32
        // Windows 实现
        // 对于 COM 端口号 > 9 的，需要添加 "\\\\.\\" 前缀
        std::string fullPortName = portName;
        if (portName.size() > 3 && (portName.substr(0, 3) == "COM" || portName.substr(0, 3) == "com"))
        {
            try
            {
                int portNum = std::stoi(portName.substr(3));
                if (portNum > 9)
                {
                    fullPortName = "\\\\.\\" + portName;
                }
            }
            catch (const std::invalid_argument& ia)
            {
                // 端口名不是 COMx 格式，忽略 stoi 错误
                // LSX_LIB::LockManager::LockGuard<std::mutex> lock(g_error_mutex);
                // std::cerr << "SerialPort::create: Port name '" << portName << "' is not in COMx format. " << ia.what() << std::endl;
            } catch (const std::out_of_range& oor)
            {
                // 端口号过大
                LSX_LIB::LockManager::LockGuard<std::mutex> lock(g_error_mutex);
                std::cerr << "[LIBLSX] SerialPort::create: Port number out of range for '" << portName << "'. " << oor.what() <<
                    std::endl;
                return false;
            }
        }


        hComm = CreateFileA(fullPortName.c_str(), // 端口名称
                            GENERIC_READ | GENERIC_WRITE, // 期望的访问权限
                            0, // 共享模式
                            NULL, // 安全属性
                            OPEN_EXISTING, // 创建方式：打开现有设备
                            0, // FILE_ATTRIBUTE_NORMAL,    // 标志和属性 (0 for 同步阻塞 I/O)
                            NULL); // 模板文件句柄 (串口不需要)

        if (hComm == INVALID_HANDLE_VALUE)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::create: CreateFile failed for " << portName << ". Error: " << GetLastError() <<
                std::endl;
            return false;
        }

        // Capture the failing call's error before rollback, close, or logging.
        const auto failOpen = [&](const char* step, DWORD error, DCB* restore = nullptr) {
            if (restore) SetCommState(hComm, restore);
            CloseHandle(hComm);
            hComm = INVALID_HANDLE_VALUE;
            {
                std::lock_guard<std::mutex> lock_err(g_error_mutex);
                std::cerr << "[LIBLSX] SerialPort::create: " << step
                          << " failed. Error: " << error << std::endl;
            }
            SetLastError(error);
            return false;
        };

        DCB original{};
        original.DCBlength = sizeof(original);
        if (!GetCommState(hComm, &original)) return failOpen("GetCommState", GetLastError());
        const int platformBaud = getPlatformBaudRate(baudRate);
        if (platformBaud < 0) return failOpen("baud rate", ERROR_INVALID_PARAMETER);

        // Binary 8N1: preserve fixed DTR/RTS levels but never inherit handshake
        // modes, character filtering/replacement or software flow control.
        DCB config = original;
        if (baudRate != 0) config.BaudRate = platformBaud;
        config.ByteSize = 8;
        config.StopBits = ONESTOPBIT;
        config.Parity = NOPARITY;
        config.fBinary = TRUE;
        config.fParity = FALSE;
        config.fNull = FALSE;
        config.fErrorChar = FALSE;
        config.fAbortOnError = FALSE;
        config.fInX = FALSE;
        config.fOutX = FALSE;
        config.fOutxCtsFlow = FALSE;
        config.fOutxDsrFlow = FALSE;
        config.fDsrSensitivity = FALSE;
        if (config.fDtrControl == DTR_CONTROL_HANDSHAKE) config.fDtrControl = DTR_CONTROL_ENABLE;
        if (config.fRtsControl == RTS_CONTROL_HANDSHAKE || config.fRtsControl == RTS_CONTROL_TOGGLE)
            config.fRtsControl = RTS_CONTROL_ENABLE;
        if (!SetCommState(hComm, &config)) return failOpen("SetCommState", GetLastError());

        COMMTIMEOUTS timeouts{};
        timeouts.ReadTotalTimeoutConstant = 100;
        timeouts.WriteTotalTimeoutConstant = 100;
        if (!SetCommTimeouts(hComm, &timeouts))
            return failOpen("SetCommTimeouts", GetLastError(), &original);

        // 清空缓冲区 (可选)
        PurgeComm(hComm, PURGE_RXCLEAR | PURGE_TXCLEAR);


        return true;
#else // POSIX 实现
        const int speed = getPlatformBaudRate(baudRate);
        if (speed < 0) return false;

        auto pending = std::make_shared<PosixSession>();
        const int fd = pending->fd = ::open(portName.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        auto& oldtio = pending->saved;
        if (fd < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::create: open failed for " << portName << ". Error: " << strerror(errno) <<
                std::endl;
            return false;
        }

        // 获取当前设置，以便关闭时恢复
        if (tcgetattr(fd, &oldtio) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::create: tcgetattr failed. Error: " << strerror(errno) << std::endl;
            return false;
        }

        struct termios newtio;
        std::memset(&newtio, 0, sizeof(newtio)); // 清零结构体

        // 配置设置 (8N1, 启用接收器, 忽略调制解调器状态线)
        newtio.c_cflag = CS8 | CLOCAL | CREAD;
        const speed_t inputRate = baudRate ? static_cast<speed_t>(speed) : cfgetispeed(&oldtio);
        const speed_t outputRate = baudRate ? static_cast<speed_t>(speed) : cfgetospeed(&oldtio);
        if (cfsetospeed(&newtio, outputRate) < 0 || cfsetispeed(&newtio, inputRate) < 0)
        {
            return false;
        }
        newtio.c_iflag = IGNPAR; // 忽略奇偶校验错误的字节
        newtio.c_oflag = 0; // 无输出处理 (原始模式)
        newtio.c_lflag = 0; // 无行处理 (原始模式)

        // poll enforces the read deadline; never block in read/write itself.
        newtio.c_cc[VTIME] = 0;
        newtio.c_cc[VMIN] = 1;

        // 清除线路上的数据并激活设置
        tcflush(fd, TCIFLUSH); // 丢弃输入缓冲区中的数据
        if (tcsetattr(fd, TCSANOW, &newtio) < 0)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::create: tcsetattr failed. Error: " << strerror(errno) << std::endl;
            return false;
        }

        session_ = std::move(pending);
        return true;
#endif
    }

    bool SerialPort::send(const uint8_t* data, size_t size)
    {
        if (!data && size) return false;
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(mtx);
        if (hComm == INVALID_HANDLE_VALUE)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::send: Port not created or closed." << std::endl;
            return false;
        }

        // WriteFile 一次写入的最大字节数是 DWORD 的最大值，但对于串口通常远小于此
        // 这里的循环确保所有字节都被尝试写入
        size_t totalSent = 0;
        while (totalSent < size)
        {
            size_t remaining = size - totalSent;
            DWORD bytesToWrite = static_cast<DWORD>(std::min(
                remaining, static_cast<size_t>(std::numeric_limits<DWORD>::max()))); // 确保不超过 DWORD 最大值

            DWORD bytesWritten = 0;
            bool ok = WriteFile(hComm, // 串口句柄
                                data + totalSent, // 数据缓冲区偏移
                                bytesToWrite, // 本次写入的字节数
                                &bytesWritten, // 实际写入的字节数
                                NULL); // Overlapped (同步 I/O 使用 NULL)

            if (!ok)
            {
                // 检查 GetLastError 获取详细信息
                DWORD err = GetLastError();
                // A failed call may already have sent a prefix. Do not replay it.
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
                std::cerr << "[LIBLSX] SerialPort::send: WriteFile failed. Error: " << err << std::endl;
                return false; // 写入失败
            }
            // 如果 WriteFile 成功，bytesWritten 指示实际写入字节数
            if (bytesWritten < bytesToWrite && bytesWritten > 0)
            {
                // 写入不完整，但有部分写入，继续循环
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
                std::cerr << "[LIBLSX] SerialPort::send: Warning - WriteFile incomplete (" << bytesWritten << "/" << bytesToWrite
                    << "), continuing." << std::endl;
            }
            else if (bytesWritten == 0 && bytesToWrite > 0 && ok)
            {
                // 请求写入但实际写入0字节，且无错误（可能由于 timeouts 配置）
                // 在某些 timeout 配置下，WriteFile 可能会返回 TRUE 和 bytesWritten = 0 表示超时或无数据写入
                // 这通常发生在 WriteTotalTimeoutConstant 和 WriteTotalTimeoutMultiplier 都很小或为0时
                LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
                std::cerr << "[LIBLSX] SerialPort::send: Warning - WriteFile wrote 0 bytes (" << bytesWritten << "/" <<
                    bytesToWrite << "), check timeouts." << std::endl;
                // 这里可能需要根据超时配置决定是重试还是失败
                return false; // 假设写 0 字节意味着出现了问题或无法满足写请求
            }

            totalSent += bytesWritten; // 累计实际写入字节数
        }
        return true; // 所有数据发送完毕
#else // POSIX
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        lock.unlock();
        if (!session) return false;
        std::lock_guard<std::mutex> writer(session->writing);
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
                session->wait(POLLOUT) > 0) continue;
            return false;
        }
        return true;
#endif
    }

    int SerialPort::receive(uint8_t* buffer, size_t size)
    {
        if (!buffer && size) return -1;
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(mtx);
        if (hComm == INVALID_HANDLE_VALUE)
        {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::receive: Port not created or closed." << std::endl;
            return -1; // 指示错误
        }

        DWORD bytesRead = 0;
        // ReadFile 一次读取的最大字节数是 DWORD 的最大值，但对于串口通常远小于此
        // 这里读取最多 size 字节，由 COMMTIMEOUTS 控制超时行为
        DWORD bytesToRead = static_cast<DWORD>(std::min<size_t>(size, std::numeric_limits<int>::max()));
        // 确保不超过 DWORD 最大值

        bool ok = ReadFile(hComm, // 串口句柄
                           buffer, // 缓冲区
                           bytesToRead, // 本次读取的字节数
                           &bytesRead, // 实际读取的字节数
                           NULL); // Overlapped (同步读取使用 NULL)

        if (!ok)
        {
            DWORD err = GetLastError();
            // 处理 ReadFile 的超时错误 (通常返回 FALSE 和 GetLastError 是 WAIT_TIMEOUT)
            if (err == WAIT_TIMEOUT)
            {
                // LSX_LIB::LockManager::LockGuard<std::mutex> lock(g_error_mutex);
                // std::cerr << "SerialPort::receive: ReadFile timed out." << std::endl; // 超时可能不是错误
                return 0; // 将超时视为读取 0 字节
            }
            LSX_LIB::LockManager::LockGuard<std::mutex> lock_err(g_error_mutex);// 锁定错误输出
            std::cerr << "[LIBLSX] SerialPort::receive: ReadFile failed. Error: " << err << std::endl;
            return -1; // 指示错误
        }

        return static_cast<int>(bytesRead); // 返回实际读取到的字节数 (>= 0)
#else // POSIX
        std::unique_lock<std::mutex> lock(mtx);
        const auto session = session_;
        lock.unlock();
        if (!session) return -1;
        std::lock_guard<std::mutex> reader(session->reading);
        if (session->cancelled.load()) return -1;
        if (size == 0) return 0;
        const auto deadline = PosixSession::Clock::now() + std::chrono::milliseconds(100);
        for (;;) {
            const auto ready = session->wait(POLLIN, deadline);
            if (ready <= 0) return ready;
            const auto count = std::min<size_t>(size, std::numeric_limits<int>::max());
            const auto n = ::read(session->fd, buffer, count);
            if (n > 0) return static_cast<int>(n);
            if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
            return -1; // hangup or device error
        }
#endif
    }

    void SerialPort::close()
    {
        LSX_LIB::LockManager::LockGuard<std::mutex> lock(mtx); // 锁定互斥锁

#ifdef _WIN32
        if (hComm != INVALID_HANDLE_VALUE)
        {
            CloseHandle(hComm);
            hComm = INVALID_HANDLE_VALUE; // 设置句柄为无效状态
            // {
            //     std::lock_guard<std::mutex> lock_out(g_error_mutex); // 锁定输出
            //     std::cout << "SerialPort: Windows port closed." << std::endl;
            // }
        }
#else // POSIX
        auto session = std::move(session_);
        if (!session) return;
        session->cancelled.store(true);
        // Active I/O never reacquires mtx. Queued calls hold this session,
        // observe cancellation, and cannot touch a newly opened descriptor.
        std::scoped_lock drain(session->reading, session->writing);
        while (::tcsetattr(session->fd, TCSANOW, &session->saved) < 0 && errno == EINTR) {}
        ::close(session->fd);
        session->fd = -1;
#endif
    }

    SerialPort::~SerialPort()
    {
        close(); // 确保在析构时调用 close
    }

    // The fixed platform policies are not configurable via ICommunication.
    bool SerialPort::setSendTimeout(int /* timeout_ms */)
    {
        return false;
    }

    bool SerialPort::setReceiveTimeout(int /* timeout_ms */)
    {
        return false;
    }
} // namespace LSX_LIB
