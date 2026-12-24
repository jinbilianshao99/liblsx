/**
 * @file FrameParser.h
 * @brief LIBLSX 工具库 - 通用协议帧解析模块
 * @details 提供 LSX_LIB::Protocol 命名空间下的流式帧提取工具：
 *  - FrameParser：可配置的"帧头/帧尾/长度字段/转义/校验"解析器，
 *    逐字节喂入（feed）即可从杂乱字节流中切出完整帧，天然处理粘包/半包。
 *  - extractFrames：一次性按指定帧头、帧尾提取完整帧。
 *
 * 构造时分配帧缓冲，配置时可能分配帧头前缀表等。常规逐字节解析复用缓冲；
 * 回调重入 feed 可能再分配一个缓冲，回调自身和批量提取的分配另计。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-11
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * #include "Protocol/FrameParser.h"
 *
 * LSX_LIB::Protocol::FrameParser parser;
 * parser.setHeader({0xAA, 0x55});
 * parser.setEnder({0x0D, 0x0A});
 * parser.onFrame([](const std::uint8_t* frame, std::size_t len) {
 *     handle(frame, len);   // frame 含帧头帧尾的完整帧
 * });
 *
 * // 串口收到数据后逐字节喂入
 * for (auto b : recv_bytes) parser.feed(b);
 * @endcode
 
 *
 * ### 线程安全 (@thread_safety)
 * FrameParser 实例不可多线程共享（内部缓冲无锁）；回调在 feed() 调用者线程同步执行。
 */
#pragma once

#include <utility>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <stdexcept>

#include "Checksum/Checksum.h"

namespace LSX_LIB {
namespace Protocol {

/// 帧校验结果
enum class CheckResult : std::uint8_t
{
    Ok = 0,        ///< 校验通过
    Failed,        ///< 校验失败
    NotConfigured  ///< 未配置校验
};

/**
 * @class FrameParser
 * @brief 通用流式帧解析器（帧头帧尾 + 可选长度/转义/校验）
 *
 * 状态机：SEEK_HEADER → IN_FRAME → (ESC) → COMPLETE。
 * 帧头匹配失败时保留最长可用前缀重新匹配，避免"帧头中含部分匹配"被吞掉。
 * 输出帧包含帧头与帧尾（可通过 contentOf() 去掉）。
 */
class FrameParser
{
public:
    /// 历史建议值，不是硬限制。头、尾和内容合计须能放入 max_frame。
    static constexpr std::size_t kMaxHeader = 8;
    static constexpr std::size_t kMaxEnder = 8;

    using FrameCallback = std::function<void(const std::uint8_t*, std::size_t)>;
    using CheckCallback = std::function<bool(const std::uint8_t*, std::size_t)>;

    explicit FrameParser(std::size_t max_frame = 4096)
        : buf_(max_frame), max_frame_(max_frame) {}

    // ---- 配置 ----

    void setHeader(std::vector<std::uint8_t> h);
    void setEnder(std::vector<std::uint8_t> e) { ender_ = std::move(e); reset(); }
    void setEscapeByte(std::uint8_t esc) { escape_ = esc; use_escape_ = true; reset(); }
    void disableEscape() { use_escape_ = false; reset(); }

    /// 分隔模式传去掉头尾的内容，长度模式传帧头后的全部数据（含长度字段）。
    /// 校验只读，不重入或修改解析器。异常时拒绝当前帧、清理状态并原样传播。
    void setCheckCallback(CheckCallback cb) { check_cb_ = std::move(cb); }

    /// 变长帧：长度字段从帧头之后第 len_offset 字节开始，占 len_bytes 字节（默认小端，可选大端），
    /// 长度值表示"帧头+长度字段之后的剩余字节数"（含载荷与帧尾）。设置后不依赖帧尾。
    /// @throws std::invalid_argument 字段宽度不是 1、2 或 4 字节。
    void setLengthField(std::size_t len_offset, std::size_t len_bytes, bool big_endian = false)
    {
        if (len_bytes != 1 && len_bytes != 2 && len_bytes != 4)
            throw std::invalid_argument("Length field must use 1, 2, or 4 bytes");
        use_length_ = true;
        len_offset_ = len_offset;
        len_bytes_ = len_bytes;
        length_big_endian_ = big_endian;
        reset();
    }

    /// 关闭长度字段模式并重置内部状态。
    void disableLengthField() { use_length_ = false; length_big_endian_ = false; reset(); }

    /// 通过校验即计入 accepted。同步回调可重入 feed/reset；视图仅在回调内有效。
    /// 成帧回调抛出的异常原样传播；已接受的计数和嵌套输入状态保留。
    /// 空回调保持兼容（不替换）。请在成帧回调外登记、替换或清空它。
    void onFrame(FrameCallback cb) { if (cb) on_frame_ = std::move(cb); }
    void clearFrameCallback() { on_frame_ = nullptr; }

    // ---- 喂入 ----

    /// 逐字节喂入；每切出一帧调用一次 onFrame 回调。
    /// 未终止帧用满容量后，下一字节仍可作为新帧头的开头。
    void feed(std::uint8_t b);

    /// 批量喂入：与逐字节状态机保持相同的回调次序；空指针视为无输入。
    void feed(const std::uint8_t* data, std::size_t len);

    void reset() { buf_len_ = 0; state_ = State::SeekHeader; matched_ = 0; expected_total_ = 0; ender_begin_ = 0; }

    /// 已缓存但尚未成帧的字节数（调试用）
    std::size_t pending() const { return buf_len_; }

    /// 去掉帧头帧尾后的内容区间（配合 onFrame 使用）
    static bool contentOf(const std::uint8_t* frame, std::size_t len,
                          std::size_t header_len, std::size_t ender_len,
                          const std::uint8_t** out, std::size_t* out_len)
    {
        if (!frame || !out || !out_len || header_len > len || ender_len > len - header_len) return false;
        *out = frame + header_len;
        *out_len = len - header_len - ender_len;
        return true;
    }

    /// 帧统计
    std::size_t framesAccepted() const { return accepted_; }
    std::size_t framesRejected() const { return rejected_; }

private:
    enum class State : std::uint8_t { SeekHeader, InFrame, Escaped };

    void finishFrame(bool valid);
    bool matchesEnder() const;
    bool runCheck() const;
    std::size_t declaredLength() const;

    std::vector<std::uint8_t> header_;
    std::vector<std::size_t> header_prefix_;
    std::vector<std::uint8_t> ender_;
    std::uint8_t escape_ = 0;
    bool use_escape_ = false;
    bool use_length_ = false;
    bool length_big_endian_ = false;
    std::size_t len_offset_ = 0;
    std::size_t len_bytes_ = 1;
    CheckCallback check_cb_;
    FrameCallback on_frame_;

    std::vector<std::uint8_t> buf_;
    std::size_t max_frame_;
    std::size_t buf_len_ = 0;
    State state_ = State::SeekHeader;
    std::size_t matched_ = 0;
    std::size_t accepted_ = 0;
    std::size_t rejected_ = 0;
    std::size_t ender_begin_ = 0; // 首个可参与帧尾匹配的字节
    std::size_t expected_total_ = 0;   // 长度字段模式下的整帧长度
};

/**
 * @brief 一次性从缓冲区中提取所有完整帧（无状态，适合已收齐一批数据的场景）
 * @param data 输入字节流
 * @param len 输入长度
 * @param header 帧头
 * @param ender 帧尾
 * @param out 输出：每个元素为一帧（含帧头帧尾）
 * @return 解析器当前缓存的字节数（含部分匹配的帧头）；跨批解析可使用 FrameParser
 */
std::size_t extractFrames(const std::uint8_t* data, std::size_t len,
                          const std::vector<std::uint8_t>& header,
                          const std::vector<std::uint8_t>& ender,
                          std::vector<std::vector<std::uint8_t>>& out);

} // namespace Protocol
} // namespace LSX_LIB
