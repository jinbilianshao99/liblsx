
#include "Pipe.h"

#include <algorithm> // For std::min
#include <mutex>   // For std::mutex, std::lock_guard, std::unique_lock
#include <condition_variable> // For std::condition_variable
#include <chrono> // For std::chrono::milliseconds
// #include <iostream>  // For example output - prefer logging
#include "LockGuard.h"
#include "MultiLockGuard.h"

namespace LSX_LIB {
    namespace Memory {

        Pipe::Pipe() {
            // Constructor implementation (if needed beyond default)
            // std::cout << "Pipe: Created." << std::endl; // Use logging
        }

        Pipe::~Pipe() {
            // Destructor implementation (if needed beyond default)
            // std::cout << "Pipe: Destroyed." << std::endl; // Use logging
        }

        void Pipe::Clear() {
            LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_);// Thread safe clear
            byte_stream_.clear(); // std::deque::clear()
            // std::cout << "Pipe: Cleared." << std::endl; // Use logging
            // cv_write_.notify_all(); // Notify potential waiting writers (if bounded pipe)
            cv_read_.notify_all(); // Notify potential waiting readers (they will read 0 bytes)
        }


        size_t Pipe::Write(const uint8_t *data, size_t size) {
            if (data == nullptr || size == 0) {
                return 0;
            }
            LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_);// Thread safe write

            // Optional: check and wait if pipe is full (for bounded pipe)
            // if (byte_stream_.size() + size > capacity_) { /* handle full */ }

            size_t bytes_to_write = size; // In unbounded pipe, write all

            // 批量插入代替逐字节 push_back：一次区间 insert，避免 n 次函数调用开销
            byte_stream_.insert(byte_stream_.end(), data, data + bytes_to_write);
            // std::cout << "Pipe: Wrote " << bytes_to_write << " bytes." << std::endl; // Use logging

            cv_read_.notify_all(); // Notify readers (all waiting readers might be able to read now)

            return bytes_to_write;
        }

        size_t Pipe::Write(const std::vector<uint8_t> &data) {
            return Write(data.data(), data.size());
        }


        size_t Pipe::Read(uint8_t *buffer, size_t size) {
            if (buffer == nullptr || size == 0) {
                return 0;
            }
            LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_);// Thread safe read

            // Optional: check and wait if pipe is empty (for blocking read, handled in ReadBlocking)

            size_t bytes_to_read = std::min(size, byte_stream_.size());

            // 批量复制 + 一次区间 erase，代替逐字节 front/pop_front（每次 O(n) 前移）
            std::copy(byte_stream_.begin(), byte_stream_.begin() + bytes_to_read, buffer);
            byte_stream_.erase(byte_stream_.begin(), byte_stream_.begin() + bytes_to_read);
            // std::cout << "Pipe: Read " << bytes_to_read << " bytes." << std::endl; // Use logging

            // cv_write_.notify_all(); // Notify writers (if bounded pipe and space was freed)

            return bytes_to_read;
        }

        std::vector<uint8_t> Pipe::Read(size_t size) {
            return ReadBlocking(size, 0);
        }

        size_t Pipe::Peek(uint8_t *buffer, size_t size) const {
            if (buffer == nullptr || size == 0) {
                return 0;
            }
            LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_);// Thread safe peek

            size_t bytes_to_peek = std::min(size, byte_stream_.size());

            // 批量复制代替逐字节访问
            std::copy_n(byte_stream_.begin(), bytes_to_peek, buffer);
            // std::cout << "Pipe: Peeked " << bytes_to_peek << " bytes." << std::endl; // Use logging
            return bytes_to_peek;
        }

        std::vector<uint8_t> Pipe::Peek(size_t size) const {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto end = byte_stream_.begin() + std::min(size, byte_stream_.size());
            return {byte_stream_.begin(), end};
        }


// --- Data Access Functions (Blocking) ---
        namespace {
        bool waitForBytes(std::unique_lock<std::mutex>& lock, std::condition_variable& cv,
                          const std::deque<uint8_t>& bytes, long timeout_ms) {
            const auto ready = [&] { return !bytes.empty(); };
            if (timeout_ms == 0) return ready();
            if (timeout_ms > 0)
                return cv.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
            cv.wait(lock, ready);
            return true;
        }
        } // namespace

        size_t Pipe::ReadBlocking(uint8_t *buffer, size_t size, long timeout_ms) {
            if (!buffer || !size) return 0;
            std::unique_lock<std::mutex> lock(mutex_);
            if (!waitForBytes(lock, cv_read_, byte_stream_, timeout_ms)) return 0;
            const auto n = std::min(size, byte_stream_.size());
            const auto end = byte_stream_.begin() + n;
            std::copy(byte_stream_.begin(), end, buffer);
            byte_stream_.erase(byte_stream_.begin(), end);
            return n;
        }

        std::vector<uint8_t> Pipe::ReadBlocking(size_t size, long timeout_ms) {
            if (!size) return {};
            std::unique_lock<std::mutex> lock(mutex_);
            if (!waitForBytes(lock, cv_read_, byte_stream_, timeout_ms)) return {};
            const auto end = byte_stream_.begin() + std::min(size, byte_stream_.size());
            std::vector<uint8_t> result(byte_stream_.begin(), end);
            byte_stream_.erase(byte_stream_.begin(), end);
            return result;
        }

        size_t Pipe::WriteBlocking(const uint8_t *data, size_t size, long timeout_ms) {
            (void)timeout_ms; // 阻塞式写入：一直等到写出，timeout_ms 为预留参数
            if (data == nullptr || size == 0) {
                return 0;
            }
            std::unique_lock<std::mutex> lock(mutex_); // Use unique_lock for condition variables

            // Optional: check and wait if pipe is full (for bounded pipe)
            // if (byte_stream_.size() + size > capacity_) {
            //     if (timeout_ms == 0) return 0;
            //     auto duration = std::chrono::milliseconds(timeout_ms);
            //     if (!cv_write_.wait_for(lock, duration, [&]{ return byte_stream_.size() + size <= capacity_; })) {
            //          return 0; // Timeout or failed to free enough space
            //     }
            //      if (byte_stream_.size() + size > capacity_) return 0; // Still full after wait
            // }

            size_t bytes_to_write = size; // In unbounded pipe, write all

            byte_stream_.insert(byte_stream_.end(), data, data + bytes_to_write);
            // std::cout << "Pipe: WriteBlocking put " << bytes_to_write << " bytes." << std::endl; // Use logging
            cv_read_.notify_all(); // Notify readers

            return bytes_to_write;
        }

        size_t Pipe::WriteBlocking(const std::vector<uint8_t> &data, long timeout_ms) {
            return WriteBlocking(data.data(), data.size(), timeout_ms);
        }


// --- Status Functions ---
        bool Pipe::IsEmpty() const {
            std::lock_guard<std::mutex> lock(mutex_);
            return byte_stream_.empty();
        }

        size_t Pipe::Size() const {
            std::lock_guard<std::mutex> lock(mutex_);
            return byte_stream_.size();
        }

// bool Pipe::IsFull() const { /* ... */ } // If bounded
// size_t Pipe::Capacity() const { /* ... */ } // If bounded

    } // namespace Memory
} // namespace LSX_LIB