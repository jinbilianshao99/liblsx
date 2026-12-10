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
    if (state_ == State::Escaped)
    {
        // 转义字节后的一个字节原样入帧，不参与帧尾/长度判断
        state_ = State::InFrame;
        if (buf_len_ < max_frame_)
        {
            buf_[buf_len_++] = b;
            ender_begin_ = buf_len_;
        }
        else { ++rejected_; reset(); }
        return;
    }

    if (use_escape_ && b == escape_)
    {
        state_ = State::Escaped;
        return;   // 转义字节本身不入帧
    }

    if (buf_len_ >= max_frame_)
    {
        // 超长保护：丢弃当前帧重新找头，避免缓冲区溢出
        ++rejected_;
        reset();
        return;
    }
    buf_[buf_len_++] = b;

    if (use_length_)
    {
        const auto available = max_frame_ - header_.size();
        if (len_offset_ > available || len_bytes_ > available - len_offset_)
        {
            emit(false);
            return;
        }
        const auto prefix_size = header_.size() + len_offset_ + len_bytes_;
        if (expected_total_ == 0 && buf_len_ >= prefix_size)
        {
            const auto length = declaredLength();
            if (length > max_frame_ - prefix_size)
            {
                emit(false);
                return;
            }
            expected_total_ = prefix_size + length;
        }
        if (expected_total_ != 0 && buf_len_ >= expected_total_)
            emit(runCheck());
        return;
    }

    if (!ender_.empty() && ender_.size() <= buf_len_ - std::max(header_.size(), ender_begin_) && matchesEnder())
    {
        emit(runCheck());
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
    std::size_t off = header_.size() + len_offset_;
    for (std::size_t i = 0; i < len_bytes_ && off + i < buf_len_; ++i)
        v |= static_cast<std::size_t>(buf_[off + i]) << (i * 8);  // 小端
    return v;
}

bool FrameParser::runCheck() const
{
    if (!check_cb_) return true;   // 未配置校验 → 视为通过
    const std::uint8_t* content = buf_.data() + header_.size();
    std::size_t content_len = buf_len_ - header_.size();
    if (use_length_)
    {
        // 校验回调期望收到"不含长度字段之外的载荷"——此处给全部内容
        return check_cb_(content, content_len);
    }
    if (content_len >= ender_.size()) content_len -= ender_.size();
    return check_cb_(content, content_len);
}

void FrameParser::emit(bool valid)
{
    if (!valid)
    {
        ++rejected_;
        reset();
        return;
    }
    ++accepted_;
    if (on_frame_) on_frame_(buf_.data(), buf_len_);
    reset();
}

std::size_t extractFrames(const std::uint8_t* data, std::size_t len,
                          const std::vector<std::uint8_t>& header,
                          const std::vector<std::uint8_t>& ender,
                          std::vector<std::vector<std::uint8_t>>& out)
{
    FrameParser p(len + 16);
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
