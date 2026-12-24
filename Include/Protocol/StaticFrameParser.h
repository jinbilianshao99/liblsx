#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace LSX_LIB {
namespace Protocol {

/// 零堆分配、兼容 -fno-exceptions -fno-rtti 的固定容量流式帧解析器。
/// 通过模板回调 feed(data, len, onFrame) 输出完整帧，适用于 MCU / 实时任务。
template<std::size_t MaxFrameSize, std::size_t MaxHeaderSize = 16, std::size_t MaxEnderSize = 16>
class StaticFrameParser
{
    static_assert(MaxFrameSize > 0, "MaxFrameSize must be nonzero");
    static_assert(MaxHeaderSize > 0 && MaxEnderSize > 0, "MaxHeaderSize/MaxEnderSize must be nonzero");

public:
    using CheckFn = bool (*)(const std::uint8_t* content, std::size_t len);

    bool setHeader(const std::uint8_t* data, std::size_t len) noexcept
    {
        if (len > MaxHeaderSize || (!data && len > 0)) return false;
        header_len_ = len;
        if (len > 0) std::memcpy(header_.data(), data, len);
        prefix_[0] = 0;
        for (std::size_t i = 1, m = 0; i < len; ++i)
        {
            while (m && header_[i] != header_[m]) m = prefix_[m - 1];
            if (header_[i] == header_[m]) ++m;
            prefix_[i] = m;
        }
        reset();
        return true;
    }

    bool setEnder(const std::uint8_t* data, std::size_t len) noexcept
    {
        if (len > MaxEnderSize || (!data && len > 0)) return false;
        ender_len_ = len;
        if (len > 0) std::memcpy(ender_.data(), data, len);
        reset();
        return true;
    }

    void setEscapeByte(std::uint8_t esc) noexcept
    {
        escape_ = esc;
        use_escape_ = true;
        reset();
    }

    void disableEscape() noexcept
    {
        use_escape_ = false;
        reset();
    }

    bool setLengthField(std::size_t offset, std::size_t bytes = 1, bool big_endian = false) noexcept
    {
        if (bytes != 1 && bytes != 2 && bytes != 4) return false;
        use_length_ = true;
        len_offset_ = offset;
        len_bytes_ = bytes;
        length_big_endian_ = big_endian;
        reset();
        return true;
    }

    void disableLengthField() noexcept
    {
        use_length_ = false;
        length_big_endian_ = false;
        reset();
    }

    void setCheckFunction(CheckFn fn) noexcept { check_fn_ = fn; }

    void reset() noexcept
    {
        buf_len_ = 0;
        state_ = State::SeekHeader;
        matched_ = 0;
        expected_total_ = 0;
        ender_begin_ = 0;
    }

    template<typename Callback>
    void feed(std::uint8_t b, Callback&& onFrame)
    {
        if (header_len_ > MaxFrameSize)
        {
            ++rejected_;
            return;
        }
        if (buf_len_ >= MaxFrameSize)
        {
            ++rejected_;
            reset();
            if (header_len_ == 0) return;
        }
        if (state_ == State::SeekHeader && header_len_ > 0)
        {
            while (matched_ && b != header_[matched_]) matched_ = prefix_[matched_ - 1];
            if (b == header_[matched_]) ++matched_;
            buf_len_ = matched_;
            if (matched_ == header_len_)
            {
                std::memcpy(buf_.data(), header_.data(), header_len_);
                state_ = State::InFrame;
                matched_ = 0;
            }
            return;
        }
        if (state_ == State::SeekHeader) state_ = State::InFrame;

        const bool escaped = (state_ == State::Escaped);
        if (escaped)
            state_ = State::InFrame;
        else if (use_escape_ && b == escape_)
        {
            state_ = State::Escaped;
            return;
        }

        buf_[buf_len_++] = b;
        if (escaped)
        {
            ender_begin_ = buf_len_;
            if (!use_length_) return;
        }

        if (use_length_)
        {
            const auto avail = MaxFrameSize - header_len_;
            if (len_offset_ > avail || len_bytes_ > avail - len_offset_)
            {
                finishFrame(false, onFrame);
                return;
            }
            const auto prefix_size = header_len_ + len_offset_ + len_bytes_;
            if (expected_total_ == 0 && buf_len_ >= prefix_size)
            {
                const auto length = declaredLength();
                if (length > MaxFrameSize - prefix_size)
                {
                    finishFrame(false, onFrame);
                    return;
                }
                expected_total_ = prefix_size + length;
            }
            if (expected_total_ != 0 && buf_len_ >= expected_total_)
                finishFrame(true, onFrame);
            return;
        }

        const auto min_start = header_len_ > ender_begin_ ? header_len_ : ender_begin_;
        if (ender_len_ > 0 && b == ender_[ender_len_ - 1] &&
            ender_len_ <= buf_len_ - min_start &&
            (ender_len_ == 1 ||
             std::memcmp(buf_.data() + buf_len_ - ender_len_, ender_.data(), ender_len_) == 0))
        {
            finishFrame(true, onFrame);
        }
    }

    template<typename Callback>
    void feed(const std::uint8_t* data, std::size_t len, Callback&& onFrame)
    {
        if (!data) return;
        for (std::size_t i = 0; i < len; ++i)
            feed(data[i], onFrame);
    }

    std::size_t pending() const noexcept { return buf_len_; }
    std::size_t framesAccepted() const noexcept { return accepted_; }
    std::size_t framesRejected() const noexcept { return rejected_; }

private:
    enum class State : std::uint8_t { SeekHeader, InFrame, Escaped };

    std::size_t declaredLength() const noexcept
    {
        std::size_t v = 0;
        const std::size_t off = header_len_ + len_offset_;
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

    template<typename Callback>
    void finishFrame(bool valid, Callback&& onFrame)
    {
        if (valid && check_fn_)
        {
            const std::uint8_t* content = buf_.data() + header_len_;
            std::size_t content_len = buf_len_ - header_len_;
            if (!use_length_ && content_len >= ender_len_) content_len -= ender_len_;
            valid = check_fn_(content, content_len);
        }
        if (!valid)
        {
            ++rejected_;
            reset();
            return;
        }
        ++accepted_;
        const std::size_t length = buf_len_;
        onFrame(static_cast<const std::uint8_t*>(buf_.data()), length);
        reset();
    }

    std::array<std::uint8_t, MaxHeaderSize> header_{};
    std::array<std::size_t, MaxHeaderSize> prefix_{};
    std::size_t header_len_ = 0;
    std::array<std::uint8_t, MaxEnderSize> ender_{};
    std::size_t ender_len_ = 0;
    std::uint8_t escape_ = 0;
    bool use_escape_ = false;
    bool use_length_ = false;
    bool length_big_endian_ = false;
    std::size_t len_offset_ = 0;
    std::size_t len_bytes_ = 1;
    CheckFn check_fn_ = nullptr;

    std::array<std::uint8_t, MaxFrameSize> buf_{};
    std::size_t buf_len_ = 0;
    State state_ = State::SeekHeader;
    std::size_t matched_ = 0;
    std::size_t accepted_ = 0;
    std::size_t rejected_ = 0;
    std::size_t ender_begin_ = 0;
    std::size_t expected_total_ = 0;
};

} // namespace Protocol
} // namespace LSX_LIB
