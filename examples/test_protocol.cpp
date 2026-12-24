/**
 * @file test_protocol.cpp
 * @brief Protocol 模块深度测试：帧头帧尾/粘包半包/转义/校验/长度字段
 */
#include "../tests/test_framework.h"

#include <string>
#include <vector>

#define emit // 模拟 Qt 的空宏，避免公共头再次与之冲突
#include "Protocol/FrameParser.h"
#include "Protocol/StaticFrameParser.h"
#undef emit

using namespace LSX_LIB;
using namespace LSX_LIB::Protocol;

LSX_TEST(FrameParser, BasicHeaderEnderExtraction) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) {
        frames.emplace_back(f, f + n);
    });
    std::vector<std::uint8_t> stream = {0xAA, 0x55, 0x01, 0x02, 0x0D, 0x0A};
    p.feed(stream.data(), stream.size());

    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0].size(), 6u);  // 含帧头帧尾
    LSX_EXPECT_EQ(frames[0][2], std::uint8_t(1));
    LSX_EXPECT_EQ(p.framesAccepted(), 1u);
}

LSX_TEST(FrameParser, NoiseBeforeHeaderIgnored) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });

    std::vector<std::uint8_t> stream = {0x00, 0xFF, 0x12, 0xAA, 0x55, 0x42, 0x0D, 0x0A};
    p.feed(stream.data(), stream.size());
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0][0], std::uint8_t(0xAA));
    LSX_EXPECT_EQ(frames[0][2], std::uint8_t(0x42));   // 载荷在帧头之后
}

LSX_TEST(FrameParser, OverlappingPartialHeader) {
    // 帧头 AA 55，流里出现 AA AA 55 —— 部分匹配回退必须能命中
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    std::vector<std::uint8_t> s = {0xAA, 0xAA, 0x55, 0x01, 0x0D, 0x0A};
    p.feed(s.data(), s.size());
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0][2], std::uint8_t(0x01));   // 载荷 0x01
}

LSX_TEST(FrameParser, StickyPacketsMultipleFrames) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    std::vector<std::uint8_t> s = {
        0xAA, 0x55, 0x01, 0x0D, 0x0A,   // 帧1
        0xAA, 0x55, 0x02, 0x03, 0x0D, 0x0A  // 帧2
    };
    p.feed(s.data(), s.size());
    LSX_EXPECT_EQ(frames.size(), 2u);
    LSX_EXPECT_EQ(frames[0][2], std::uint8_t(0x01));
    LSX_EXPECT_EQ(frames[1][2], std::uint8_t(0x02));
    LSX_EXPECT_EQ(frames[1][3], std::uint8_t(0x03));
}

LSX_TEST(FrameParser, HalfPacketAcrossFeeds) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    std::vector<std::uint8_t> part1 = {0xAA, 0x55, 0x10};
    std::vector<std::uint8_t> part2 = {0x20, 0x0D, 0x0A};
    p.feed(part1.data(), part1.size());
    LSX_EXPECT_EQ(frames.size(), 0u);   // 半包不成帧
    p.feed(part2.data(), part2.size());
    LSX_EXPECT_EQ(frames.size(), 1u);   // 补齐后成帧
    LSX_EXPECT_EQ(frames[0].size(), 6u);
}

LSX_TEST(FrameParser, CheckCallbackRejectsBadFrame) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    // 校验：内容区（帧头后、帧尾前）最后一字节必须等于前面字节的异或
    p.setCheckCallback([](const std::uint8_t* d, std::size_t n) {
        if (n == 0) return false;
        std::uint8_t x = 0;
        for (std::size_t i = 0; i + 1 < n; ++i) x ^= d[i];
        return x == d[n - 1];
    });
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });

    std::vector<std::uint8_t> good = {0xAA, 0x55, 0x01, 0x02, 0x03, 0x0D, 0x0A};
    p.feed(good.data(), good.size());
    LSX_EXPECT_EQ(frames.size(), 1u);   // 1^2=3 校验通过

    std::vector<std::uint8_t> bad = {0xAA, 0x55, 0x01, 0x02, 0x09, 0x0D, 0x0A};
    p.feed(bad.data(), bad.size());
    LSX_EXPECT_EQ(frames.size(), 1u);   // 校验失败不出帧
    LSX_EXPECT_EQ(p.framesRejected(), 1u);
}

LSX_TEST(FrameParser, LengthFieldMode) {
    // 帧头 AA 55 + 1 字节长度（表示长度字段之后的字节数）+ 载荷（无帧尾）
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setLengthField(0, 1);
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    std::vector<std::uint8_t> s = {0xAA, 0x55, 0x03, 0x10, 0x20, 0x30};
    p.feed(s.data(), s.size());
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0].size(), 6u);
    LSX_EXPECT_EQ(frames[0][5], std::uint8_t(0x30));
}

LSX_TEST(FrameParser, LengthFieldTwoByteLittleEndian) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setLengthField(0, 2);
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    // 长度 = 0x0100 = 256 字节载荷
    std::vector<std::uint8_t> s = {0xAA, 0x55, 0x00, 0x01};
    s.insert(s.end(), 256, 0x7E);
    p.feed(s.data(), s.size());
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0].size(), 260u);
}

LSX_TEST(FrameParser, EscapeByteHandling) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    p.setEscapeByte(0x1B);
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    // 载荷中出现帧尾字节 0x0D，经转义后不应提前结束帧
    std::vector<std::uint8_t> s = {0xAA, 0x55, 0x01, 0x1B, 0x0D, 0x02, 0x0D, 0x0A};
    p.feed(s.data(), s.size());
    LSX_EXPECT_EQ(frames.size(), 1u);
    // 转义字节本身被剔除，0x0D 保留
    bool found = false;
    for (auto b : frames[0]) if (b == 0x0D) found = true;
    LSX_EXPECT_TRUE(found);
}

LSX_TEST(FrameParser, OversizedFrameRejected) {
    FrameParser p(16);   // 最大帧长 16
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    std::vector<std::uint8_t> payload(40, 0x01);
    p.feed(0xAA); p.feed(0x55);
    for (auto b : payload) p.feed(b);
    LSX_EXPECT_EQ(p.framesRejected(), 1u);
    LSX_EXPECT_EQ(p.pending(), 0u);   // 超长后重置
}

LSX_TEST(FrameParser, ResetClearsState) {
    FrameParser p;
    p.setHeader({0xAA, 0x55});
    p.setEnder({0x0D, 0x0A});
    p.feed(0xAA);
    LSX_EXPECT_TRUE(p.pending() > 0u);
    p.reset();
    LSX_EXPECT_EQ(p.pending(), 0u);
}

LSX_TEST(FrameParser, ExtractFramesBatch) {
    std::vector<std::vector<std::uint8_t>> frames;
    std::vector<std::uint8_t> s = {
        0xAA, 0x55, 0x01, 0x0D, 0x0A,
        0xAA, 0x55, 0x02, 0x0D, 0x0A,
        0xAA, 0x55, 0x03   // 尾部半包
    };
    std::size_t pending = extractFrames(s.data(), s.size(), {0xAA, 0x55}, {0x0D, 0x0A}, frames);
    LSX_EXPECT_EQ(frames.size(), 2u);
    LSX_EXPECT_EQ(pending, 3u);   // AA 55 03 留待下一批
}

LSX_TEST(FrameParser, BatchRetainsLongHeaderAtEverySplit) {
    for (const std::size_t length : {18u, 64u}) {
        std::vector<std::uint8_t> header(length, 'H');
        header.back() = ':';
        const std::vector<std::uint8_t> ender = {'\n'};
        auto frame = header;
        frame.push_back('1');
        frame.push_back('\n');

        for (std::size_t cut = 0; cut <= frame.size(); ++cut) {
            FrameParser stream(frame.size());
            stream.setHeader(header);
            stream.setEnder(ender);
            std::vector<std::vector<std::uint8_t>> streamed, batch;
            stream.onFrame([&](const std::uint8_t* f, std::size_t n) {
                streamed.emplace_back(f, f + n);
            });
            stream.feed(frame.data(), cut);
            const auto keep = extractFrames(frame.data(), cut, header, ender, batch);
            LSX_EXPECT_EQ(keep, cut == frame.size() ? 0u : cut);
            LSX_EXPECT_EQ(keep, stream.pending());
            LSX_EXPECT_EQ(batch, streamed);

            // 将第一批末尾的 keep 字节拼到第二批前，不重放已经成帧的数据。
            const auto start = cut - keep;
            stream.feed(frame.data() + cut, frame.size() - cut);
            LSX_EXPECT_EQ(extractFrames(frame.data() + start, frame.size() - start,
                                        header, ender, batch), 0u);
            LSX_EXPECT_EQ(batch, streamed);
            LSX_EXPECT_EQ(batch.size(), 1u);
            LSX_EXPECT_EQ(batch.front(), frame);
        }
    }
}

LSX_TEST(FrameParser, ContentOfStripsHeaderEnder) {
    std::uint8_t frame[] = {0xAA, 0x55, 0x01, 0x02, 0x0D, 0x0A};
    const std::uint8_t* content = nullptr;
    std::size_t n = 0;
    LSX_EXPECT_TRUE(FrameParser::contentOf(frame, 6, 2, 2, &content, &n));
    LSX_EXPECT_EQ(n, 2u);
    LSX_EXPECT_EQ(content[0], std::uint8_t(0x01));
}

LSX_TEST(FrameParser, RetainsLongestOverlappingHeaderPrefix) {
    FrameParser parser(8);
    parser.setHeader({'A', 'A', 'B'});
    parser.setEnder({'Z'});
    std::string frame;
    parser.onFrame([&](const std::uint8_t* data, std::size_t size) {
        frame.assign(reinterpret_cast<const char*>(data), size);
    });
    for (const std::uint8_t byte : std::string("AAABZ")) parser.feed(byte);
    LSX_EXPECT_EQ(frame, "AABZ");
}

LSX_TEST(FrameParser, EscapedDelimiterPrefixStaysInPayload) {
    FrameParser parser;
    parser.setHeader({0xA0});
    parser.setEnder({0xE0, 0xE1, 0xE2});
    parser.setEscapeByte(0xF0);

    std::vector<std::vector<std::uint8_t>> frames;
    parser.onFrame([&](const std::uint8_t* data, std::size_t size) {
        frames.emplace_back(data, data + size);
    });
    const std::vector<std::uint8_t> prefix = {0xA0, 0xF0, 0xE0, 0xE1, 0xE2};
    parser.feed(prefix.data(), prefix.size());
    LSX_EXPECT_TRUE(frames.empty());

    const std::vector<std::uint8_t> suffix = {0x55, 0xE0, 0xE1, 0xE2};
    parser.feed(suffix.data(), suffix.size());
    const std::vector<std::uint8_t> expected = {0xA0, 0xE0, 0xE1, 0xE2, 0x55, 0xE0, 0xE1, 0xE2};
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_TRUE(frames.front() == expected);
}

LSX_TEST(FrameParser, EscapedLastByteCompletesLengthFrameImmediately) {
    FrameParser parser(4);
    parser.setHeader({0xAA});
    parser.setEscapeByte(0x7D);
    parser.setLengthField(0, 1);
    std::vector<std::vector<std::uint8_t>> frames;
    parser.onFrame([&](const std::uint8_t* p, std::size_t n) { frames.emplace_back(p, p + n); });
    const std::uint8_t start[] = {0xAA, 2, 0x42, 0x7D};
    parser.feed(start, sizeof(start));
    LSX_EXPECT_EQ(parser.pending(), 3u);
    LSX_EXPECT_TRUE(frames.empty());
    parser.feed(0x7D);
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames.front(), std::vector<std::uint8_t>({0xAA, 2, 0x42, 0x7D}));
    LSX_EXPECT_EQ(parser.pending(), 0u);
    const std::uint8_t next[] = {0xAA, 1, 0x55};
    parser.feed(next, sizeof(next));
    LSX_EXPECT_EQ(frames.size(), 2u);
    LSX_EXPECT_EQ(frames.back(), std::vector<std::uint8_t>({0xAA, 1, 0x55}));
    LSX_EXPECT_EQ(parser.framesRejected(), 0u);
}

LSX_TEST(FrameParser, LengthFieldFourBytesWithOffsetAndEmptyPayload) {
    FrameParser parser(16);
    parser.setHeader({0xAA});
    parser.setLengthField(1, 4); // 1 字节类型，随后是 4 字节小端长度
    std::vector<std::size_t> lengths;
    parser.onFrame([&](const std::uint8_t*, std::size_t n) { lengths.push_back(n); });
    const std::uint8_t twoFrames[] = {0xAA, 5, 0, 0, 0, 0, 0xAA, 6, 2, 0, 0, 0, 9, 10};
    parser.feed(twoFrames, sizeof(twoFrames));
    LSX_EXPECT_EQ(lengths, std::vector<std::size_t>({6, 8}));
    LSX_EXPECT_EQ(parser.framesAccepted(), 2u);
    LSX_EXPECT_EQ(parser.pending(), 0u);
}

LSX_TEST(FrameParser, DisableEscapeRestoresLiteralByte) {
    FrameParser parser;
    parser.setHeader({0xAA});
    parser.setEnder({0x0A});
    parser.setEscapeByte(0x1B);
    parser.disableEscape();
    std::vector<std::uint8_t> frame;
    parser.onFrame([&](const std::uint8_t* p, std::size_t n) { frame.assign(p, p + n); });
    const std::uint8_t bytes[] = {0xAA, 0x1B, 0x0A};
    parser.feed(bytes, sizeof(bytes));
    LSX_EXPECT_EQ(frame, std::vector<std::uint8_t>(bytes, bytes + sizeof(bytes)));
    LSX_EXPECT_EQ(parser.framesAccepted(), 1u);
}

LSX_TEST(FrameParser, DelimiterSuffixAloneIsPayloadAtEverySplit) {
    // 多次遇到帧尾的最后一个字节，只有完整匹配才能结束当前帧。
    const std::vector<std::uint8_t> stream = {
        0xAA, 'X', 'Z', 'Y', 'Z', 'X', 'Y', 'Z', 0xAA, 'Z', 'X', 'Y', 'Z'
    };
    const std::vector<std::vector<std::uint8_t>> expected = {
        {0xAA, 'X', 'Z', 'Y', 'Z', 'X', 'Y', 'Z'}, {0xAA, 'Z', 'X', 'Y', 'Z'}
    };
    for (std::size_t split = 0; split <= stream.size(); ++split) {
        FrameParser parser(8);
        parser.setHeader({0xAA});
        parser.setEnder({'X', 'Y', 'Z'});
        std::vector<std::vector<std::uint8_t>> frames;
        parser.onFrame([&](const std::uint8_t* p, std::size_t n) { frames.emplace_back(p, p + n); });
        parser.feed(stream.data(), split);
        parser.feed(stream.data() + split, stream.size() - split);
        LSX_EXPECT_EQ(frames, expected);
        LSX_EXPECT_EQ(parser.pending(), 0u);
        LSX_EXPECT_EQ(parser.framesRejected(), 0u);
    }
}

LSX_TEST(FrameParser, CallbackCanResetAndSelectNextDelimiter) {
    FrameParser parser(16);
    parser.setHeader({0xAA});
    parser.setEnder({0x0D, 0x0A});
    parser.setEscapeByte(0x7D);
    std::vector<std::vector<std::uint8_t>> frames;
    parser.onFrame([&](const std::uint8_t* p, std::size_t n) {
        // 回调同步执行。先复制完整帧，再重置并递交完整的嵌套帧。
        frames.emplace_back(p, p + n);
        if (frames.size() == 1) {
            parser.reset();
            parser.setEnder({0xFF});
            const std::uint8_t nested[] = {0xAA, 0x7D, 0xFF, 0xFF};
            parser.feed(nested, sizeof(nested));
        }
    });
    const std::uint8_t input[] = {0xAA, 1, 0x0D, 0x0A, 0xAA, 2, 0xFF};
    parser.feed(input, sizeof(input));
    const std::vector<std::vector<std::uint8_t>> expected = {
        {0xAA, 1, 0x0D, 0x0A}, {0xAA, 0xFF, 0xFF}, {0xAA, 2, 0xFF}
    };
    LSX_EXPECT_EQ(frames, expected);
    LSX_EXPECT_EQ(parser.framesAccepted(), 3u);
    LSX_EXPECT_EQ(parser.framesRejected(), 0u);
    LSX_EXPECT_EQ(parser.pending(), 0u);
}

LSX_TEST(FrameParser, NestedFrameAtEverySplitKeepsOuterViewAndPending) {
    const std::uint8_t first[] = {'<', '1', '>'};
    const std::uint8_t second[] = {'<', '2', '>'};
    for (std::size_t split = 0; split <= sizeof(second); ++split) {
        FrameParser p(8);
        p.setHeader({'<'}); p.setEnder({'>'});
        std::vector<std::string> frames;
        p.onFrame([&](const std::uint8_t* data, std::size_t n) {
            frames.emplace_back(reinterpret_cast<const char*>(data), n);
            if (frames.size() == 1) {
                LSX_EXPECT_EQ(p.pending(), 0u);
                p.feed(second, split);
                LSX_EXPECT_EQ(std::string(reinterpret_cast<const char*>(data), n), "<1>");
            }
        });
        p.feed(first, sizeof(first));
        LSX_EXPECT_EQ(p.pending(), split % sizeof(second));
        p.feed(second + split, sizeof(second) - split);
        LSX_EXPECT_EQ(frames, std::vector<std::string>({"<1>", "<2>"}));
        LSX_EXPECT_EQ(p.framesAccepted(), 2u);
        LSX_EXPECT_EQ(p.framesRejected(), 0u);
        LSX_EXPECT_EQ(p.pending(), 0u);
    }
}

LSX_TEST(FrameParser, ExceptionsLeaveNextFrameIndependent) {
    FrameParser p(8);
    p.setHeader({'<'}); p.setEnder({'>'});
    auto send = [&](const std::string& frame) {
        p.feed(reinterpret_cast<const std::uint8_t*>(frame.data()), frame.size());
    };
    p.setCheckCallback([](const std::uint8_t*, std::size_t) -> bool {
        throw std::runtime_error("check");
    });
    bool threw = false;
    try { send("<1>"); } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw);
    LSX_EXPECT_EQ(p.pending(), 0u);
    LSX_EXPECT_EQ(p.framesRejected(), 1u);
    p.setCheckCallback({});
    p.onFrame([&](const std::uint8_t*, std::size_t) {
        send("<3");
        throw std::runtime_error("frame");
    });
    threw = false;
    try { send("<2>"); } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw);
    LSX_EXPECT_EQ(p.pending(), 2u);
    std::string last;
    p.onFrame([&](const std::uint8_t* data, std::size_t n) {
        last.assign(reinterpret_cast<const char*>(data), n);
    });
    send(">");
    LSX_EXPECT_EQ(last, "<3>");
    p.clearFrameCallback();
    p.reset();
    send("<4>");
    LSX_EXPECT_EQ(last, "<3>");
    p.onFrame([&](const std::uint8_t*, std::size_t) { last = "again"; });
    p.onFrame({});
    send("<5>");
    LSX_EXPECT_EQ(last, "again");
    LSX_EXPECT_EQ(p.framesAccepted(), 4u);
    LSX_EXPECT_EQ(p.framesRejected(), 1u);
}

LSX_TEST(FrameParser, Crc8CoverageIncludesChecksumOnlyFrame) {
    FrameParser p(16);
    p.setHeader({'<'});
    p.setEnder({'>'});
    p.setCheckCallback([](const std::uint8_t* d, std::size_t n) {
        return n != 0 && Checksum::Crc8::calc(d, n - 1) == d[n - 1];
    });
    const std::uint8_t stream[] = {'<', '>', '<', 0, '>', '<', 1, 2, 3, 0x48, '>'};
    p.feed(stream, sizeof(stream));
    LSX_EXPECT_EQ(p.framesRejected(), 1u);
    LSX_EXPECT_EQ(p.framesAccepted(), 2u);
}

LSX_TEST(FrameParser, ExactLimitRetainsNextHeaderAcrossChunks) {
    for (bool escape : {false, true}) {
        FrameParser parser(5);
        parser.setHeader({0xAA, 0x55});
        parser.setEnder({0xEE});
        if (escape) parser.setEscapeByte(0xAA);
        std::vector<std::uint8_t> actual;
        parser.onFrame([&](const std::uint8_t* data, std::size_t n) { actual.assign(data, data + n); });
        const std::uint8_t input[] = {0xAA, 0x55, 1, 2, 3, 0xAA, 0x55, 4, 5, 0xEE};
        parser.feed(nullptr, 7);
        parser.feed(input, 6);
        LSX_EXPECT_TRUE(actual.empty());
        parser.feed(input + 6, 4);
        LSX_EXPECT_EQ(parser.framesRejected(), 1u);
        LSX_EXPECT_EQ(parser.framesAccepted(), 1u);
        LSX_EXPECT_EQ(actual, (std::vector<std::uint8_t>{0xAA, 0x55, 4, 5, 0xEE}));
        parser.feed(input + 5, 5); // 正好达到上限的合法帧不应被误拒
        LSX_EXPECT_EQ(parser.framesAccepted(), 2u);
        LSX_EXPECT_EQ(parser.framesRejected(), 1u);
    }
}

LSX_TEST(FrameParser, BulkMatchesBytewiseAtEveryChunkBoundary) {
    using Bytes = std::vector<std::uint8_t>;
    const std::vector<Bytes> headers{{}, {0xAA}, {0xAA, 0xAA, 0x55}};
    const std::vector<Bytes> ends{{0x0A}, {0x0D, 0x0A}, {0x0A, 0x0A}, {1, 2, 3}, {}};
    for (const auto& header : headers) for (const auto& ender : ends) {
        for (std::size_t capacity : {1U, 7U, 16U, 63U}) {
            Bytes data;
            for (unsigned i = 0; i < 50; ++i) {
                data.insert(data.end(), header.begin(), header.end());
                data.insert(data.end(), i % 23, static_cast<std::uint8_t>(i % 2 ? 0x0A : 0x33));
                if (i % 3 == 0) data.push_back(0x0D);
                if (i % 4 != 0) data.insert(data.end(), ender.begin(), ender.end());
            }
            for (std::size_t stride : {1U, 7U, 8U, 9U, 31U, 512U}) {
                FrameParser stream(capacity), bulk(capacity);
                std::vector<Bytes> expected, actual;
                for (auto* p : {&stream, &bulk}) {
                    p->setHeader(header);
                    p->setEnder(ender);
                    p->setCheckCallback([](const std::uint8_t*, std::size_t n){ return n % 5 != 2; });
                }
                stream.onFrame([&](const std::uint8_t* p, std::size_t n){ expected.emplace_back(p, p+n); });
                bulk.onFrame([&](const std::uint8_t* p, std::size_t n){ actual.emplace_back(p, p+n); });
                for (std::size_t pos = 0; pos < data.size(); pos += stride) {
                    const auto n = (std::min)(stride, data.size() - pos);
                    for (std::size_t j = 0; j < n; ++j) stream.feed(data[pos + j]);
                    bulk.feed(data.data() + pos, n);
                    LSX_EXPECT_EQ(bulk.pending(), stream.pending());
                    LSX_EXPECT_EQ(bulk.framesAccepted(), stream.framesAccepted());
                    LSX_EXPECT_EQ(bulk.framesRejected(), stream.framesRejected());
                    LSX_EXPECT_EQ(actual, expected);
                    actual.clear();
                    expected.clear();
                }
            }
        }
    }
}

LSX_TEST(FrameParser, BigEndianLengthDisableAndConfigReset) {
    FrameParser p(64);
    p.setHeader({0xAA, 0x55});
    p.setLengthField(0, 2, /*big_endian=*/true);
    std::vector<std::vector<std::uint8_t>> frames;
    p.onFrame([&](const std::uint8_t* f, std::size_t n) { frames.emplace_back(f, f + n); });
    // Half frame should be cleared when config changes.
    const std::uint8_t partial[] = {0xAA, 0x55, 0x00};
    p.feed(partial, sizeof(partial));
    LSX_EXPECT_TRUE(p.pending() > 0);
    p.setLengthField(0, 2, /*big_endian=*/true);
    LSX_EXPECT_EQ(p.pending(), 0u);

    const std::uint8_t pkt[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                0xAA, 0x55, 0x00, 0x04, 0x10, 0x20, 0x30, 0x40};
    p.feed(pkt, sizeof(pkt));
    LSX_EXPECT_EQ(frames.size(), 1u);
    LSX_EXPECT_EQ(frames[0].size(), 8u);
    LSX_EXPECT_EQ(frames[0][4], 0x10);
    LSX_EXPECT_EQ(frames[0][7], 0x40);

    p.disableLengthField();
    p.setEnder({0x0A});
    frames.clear();
    const std::uint8_t delim[] = {0xAA, 0x55, 0x99, 0x0A};
    p.feed(delim, sizeof(delim));
    LSX_EXPECT_EQ(frames.size(), 1u);

    // Null pointer with nonzero len must not crash extractFrames.
    std::vector<std::vector<std::uint8_t>> out;
    LSX_EXPECT_EQ(extractFrames(nullptr, 10, {0xAA}, {0x0A}, out), 0u);
    LSX_EXPECT_TRUE(out.empty());
}

LSX_TEST(StaticFrameParser, ZeroHeapHeaderEnderAndBigEndianLength) {
    StaticFrameParser<64> sp;
    const std::uint8_t hdr[] = {0xAA, 0x55};
    const std::uint8_t end[] = {0x0D, 0x0A};
    LSX_EXPECT_TRUE(sp.setHeader(hdr, sizeof(hdr)));
    LSX_EXPECT_TRUE(sp.setEnder(end, sizeof(end)));
    int count = 0;
    std::uint8_t lastByte = 0;
    const std::uint8_t stream[] = {0x00, 0xFF, 0xAA, 0x55, 0x42, 0x0D, 0x0A};
    sp.feed(stream, sizeof(stream), [&](const std::uint8_t* f, std::size_t n) {
        ++count;
        if (n >= 5) lastByte = f[2];
    });
    LSX_EXPECT_EQ(count, 1);
    LSX_EXPECT_EQ(lastByte, 0x42);

    LSX_EXPECT_TRUE(sp.setLengthField(0, 2, true));
    count = 0;
    const std::uint8_t lstream[] = {0xAA, 0x55, 0x00, 0x03, 0x07, 0x08, 0x09};
    sp.feed(lstream, sizeof(lstream), [&](const std::uint8_t*, std::size_t n) {
        ++count;
        LSX_EXPECT_EQ(n, 7u);
    });
    LSX_EXPECT_EQ(count, 1);
}
