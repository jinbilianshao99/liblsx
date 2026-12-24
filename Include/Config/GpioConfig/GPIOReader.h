#ifndef KKTRAFFIC_GPIOREADER_H
#define KKTRAFFIC_GPIOREADER_H
#pragma once

#include <cerrno>
#include <string>

#ifdef _WIN32
#include <fstream>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace LSX_LIB::Config {

/**
 * @brief sysfs GPIO 读写封装（保留历史 API 兼容；新项目推荐 Linux chardev v2 GpioLine）。
 * @details POSIX 下校验常规文件并使用 O_CLOEXEC 与完整写入检查，无全局 std::cerr 副作用。
 */
class GPIOReader {
public:
    explicit GPIOReader(const std::string& gpioPath)
        : gpioPath_(gpioPath),
          valueFilePath_(gpioPath.empty() ? std::string{} : (gpioPath + "/value")),
          hasError_(false) {
        if (gpioPath_.empty() || gpioPath_.find('\0') != std::string::npos ||
            !checkFileExistence(valueFilePath_)) {
            hasError_ = true;
        }
    }

    bool readGPIOState() {
        bool state = false;
        return tryReadGPIOState(state) && state;
    }

    /// 读取成功返回 true 并写入高/低电平。失败时输出值不变。
    bool tryReadGPIOState(bool& state) const {
        if (hasError_) return false;
#ifdef _WIN32
        std::ifstream file(valueFilePath_);
        char value = 0;
        if (!(file >> value) || (value != '0' && value != '1')) return false;
        file >> std::ws;
        if (!file.eof() || file.bad()) return false;
        state = (value == '1');
        return true;
#else
        if (!isRegularFile(valueFilePath_)) return false;
        int flags = O_RDONLY;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int fd = ::open(valueFilePath_.c_str(), flags);
        if (fd < 0) return false;
#ifndef O_CLOEXEC
        (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        char buf[32]{};
        ssize_t total = 0;
        while (total < static_cast<ssize_t>(sizeof(buf))) {
            const ssize_t n = ::read(fd, buf + total, sizeof(buf) - static_cast<std::size_t>(total));
            if (n > 0) {
                total += n;
                continue;
            }
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) {
                ::close(fd);
                return false;
            }
            break;
        }
        ::close(fd);
        if (total == 0) return false;
        char value = 0;
        bool seen = false;
        for (ssize_t i = 0; i < total; ++i) {
            const char c = buf[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
            if (seen || (c != '0' && c != '1')) return false;
            value = c;
            seen = true;
        }
        if (!seen) return false;
        state = (value == '1');
        return true;
#endif
    }

    bool WriteGPIOState(bool state) {
        if (hasError_) return false;
#ifdef _WIN32
        std::ofstream valueFile(valueFilePath_);
        if (!valueFile.is_open()) return false;
        valueFile.put(state ? '1' : '0');
        valueFile.flush();
        valueFile.close();
        return !valueFile.fail();
#else
        if (!isRegularFile(valueFilePath_)) return false;
        int flags = O_WRONLY | O_TRUNC;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int fd = ::open(valueFilePath_.c_str(), flags);
        if (fd < 0) return false;
#ifndef O_CLOEXEC
        (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
        const char ch = state ? '1' : '0';
        ssize_t written = 0;
        do {
            written = ::write(fd, &ch, 1);
        } while (written < 0 && errno == EINTR);
        const int closeRc = ::close(fd);
        return written == 1 && closeRc == 0;
#endif
    }

    bool hanError() const noexcept { return hasError_; }

private:
#ifndef _WIN32
    static bool isRegularFile(const std::string& path) noexcept {
        struct stat st{};
        return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
    }
#endif

    static bool checkFileExistence(const std::string& filePath) noexcept {
#ifdef _WIN32
        std::ifstream file(filePath);
        return file.good();
#else
        return isRegularFile(filePath);
#endif
    }

    std::string gpioPath_;
    std::string valueFilePath_;
    bool hasError_;
};

} // namespace LSX_LIB::Config

#endif // KKTRAFFIC_GPIOREADER_H
