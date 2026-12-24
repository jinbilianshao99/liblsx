/**********************************
 * @file RegisterAccess.h
 * @author 连思鑫
 * @date 10/11/2023
 * @version 1.0
 * @brief 用于通过 /dev/mem mmap 直接读写物理寄存器地址的类。
 *
 * @details
 * 该类直接复用 BRAMMapper 通过 /dev/mem 映射目标 32 位寄存器并读写，
 * 不再调用外部 devmem 或 shell。使用前需要 /dev/mem 访问权限（root 或 CAP_SYS_RAWIO）。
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
#include <cstdint>
#include <sys/wait.h>
#include <string>
#include <stdexcept>
#include "BRAMMapper.h"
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
 * @brief 用于读写 32 位物理寄存器地址的类。
 *
 * @details
 * 该类通过 BRAMMapper 直接映射 /dev/mem 读写目标地址（需要 /dev/mem 访问权限），
 * 不再启动 shell 或外部 devmem 工具。
 */
    class RegisterAccess {
    private:
        std::uint64_t phys_; ///< 目标寄存器的物理地址

    public:
        /**
         * @brief 构造函数，初始化寄存器地址。
         *
         * @param phys_addr 要操作的寄存器物理地址。
         */
        explicit RegisterAccess(unsigned long phys_addr) : phys_(static_cast<std::uint64_t>(phys_addr)) {
        }

        /**
         * @brief 读取 32 位寄存器的值。
         *
         * @return unsigned int 读取到的寄存器值。
         *
         * @throws std::runtime_error 如果打开 /dev/mem、映射或参数校验失败。
         */
        unsigned int readRegister() {
            try {
                BRAMMapper mapper(phys_, sizeof(std::uint32_t));
                return static_cast<unsigned int>(mapper.read<std::uint32_t>(0));
            } catch (const std::invalid_argument& e) {
                throw std::runtime_error(e.what());
            }
        }

        /**
         * @brief 将 32 位值写入寄存器。
         *
         * @param value 要写入寄存器的值。
         *
         * @throws std::runtime_error 如果打开 /dev/mem、映射或参数校验失败。
         */
        void writeRegister(unsigned int value) {
            try {
                BRAMMapper mapper(phys_, sizeof(std::uint32_t));
                mapper.write<std::uint32_t>(0, static_cast<std::uint32_t>(value));
            } catch (const std::invalid_argument& e) {
                throw std::runtime_error(e.what());
            }
        }
    };
}

#endif //KKTRAFFIC_REGISTERACCESS_H
