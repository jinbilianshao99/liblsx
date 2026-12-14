#include "SharedMemory.h"
#include "SharedMemoryCleanup.h"
#include <cstdio>

#include <iostream>
#include <cstring> // For strncpy, memcpy
#include <algorithm> // For std::min
#include <stdexcept> // For exceptions
#include "LockGuard.h"
#include "MultiLockGuard.h"

// Include OS-specific headers here for implementation
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else // POSIX
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/types.h>
#include <unistd.h>
#include <cerrno> // For errno
#endif


namespace LSX_LIB {
namespace Memory {

SharedMemory::SharedMemory() {
    // std::cout << "SharedMemory: Instance created." << std::endl; // Use logging
}

SharedMemory::~SharedMemory() {
    // std::cout << "SharedMemory: Instance destroying." << std::endl; // Use logging
    // Detach if still attached
    Detach();
    // Destroy only if this instance created it and it's not already marked for deletion
    if (IsOwner()) Destroy();
}

bool SharedMemory::Create(const std::string& key_or_name, size_t size) {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect instance state during creation

    if (size == 0) {
        std::cerr << "[LIBLSX] SharedMemory: Create failed. Size must be greater than 0." << std::endl;
        return false;
    }
    if (!CanAcquireLocked()) {
         std::cerr << "[LIBLSX] SharedMemory: Create failed. Already managing a segment ('" << key_name_ << "'). Detach first; owners must Destroy before reuse." << std::endl;
         return false;
    }

    key_name_ = key_or_name;
    size_ = size; // Store requested size

#ifdef _WIN32
    // Windows specific implementation
    LPCSTR win_name = key_or_name.c_str();

    hMapFile_ = CreateFileMappingA(
        INVALID_HANDLE_VALUE, // Use paging file
        NULL,                 // Default security
        PAGE_READWRITE,       // Read/write access
        static_cast<DWORD>(static_cast<std::uint64_t>(size) >> 32),  // High-order DWORD of size
        (DWORD)(size & 0xFFFFFFFF), // Low-order DWORD of size
        win_name); // Object name

    if (hMapFile_ == NULL) {
        std::cerr << "[LIBLSX] SharedMemory [Win]: CreateFileMapping failed for '" << key_or_name << "' (" << GetLastError() << ")." << std::endl;
        key_name_ = ""; size_ = 0; // Reset state
        return false;
    }

    // Check if the mapping object already existed (we are the creator if not)
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
         is_owner_ = true;
         // std::cout << "SharedMemory [Win]: Created segment '" << key_or_name << "' size " << size << std::endl; // Use logging
    } else {
         is_owner_ = false; // It existed, we just got a handle to it
         // std::cout << "SharedMemory [Win]: Opened existing segment '" << key_or_name << "' size " << size << std::endl; // Use logging
         // Note: If opening existing, the actual size is determined by the creator.
         // A robust library might check actual size vs requested size here using GetFileSize, etc.
    }

    // Attach/map the view
    lpBaseAddress_ = MapViewOfFile(
        hMapFile_,            // Handle to map object
        FILE_MAP_ALL_ACCESS,  // Read/write permission
        0, 0, size);

    if (lpBaseAddress_ == NULL) {
        std::cerr << "[LIBLSX] SharedMemory [Win]: MapViewOfFile failed (" << GetLastError() << ")." << std::endl;
        if (DetachLocked()) is_owner_ = false; // Keep pending handle on close failure.
        return false;
    }
    // std::cout << "SharedMemory [Win]: Attached to segment at address: " << lpBaseAddress_ << std::endl; // Use logging
    return true;

#else // POSIX specific implementation
    const key_t key = ftok(key_or_name.c_str(), 'R');
    if (key == -1) {
        std::cerr << "[LIBLSX] SharedMemory [POSIX]: ftok failed for '" << key_or_name << "' (" << errno << ": " << strerror(errno) << ")." << std::endl;
        key_name_ = ""; size_ = 0; // Reset state
        return false;
    }
    // std::cout << "SharedMemory [POSIX]: Generated key: " << key << " from '" << key_or_name << "'" << std::endl; // Use logging


    shm_id_ = shmget(key, size, IPC_CREAT | IPC_EXCL | 0600); // Try creating exclusively

    if (shm_id_ == -1) {
         if (errno == EEXIST) {
             // Creation failed because it exists. Fail the 'Create' call as per its purpose.
             std::cerr << "[LIBLSX] SharedMemory [POSIX]: Failed to create segment with key " << key << " because it already exists." << std::endl;
         } else {
            std::cerr << "[LIBLSX] SharedMemory [POSIX]: Failed to create segment (" << errno << ": " << strerror(errno) << ")." << std::endl;
         }
         key_name_ = ""; size_ = 0; // Reset state
         return false; // Creation failed
    } else {
        // Only the creating process may remove this segment.
        creator_pid_ = ::getpid();
        is_owner_ = true;
        // std::cout << "SharedMemory [POSIX]: Created segment ID: " << shm_id_ << " key: " << key << " size: " << size << std::endl; // Use logging
    }

    // Attach the shared memory segment
    shm_address_ = shmat(shm_id_, nullptr, 0); // Attach anywhere with default flags
    if (shm_address_ == (void*)-1) {
        std::cerr << "[LIBLSX] SharedMemory [POSIX]: Failed to attach segment ID " << shm_id_ << " (" << errno << ": " << strerror(errno) << ")." << std::endl;
        // If we created it, clean up the segment ID as we couldn't attach
        shm_address_ = nullptr;
        DestroyLocked(); // Keep ownership if marking for deletion fails.
        return false; // Attachment failed
    }

    // std::cout << "SharedMemory [POSIX]: Attached to segment ID " << shm_id_ << " at address: " << shm_address_ << std::endl; // Use logging
    return true;
#endif
}


bool SharedMemory::Open(const std::string& key_or_name, size_t size) {
     LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect instance state

#ifdef _WIN32
     if (size == 0) {
         std::cerr << "[LIBLSX] SharedMemory: Open failed. Size must be greater than 0." << std::endl;
         return false;
     }
#endif
      if (!CanAcquireLocked()) {
         std::cerr << "[LIBLSX] SharedMemory: Open failed. Already managing a segment ('" << key_name_ << "'). Detach first; owners must Destroy before reuse." << std::endl;
         return false;
      }

     key_name_ = key_or_name;
     size_ = size; // Store requested size

#ifdef _WIN32
     // Windows specific: Use OpenFileMapping to open an existing one
     LPCSTR win_name = key_or_name.c_str();
     hMapFile_ = OpenFileMappingA(
        FILE_MAP_ALL_ACCESS, // Read/write access
        FALSE,               // Do not inherit the handle
        win_name); // Object name

     if (hMapFile_ == NULL) {
         std::cerr << "[LIBLSX] SharedMemory [Win]: OpenFileMapping failed for '" << key_or_name << "' (" << GetLastError() << ")." << std::endl;
         key_name_ = ""; size_ = 0; // Reset state
         return false;
     }
     is_owner_ = false; // We are just opening, not creating

     // Attach/map the view
     lpBaseAddress_ = MapViewOfFile(
        hMapFile_,            // Handle to map object
        FILE_MAP_ALL_ACCESS,  // Read/write permission
        0, 0, size); // Specify size (can be less than total mapping size)

     if (lpBaseAddress_ == NULL) {
         std::cerr << "[LIBLSX] SharedMemory [Win]: MapViewOfFile failed during open (" << GetLastError() << ")." << std::endl;
         DetachLocked(); // Keep pending handle on close failure.
         return false;
     }
     // std::cout << "SharedMemory [Win]: Opened and attached to segment '" << key_or_name << "' at address: " << lpBaseAddress_ << std::endl; // Use logging
     return true;

#else // POSIX specific: Opening an existing segment
     const key_t key = ftok(key_or_name.c_str(), 'R');
     if (key == -1) {
         std::cerr << "[LIBLSX] SharedMemory [POSIX]: ftok failed for opening '" << key_or_name << "' (" << errno << ": " << strerror(errno) << ")." << std::endl;
         key_name_ = ""; size_ = 0; // Reset state
         return false;
     }
     // std::cout << "SharedMemory [POSIX]: Generated key for opening: " << key << std::endl; // Use logging

     // Get the shared memory segment ID (do not create)
     shm_id_ = shmget(key, 0, 0); // Size 0 and flags 0 to just get the ID

     if (shm_id_ == -1) {
          std::cerr << "[LIBLSX] SharedMemory [POSIX]: Failed to get segment ID for key " << key << " (" << errno << ": " << strerror(errno) << "). Segment might not exist or permissions are wrong." << std::endl;
          key_name_ = ""; size_ = 0; // Reset state
          return false;
     }
     struct shmid_ds segment{};
     if (shmctl(shm_id_, IPC_STAT, &segment) != 0) {
         shm_id_ = -1; key_name_.clear(); size_ = 0;
         return false;
     }
     const auto capacity = static_cast<std::size_t>(segment.shm_segsz);
     size_ = size == 0 || size > capacity ? capacity : size;
     is_owner_ = false; // We are not the creator
     // std::cout << "SharedMemory [POSIX]: Opened segment with key " << key << ", ID: " << shm_id_ << std::endl; // Use logging

     // Attach the shared memory segment
     shm_address_ = shmat(shm_id_, nullptr, 0);
     if (shm_address_ == (void*)-1) {
         std::cerr << "[LIBLSX] SharedMemory [POSIX]: Failed to attach segment ID " << shm_id_ << " during open (" << errno << ": " << strerror(errno) << ")." << std::endl;
         shm_id_ = -1; shm_address_ = nullptr; key_name_ = ""; size_ = 0; // Reset state
         return false;
     }
     // std::cout << "SharedMemory [POSIX]: Attached to segment ID " << shm_id_ << " during open at address: " << shm_address_ << std::endl; // Use logging
     return true;
#endif
}


bool SharedMemory::CanAcquireLocked() const {
#ifdef _WIN32
    if (hMapFile_ != nullptr) return false; // A failed close may outlive the view.
#endif
    return !IsAttachedLocked() && !IsOwnerLocked() && key_name_.empty();
}

void SharedMemory::Detach() {
    (void)TryDetach();
}

bool SharedMemory::TryDetach() {
    std::lock_guard<std::mutex> lock(mutex_);
    return DetachLocked();
}

bool SharedMemory::DetachLocked() {
#ifdef _WIN32
    const bool detached = detail::detachWindows(lpBaseAddress_, hMapFile_,
        [](void* view) {
            if (UnmapViewOfFile(view)) return true;
            std::fprintf(stderr, "[LIBLSX] SharedMemory: UnmapViewOfFile failed (%lu).\n",
                         static_cast<unsigned long>(GetLastError()));
            return false;
        },
        [](void* handle) {
            if (CloseHandle(handle)) return true;
            std::fprintf(stderr, "[LIBLSX] SharedMemory: CloseHandle failed (%lu).\n",
                         static_cast<unsigned long>(GetLastError()));
            return false;
        });
#else
    const bool detached = detail::releaseMapping(shm_address_, [](void* address) {
        if (shmdt(address) == 0) return true;
        std::fprintf(stderr, "[LIBLSX] SharedMemory: shmdt failed (%d).\n", errno);
        return false;
    });
#endif
    if (!IsAttachedLocked()) size_ = 0;
    if (detached) key_name_.clear();
    return detached;
}

bool SharedMemory::Destroy() {
    std::lock_guard<std::mutex> lock(mutex_);
    return DestroyLocked();
}

bool SharedMemory::DestroyLocked() {
    if (!IsOwnerLocked()) return false;
    const bool detached = DetachLocked();
#ifdef _WIN32
    if (!detached) return false;
#else
    if (!detail::removeSysVSegment(shm_id_, detached, [](int id) {
        if (shmctl(id, IPC_RMID, nullptr) == 0) return true;
        std::fprintf(stderr, "[LIBLSX] SharedMemory: IPC_RMID failed for %d (%d).\n", id, errno);
        return false;
    })) return false;
    creator_pid_ = -1;
#endif
    is_owner_ = false;
    return true;
}

void* SharedMemory::GetAddress() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return GetAddressLocked();
}

void* SharedMemory::GetAddressLocked() const {
    if (!IsAttachedLocked()) {
        // std::cerr << "SharedMemory: Cannot get address, not attached." << std::endl; // Use logging
        return nullptr;
    }
#ifdef _WIN32
    return lpBaseAddress_;
#else // POSIX
    return shm_address_;
#endif
}

size_t SharedMemory::Write(size_t offset, const uint8_t* data, size_t size) {
    if (data == nullptr || size == 0) {
        return 0;
    }
    LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect access to shared memory pointer and size_

    if (!IsAttachedLocked()) { // Check locked by lock_guard
         // std::cerr << "SharedMemory: Write failed. Not attached." << std::endl; // Use logging
         return 0;
    }

    if (offset >= size_) {
        // std::cerr << "SharedMemory: Write out of bounds. Offset: " << offset << ", Size: " << size << ", Segment size: " << size_ << std::endl; // Use logging
        return 0; // Offset is beyond the segment size
    }

     size_t bytes_to_write = std::min(size, size_ - offset);
     if (bytes_to_write > 0) {
         uint8_t* dest = static_cast<uint8_t*>(GetAddressLocked()) + offset;
         std::memcpy(dest, data, bytes_to_write);
        // std::cout << "SharedMemory: Wrote " << bytes_to_write << " bytes at offset " << offset << "." << std::endl; // Use logging
     }
     return bytes_to_write;
}

size_t SharedMemory::Write(size_t offset, const std::vector<uint8_t>& data) {
    return Write(offset, data.data(), data.size());
}


size_t SharedMemory::Read(size_t offset, uint8_t* buffer, size_t size) const {
    if (buffer == nullptr || size == 0) {
        return 0;
    }
    LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect access to shared memory pointer and size_

    if (!IsAttachedLocked()) { // Check locked by lock_guard
         // std::cerr << "SharedMemory: Read failed. Not attached." << std::endl; // Use logging
         return 0;
    }

    if (offset >= size_) {
        // std::cerr << "SharedMemory: Read out of bounds. Offset: " << offset << ", Size: " << size << ", Segment size: " << size_ << std::endl; // Use logging
        return 0; // Offset is beyond the segment size
    }

    size_t bytes_to_read = std::min(size, size_ - offset);
     if (bytes_to_read > 0) {
        const uint8_t* src = static_cast<const uint8_t*>(GetAddressLocked()) + offset;
        std::memcpy(buffer, src, bytes_to_read);
        // std::cout << "SharedMemory: Read " << bytes_to_read << " bytes from offset " << offset << "." << std::endl; // Use logging
     }
    return bytes_to_read;
}

std::vector<uint8_t> SharedMemory::Read(size_t offset, size_t size) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!size || !IsAttachedLocked() || offset >= size_) return {};
    const auto* begin = static_cast<const uint8_t*>(GetAddressLocked()) + offset;
    return {begin, begin + (std::min)(size, size_ - offset)};
}


size_t SharedMemory::GetSize() const {
    LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect access to size_
    return size_; // Returns the size this instance was created/opened with
}

bool SharedMemory::IsAttached() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return IsAttachedLocked();
}

bool SharedMemory::IsAttachedLocked() const {
#ifdef _WIN32
    return lpBaseAddress_ != nullptr;
#else // POSIX
    return shm_address_ != nullptr && shm_address_ != reinterpret_cast<void*>(-1);
#endif
}

bool SharedMemory::IsOwner() const {
     LSX_LIB::LockManager::LockGuard<std::mutex> lock(mutex_); // Protect access to is_owner_
    return IsOwnerLocked();
}

bool SharedMemory::IsOwnerLocked() const {
#ifdef _WIN32
    return is_owner_;
#else
    return is_owner_ && creator_pid_ == ::getpid();
#endif
}

// Conceptual Exists implementation (platform dependent)
// static bool SharedMemory::Exists(const std::string& key_or_name) {
// #ifdef _WIN32
//     // Windows: Try to open the mapping object without full access
//     HANDLE hMapFile = OpenFileMappingA(FILE_MAP_READ, FALSE, key_or_name.c_str());
//     if (hMapFile == NULL) {
//         return GetLastError() != ERROR_FILE_NOT_FOUND;
//     } else {
//         CloseHandle(hMapFile);
//         return true;
//     }
// #else // POSIX
//     // POSIX: Use ftok and shmget with IPC_RMID flag to check existence and permissions
//     key_t key = ftok(key_or_name.c_str(), 'R');
//     if (key == -1) return false; // ftok failed (file might not exist or other issue)
//     int shm_id = shmget(key, 0, 0); // Try to get ID without creating
//     return shm_id != -1; // If shmget succeeds, it exists (and is accessible)
// #endif
// }


} // namespace Memory
} // namespace LSX_LIB