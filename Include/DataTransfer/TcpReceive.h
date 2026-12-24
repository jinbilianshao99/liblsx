#pragma once

namespace LSX_LIB::DataTransfer {

/**
 * @brief TCP 接收状态，区分数据到达、超时、对端正常关闭、本地取消与错误。
 */
enum class TcpStatus {
    Data,
    Timeout,
    PeerClosed,
    Cancelled,
    Error
};

/**
 * @brief TCP 带状态接收结果。
 */
struct TcpReceive {
    TcpStatus status = TcpStatus::Error;
    int bytes = 0;

    /// 映射到旧 receive() 返回值语义：Data->bytes，Timeout/PeerClosed->0，Cancelled/Error->-1。
    int legacyCount() const noexcept {
        switch (status) {
            case TcpStatus::Data:       return bytes;
            case TcpStatus::Timeout:    return 0;
            case TcpStatus::PeerClosed: return 0;
            case TcpStatus::Cancelled:  return -1;
            case TcpStatus::Error:      return -1;
        }
        return -1;
    }
};

} // namespace LSX_LIB::DataTransfer
