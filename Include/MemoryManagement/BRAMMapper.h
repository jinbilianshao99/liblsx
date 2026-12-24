/**
 * @file BRAMMapper.h
 * @brief 提供将物理内存映射到用户空间，并支持线程安全的读写操作的功能。
 * @author 连思鑫
 *
 * 该类用于将指定的物理地址区域映射到用户空间，并提供对该内存区域的读写操作。所有的读写操作均为线程安全的，并且类内部使用互斥锁保证数据的一致性。
 * 类中还包含了对内存映射的地址对齐处理，确保映射的起始地址是页面大小的倍数，避免映射时可能出现的内存访问异常。
 *
 * 示例代码：
 * @code
    #include "BRAMMapper.h"
    #include <iostream>
    #include <vector>

    int main() {
        try {
            // 要映射的物理地址和大小
            off_t physicalAddress = 0x40020000;
            size_t mapSize = 12800;

            // 创建 BRAMMapper 实例
            BRAMMapper bram(physicalAddress, mapSize);

            // 读取 12800 字节的数据
            std::vector<uint8_t> data(mapSize);
            for (size_t offset = 0; offset < mapSize; ++offset) {
                data[offset] = bram.read<uint8_t>(offset);
            }

            // 打印部分数据以验证
            for (size_t i = 0; i < 16; ++i) { // 只打印前 16 字节
                std::cout << "Byte " << i << ": 0x" << std::hex << static_cast<int>(data[i]) << std::endl;
            }

        } catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << std::endl;
        }

        return 0;
    }
 * @endcode
 */

#ifndef BRAM_MAPPER_H
#define BRAM_MAPPER_H
#pragma once
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <cstdint>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <type_traits>
/**
 * @brief LSX 库的根命名空间。
 */
namespace LSX_LIB::Memory {
/**
 * @class BRAMMapper
 * @brief 提供对物理内存区域的映射及读写操作。
 *
 * 该类将物理内存地址映射到用户空间，并提供线程安全的内存读写接口。所有读写操作都通过内存映射方式进行。
 */
    class BRAMMapper {
    public:
        /**
         * @brief 构造函数，初始化物理地址和映射大小。
         *
         * @param physicalAddress 物理地址。
         * @param mapSize 映射大小。
         */
        BRAMMapper(std::uint64_t physicalAddress, size_t mapSize)
                : physicalAddress_(alignToPage(physicalAddress)),
                  baseOffset_(static_cast<size_t>(physicalAddress - physicalAddress_)),
                  mapSize_(mapSize),
                  mappingSize_(adjustSizeForAlignment(baseOffset_, mapSize)),
                  mappedBase_(nullptr),
                  fd_(-1) {
            mapMemory();
        }

        /**
         * @brief 析构函数，解除内存映射。
         */
        ~BRAMMapper() {
            unmapMemory();
        }

        /**
         * @brief 读取指定偏移的值（线程安全）。
         *
         * @tparam T 数据类型（如 uint32_t, uint64_t 等）。
         * @param offset 读取的偏移位置。
         * @return 读取的值。
         *
         * @throws std::out_of_range 如果偏移超出映射区域。
         */
        template<typename T>
        T read(size_t offset) {
            static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>,
                          "BRAMMapper::read<T> requires a trivially copyable non-pointer type");
            std::lock_guard<std::mutex> lock(mutex_);
            validateOffset<T>(offset);
            return *reinterpret_cast<volatile T *>(static_cast<uint8_t *>(mappedBase_) + baseOffset_ + offset);
        }

        /**
         * @brief 向指定偏移写入值（线程安全）。
         *
         * @tparam T 数据类型（如 uint32_t, uint64_t 等）。
         * @param offset 写入的偏移位置。
         * @param value 写入的值。
         *
         * @throws std::out_of_range 如果偏移超出映射区域。
         */
        template<typename T>
        void write(size_t offset, T value) {
            static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>,
                          "BRAMMapper::write<T> requires a trivially copyable non-pointer type");
            std::lock_guard<std::mutex> lock(mutex_);
            validateOffset<T>(offset);
            *reinterpret_cast<volatile T *>(static_cast<uint8_t *>(mappedBase_) + baseOffset_ + offset) = value;
        }

    private:
        std::uint64_t physicalAddress_; // 物理地址
        size_t baseOffset_;
        size_t mapSize_; // 映射大小
        size_t mappingSize_;
        void *mappedBase_; // 映射的基地址
        int fd_; // 文件描述符
        std::mutex mutex_; // 线程安全互斥锁

        /**
         * @brief 将物理地址映射到页面边界。
         *
         * @param address 物理地址。
         * @return 对齐后的物理地址。
         */
        static std::uint64_t alignToPage(std::uint64_t address) {
            long pageSize = sysconf(_SC_PAGESIZE);
            if (pageSize <= 0) {
                throw std::runtime_error("Failed to get page size");
            }
            const auto page = static_cast<std::uint64_t>(pageSize);
            return address - address % page;
        }

        /**
         * @brief 调整映射大小以适应内存对齐要求。
         *
         * @param address 物理地址。
         * @param size 映射的原始大小。
         * @return 调整后的映射大小。
         */
        static size_t adjustSizeForAlignment(size_t offset, size_t size) {
            if (!size || size > std::numeric_limits<size_t>::max() - offset)
                throw std::invalid_argument("Invalid mapping size");
            return size + offset;
        }

        /**
         * @brief 映射内存区域。
         *
         * 打开/dev/mem文件并通过mmap将指定物理地址区域映射到用户空间。
         *
         * @throws std::runtime_error 如果打开或映射失败。
         */
        void mapMemory() {
#if defined(__GLIBC__) && !defined(__LP64__) && !(defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64)
            if (physicalAddress_ > static_cast<std::uint64_t>(std::numeric_limits<off64_t>::max()))
                throw std::invalid_argument("Physical address out of range");
#else
            if (physicalAddress_ > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()))
                throw std::invalid_argument("Physical address out of range");
#endif
            fd_ = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
            if (fd_ < 0) {
                throw std::runtime_error("Failed to open /dev/mem");
            }

#if defined(__GLIBC__) && !defined(__LP64__) && !(defined(_FILE_OFFSET_BITS) && _FILE_OFFSET_BITS == 64)
            mappedBase_ = ::mmap64(nullptr, mappingSize_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_,
                                   static_cast<off64_t>(physicalAddress_));
#else
            mappedBase_ = mmap(nullptr, mappingSize_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_,
                               static_cast<off_t>(physicalAddress_));
#endif
            if (mappedBase_ == MAP_FAILED) {
                close(fd_);
                fd_ = -1;
                throw std::runtime_error("Memory mapping failed");
            }
            close(fd_);
            fd_ = -1;
        }

        /**
         * @brief 解除内存映射。
         */
        void unmapMemory() {
            if (mappedBase_ && mappedBase_ != MAP_FAILED) {
                munmap(mappedBase_, mappingSize_);
            }
            if (fd_ >= 0) {
                close(fd_);
            }
        }

        /**
         * @brief 验证偏移是否超出映射区域。
         *
         * @tparam T 数据类型（如 uint32_t, uint64_t 等）。
         * @param offset 偏移位置。
         *
         * @throws std::out_of_range 如果偏移超出映射区域。
         */
        template<typename T>
        void validateOffset(size_t offset) const {
            if (offset > mapSize_ || sizeof(T) > mapSize_ - offset ||
                (baseOffset_ + offset) % alignof(T) != 0) {
                throw std::out_of_range("Offset out of range");
            }
        }
    };
}

#endif // BRAM_MAPPER_H
