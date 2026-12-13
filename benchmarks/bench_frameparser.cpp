// Offline microbenchmark. See README.md for paired baseline/candidate commands.
#include "Protocol/FrameParser.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace {
using Bytes = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;
using LSX_LIB::Protocol::FrameParser;

enum class Mode { CRLF, LF, Escaped, FrequentLF, Length16 };
struct Profile {
    const char* name;
    Mode mode;
    std::size_t payload;
    bool bulk;
};

constexpr Profile profiles[] = {
    {"crlf32_frame", Mode::CRLF, 28, false},
    {"crlf32_bulk", Mode::CRLF, 28, true},
    {"crlf1024_bulk", Mode::CRLF, 1020, true},
    {"lf64_bulk", Mode::LF, 61, true},
    {"escaped_bulk", Mode::Escaped, 60, true},
    {"frequent_lf_bulk", Mode::FrequentLF, 60, true},
    {"length16_bulk", Mode::Length16, 60, true}
};
constexpr int warmups = 2, samples = 9;
constexpr std::size_t targetBytes = 2u * 1024u * 1024u;

struct Fixture {
    Bytes expected;       // one complete decoded frame including header/trailer
    Bytes stream;         // consecutive encoded frames, prepared outside the timer
    std::size_t stride;   // wire size of one frame
    std::size_t frames;
    std::uint64_t sum;
};

Fixture makeFixture(const Profile& profile)
{
    const Mode mode = profile.mode;
    Bytes wire{0xAA, 0x55};
    if (mode == Mode::Length16) {
        wire.push_back(static_cast<std::uint8_t>(profile.payload));
        wire.push_back(static_cast<std::uint8_t>(profile.payload >> 8));
    }
    Bytes decoded = wire;
    for (std::size_t i = 0; i < profile.payload; ++i) {
        auto b = static_cast<std::uint8_t>(0x30 + i % 64);
        if (mode == Mode::FrequentLF && i % 2 == 0) b = 0x0A;
        if (mode == Mode::Escaped) {
            if (i % 8 == 0) {
                wire.push_back(0x7D);
                b = 0x0D;
            } else if (i % 8 == 1) {
                b = 0x0A;
            }
        }
        wire.push_back(b);
        decoded.push_back(b);
    }
    if (mode != Mode::Length16) {
        const Bytes ender = mode == Mode::LF ? Bytes{0x0A} : Bytes{0x0D, 0x0A};
        wire.insert(wire.end(), ender.begin(), ender.end());
        decoded.insert(decoded.end(), ender.begin(), ender.end());
    }
    Fixture f{};
    f.stride = wire.size();
    f.frames = targetBytes / f.stride;
    f.expected = std::move(decoded);
    f.sum = std::accumulate(f.expected.begin(), f.expected.end(), std::uint64_t{0}) * f.frames;
    f.stream.reserve(f.frames * f.stride);
    for (std::size_t i = 0; i < f.frames; ++i)
        f.stream.insert(f.stream.end(), wire.begin(), wire.end());
    return f;
}

double measure(const Profile& profile, const Fixture& f)
{
    FrameParser parser(2048);
    parser.setHeader({0xAA, 0x55});
    if (profile.mode == Mode::Length16)
        parser.setLengthField(0, 2);
    else if (profile.mode == Mode::LF)
        parser.setEnder({0x0A});
    else
        parser.setEnder({0x0D, 0x0A});
    if (profile.mode == Mode::Escaped) parser.setEscapeByte(0x7D);

    std::size_t callbacks = 0;
    std::uint64_t sum = 0;
    parser.onFrame([&](const std::uint8_t* data, std::size_t size) {
        if (size != f.expected.size() || !std::equal(data, data + size, f.expected.begin()))
            throw std::runtime_error("decoded frame mismatch");
        ++callbacks;
        sum = std::accumulate(data, data + size, sum);
    });
    const auto start = Clock::now();
    if (profile.bulk) {
        parser.feed(f.stream.data(), f.stream.size());
    } else {
        for (std::size_t pos = 0; pos < f.stream.size(); pos += f.stride)
            parser.feed(f.stream.data() + pos, f.stride);
    }
    const auto stop = Clock::now();
    if (callbacks != f.frames || parser.framesAccepted() != f.frames || parser.framesRejected() ||
        parser.pending() || sum != f.sum)
        throw std::runtime_error("frame count, checksum or parser state mismatch");
    return std::chrono::duration<double, std::nano>(stop - start).count() / f.stream.size();
}
} // namespace

int main() try
{
    std::cout << "profile,bytes,frames,sum,median_ns_per_byte,min_ns_per_byte,max_ns_per_byte\n";
    for (const auto& profile : profiles) {
        const auto fixture = makeFixture(profile);
        for (int i = 0; i < warmups; ++i) measure(profile, fixture);
        std::vector<double> times;
        for (int i = 0; i < samples; ++i) times.push_back(measure(profile, fixture));
        std::sort(times.begin(), times.end());
        std::cout << profile.name << ',' << fixture.stream.size() << ',' << fixture.frames << ','
                  << fixture.sum << ',' << std::fixed << std::setprecision(4) << times[samples / 2]
                  << ',' << times.front() << ',' << times.back() << '\n';
    }
    return 0;
}
catch (const std::exception& e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
