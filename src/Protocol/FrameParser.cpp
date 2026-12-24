/**
 * @file FrameParser.cpp
 * @brief FrameParser 实现
 */
#include "Protocol/FrameParser.h"

#include <algorithm>
#include <cstring>

namespace LSX_LIB {
namespace Protocol {

void FrameParser::setHeader(std::vector<std::uint8_t> header)
{
    std::vector<std::size_t> prefix(header.size());
    for (std::size_t i = 1, matched = 0; i < header.size(); ++i)
    {
        while (matched && header[i] != header[matched]) matched = prefix[matched - 1];
        if (header[i] == header[matched]) ++matched;
        prefix[i] = matched;
    }
    header_ = std::move(header);
    header_prefix_ = std::move(prefix);
    reset();
}

void FrameParser::feed(std::uint8_t b)
{
    if (max_frame_ == 0 || header_.size() > max_frame_)
    {
        ++rejected_;
        return;
    }
    // 外层成帧回调持有原缓冲时，只有重入者才需要新的缓冲。
    if (buf_.empty()) buf_.resize(max_frame_);
    // A complete frame at exactly the limit has already been dispatched.
    // Reject an unterminated one before consuming this byte, even when
    // the first header byte also happens to be the escape marker.
    if (buf_len_ >= max_frame_)
    {
        ++rejected_;
        reset();
        if (header_.empty()) return; // no sync marker: retain legacy discard policy
    }
    if (state_ == State::SeekHeader && !header_.empty())
    {
        while (matched_ && b != header_[matched_]) matched_ = header_prefix_[matched_ - 1];
        if (b == header_[matched_]) ++matched_;
        buf_len_ = matched_;
        if (matched_ == header_.size())
        {
            std::copy(header_.begin(), header_.end(), buf_.begin());
            state_ = State::InFrame;
            matched_ = 0;
        }
        return;
    }
    if (state_ == State::SeekHeader) state_ = State::InFrame;

    // ---- InFrame / Escaped ----
    const bool escaped = state_ == State::Escaped;
    if (escaped)
        state_ = State::InFrame;
    else if (use_escape_ && b == escape_)
    {
        state_ = State::Escaped;
        return;   // 转义字节本身不入帧
    }

    buf_[buf_len_++] = b;
    if (escaped)
    {
        // 转义后的字节不参与帧尾匹配，但仍是一个解码字节，可能正好补齐长度帧。
        ender_begin_ = buf_len_;
        if (!use_length_) return;
    }

    if (use_length_)
    {
        const auto available = max_frame_ - header_.size();
        if (len_offset_ > available || len_bytes_ > available - len_offset_)
        {
            finishFrame(false);
            return;
        }
        const auto prefix_size = header_.size() + len_offset_ + len_bytes_;
        if (expected_total_ == 0 && buf_len_ >= prefix_size)
        {
            const auto length = declaredLength();
            if (length > max_frame_ - prefix_size)
            {
                finishFrame(false);
                return;
            }
            expected_total_ = prefix_size + length;
        }
        if (expected_total_ != 0 && buf_len_ >= expected_total_)
            finishFrame(true);
        return;
    }

    // 末字节不同就不可能成帧，避免为普通载荷逐字节调用 memcmp。
    if (!ender_.empty() && b == ender_.back() &&
        ender_.size() <= buf_len_ - std::max(header_.size(), ender_begin_) &&
        (ender_.size() == 1 || matchesEnder()))
    {
        finishFrame(true);
    }
}

void FrameParser::feed(const std::uint8_t* data, std::size_t len)
{
    if (!data) return;
    while (len != 0)
    {
        // 1. SeekHeader 快速路径：仅在有效帧缓冲且尚未匹配任何前缀时用 memchr 跳到首字节。
        if (state_ == State::SeekHeader && !header_.empty() && matched_ == 0 &&
            max_frame_ > 0 && header_.size() <= max_frame_ && buf_len_ < max_frame_ && len >= 8)
        {
            const auto* next = static_cast<const std::uint8_t*>(
                std::memchr(data, header_.front(), len));
            if (!next) return;
            const auto skip = static_cast<std::size_t>(next - data);
            data += skip;
            len -= skip;
        }
        // 2. 长度模式快速路径（无转义且已知整帧总长）：批量 memcpy 剩余载荷。
        if (use_length_ && !use_escape_ && state_ == State::InFrame &&
            expected_total_ != 0 && buf_len_ < expected_total_ && !buf_.empty())
        {
            const auto need = expected_total_ - buf_len_;
            if (len < need)
            {
                std::memcpy(buf_.data() + buf_len_, data, len);
                buf_len_ += len;
                return;
            }
            if (need > 1)
            {
                std::memcpy(buf_.data() + buf_len_, data, need - 1);
                buf_len_ += need - 1;
                data += need - 1;
                len -= need - 1;
            }
            feed(*data++);
            --len;
            continue;
        }
        // 3. 分隔符模式快速路径（1~2 字节帧尾、无转义）：memchr 跳过非帧尾首字节。
        if (len < 8 || use_length_ || use_escape_ || ender_.empty() || ender_.size() > 2)
        {
            feed(*data++);
            --len;
            continue;
        }
        if (state_ == State::InFrame && buf_len_ < max_frame_ && !buf_.empty())
        {
            const bool split = ender_.size() == 2 &&
                buf_len_ > std::max(header_.size(), ender_begin_) &&
                buf_[buf_len_ - 1] == ender_.front();
            if (!split)
            {
                const auto limit = std::min(len, max_frame_ - buf_len_);
                const auto* next = static_cast<const std::uint8_t*>(
                    std::memchr(data, ender_.front(), limit));
                const auto count = next ? static_cast<std::size_t>(next - data) : limit;
                if (count != 0)
                {
                    std::memcpy(buf_.data() + buf_len_, data, count);
                    buf_len_ += count;
                    data += count;
                    len -= count;
                    if (!len) return;
                }
            }
        }
        feed(*data++);
        --len;
    }
}

bool FrameParser::matchesEnder() const
{
    return std::memcmp(buf_.data() + buf_len_ - ender_.size(),
                       ender_.data(), ender_.size()) == 0;
}

std::size_t FrameParser::declaredLength() const
{
    std::size_t v = 0;
    const std::size_t off = header_.size() + len_offset_;
    if (length_big_endian_)
    {
        for (std::size_t i = 0; i < len_bytes_ && off + i < buf_len_; ++i)
            v = (v << 8) | static_cast<std::size_t>(buf_[off + i]);
    }
    else
    {
        for (std::size_t i = 0; i < len_bytes_ && off + i < buf_len_; ++i)
            v |= static_cast<std::size_t>(buf_[off + i]) << (i * 8);
    }
    return v;
}

bool FrameParser::runCheck() const
{
    if (!check_cb_) return true;   // 未配置校验 → 视为通过
    const std::uint8_t* content = buf_.data() + header_.size();
    std::size_t content_len = buf_len_ - header_.size();
    if (!use_length_ && content_len >= ender_.size()) content_len -= ender_.size();
    return check_cb_(content, content_len);
}

void FrameParser::finishFrame(bool valid)
{
    if (valid && check_cb_)
    {
        try
        {
            valid = runCheck();
        }
        catch (...)
        {
            ++rejected_;
            reset();
            throw;
        }
    }
    if (!valid)
    {
        ++rejected_;
        reset();
        return;
    }
    ++accepted_;
    const auto length = buf_len_;
    reset();  // 提交后再分发；不得在退出回调时清除其间收到的下一帧。
    if (!on_frame_) return;

    // 用交换固定帧视图，常规路径不分配、不复制帧。嵌套 feed 的缓冲独立。
    std::vector<std::uint8_t> frame;
    frame.swap(buf_);
    try
    {
        on_frame_(frame.data(), length);
    }
    catch (...)
    {
        if (buf_.empty()) frame.swap(buf_);
        throw;
    }
    if (buf_.empty()) frame.swap(buf_);
}

std::size_t extractFrames(const std::uint8_t* data, std::size_t len,
                          const std::vector<std::uint8_t>& header,
                          const std::vector<std::uint8_t>& ender,
                          std::vector<std::vector<std::uint8_t>>& out)
{
    if (!data || len == 0) return 0;
    // 短批次也要能追踪完整帧头的匹配进度，供调用方留存尾部前缀。
    FrameParser p(std::max(len, header.size()));
    p.setHeader(header);
    p.setEnder(ender);
    p.onFrame([&out](const std::uint8_t* f, std::size_t n) {
        out.emplace_back(f, f + n);
    });
    p.feed(data, len);
    return p.pending();
}

} // namespace Protocol
} // namespace LSX_LIB
