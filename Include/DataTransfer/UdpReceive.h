#pragma once

namespace LSX_LIB::DataTransfer {

// Only Complete may be processed, including a valid zero-byte datagram.
// Truncated consumes the datagram; its prefix in the buffer must be discarded.
enum class UdpStatus { Complete, Truncated, Timeout, Error };

struct UdpReceive {
    UdpStatus status = UdpStatus::Error;
    int bytes = 0; // Valid only for Complete.

    int legacyCount() const noexcept {
        return status == UdpStatus::Complete ? bytes :
               status == UdpStatus::Timeout ? 0 : -1;
    }
};

} // namespace LSX_LIB::DataTransfer
