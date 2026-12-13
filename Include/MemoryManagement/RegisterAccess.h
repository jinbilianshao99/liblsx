/**********************************
 * @file RegisterAccess.h
 * @author 连思鑫
 * @date 10/11/2023
 * @version 1.0
 * @brief 用于通过devmem工具读写寄存器地址的类。
 *
 * @details
 * 该类封装了通过devmem工具读写寄存器地址的功能，提供了简单的接口来读取和写入寄存器的值。
 *
 * @example
 * 以下是一个使用示例：
 * @code
 * int main() {
 *     RegisterAccess regAccess(0x4000000C); // 初始化寄存器地址
 *     int value = regAccess.readRegister(); // 读取寄存器的值
 *     // 命令失败或输出解析失败会抛出 std::runtime_error。
 *     std::cout << "Original Value: " << std::hex << value << std::endl;
 *     int inverted_value = ~value; // 对值取反
 *     std::cout << "Inverted Value: " << std::hex << inverted_value << std::endl;
 *     regAccess.writeRegister(inverted_value); // 将取反后的值写入寄存器
 *     return 0;
 * }
 * @endcode
 *************************************/

#ifndef KKTRAFFIC_REGISTERACCESS_H
#define KKTRAFFIC_REGISTERACCESS_H
#pragma once
#include <iostream>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <cctype>
#include <limits>
#include <sys/wait.h>
#include <string>
#include <stdexcept>
/**
 * @brief LSX 库的根命名空间。
 */
namespace LSX_LIB::Memory {
    namespace detail {
        // Both system() and pclose() return an encoded wait status.
        inline void checkRegisterStatus(int status) {
            if (status == -1) throw std::runtime_error("devmem: command execution failed");
            if (!WIFEXITED(status)) throw std::runtime_error("devmem: abnormal termination");
            if (WEXITSTATUS(status) != 0)
                throw std::runtime_error("devmem: exit code " + std::to_string(WEXITSTATUS(status)));
        }

        inline unsigned int checkedRegisterValue(const char* line, int status) {
            checkRegisterStatus(status);
            if (!line || line[0] != '0' || (line[1] != 'x' && line[1] != 'X') ||
                !std::isxdigit(static_cast<unsigned char>(line[2])))
                throw std::runtime_error("devmem: missing hexadecimal output");
            char* end = nullptr;
            errno = 0;
            const auto value = std::strtoul(line, &end, 16);
            if (errno == ERANGE || value > std::numeric_limits<unsigned int>::max())
                throw std::runtime_error("devmem: output out of range");
            while (std::isspace(static_cast<unsigned char>(*end))) ++end;
            if (*end) throw std::runtime_error("devmem: unexpected output");
            return static_cast<unsigned int>(value);
        }
    } // namespace detail

/**
 * @class RegisterAccess
 * @brief 用于读写寄存器地址的类。
 *
 * @details
 * 该类通过调用devmem工具实现对寄存器地址的读写操作。
 */
    class RegisterAccess {
    private:
        std::string devmem_command; ///< 用于存储devmem命令的字符串

    public:
        /**
         * @brief 构造函数，初始化寄存器地址。
         *
         * @param phys_addr 要操作的寄存器物理地址。
         */
        RegisterAccess(unsigned long phys_addr) : devmem_command("devmem " + std::to_string(phys_addr)) {
        }

        /**
         * @brief 读取寄存器的值。
         *
         * @return unsigned int 读取到的寄存器值。
         *
         * @throws std::runtime_error 如果执行命令失败或读取值失败。
         *
         * @example
         * @code
         * RegisterAccess regAccess(0x4000000C);
         * int value = regAccess.readRegister();
         * std::cout << "Value: " << std::hex << value << std::endl;
         * @endcode
         */
        unsigned int readRegister() {
            FILE* pipe = ::popen(devmem_command.c_str(), "r");
            if (!pipe) throw std::runtime_error("devmem: cannot open pipe");
            char line[128]{};
            const auto n = std::fread(line, 1, sizeof(line) - 1, pipe);
            const bool valid = std::feof(pipe) && !std::ferror(pipe) &&
                               !std::memchr(line, 0, n);
            const int status = ::pclose(pipe);
            return detail::checkedRegisterValue(valid ? line : nullptr, status);
        }

        /**
         * @brief 将值写入寄存器。
         *
         * @param value 要写入寄存器的值。
         *
         * @throws std::runtime_error 如果执行命令失败。
         *
         * @example
         * @code
         * RegisterAccess regAccess(0x4000000C);
         * regAccess.writeRegister(0x1234);
         * @endcode
         */
        void writeRegister(unsigned int value) {
            std::string write_command = devmem_command + " 32 " + std::to_string(value);
            detail::checkRegisterStatus(std::system(write_command.c_str()));
        }
    };
}

#endif //KKTRAFFIC_REGISTERACCESS_H
