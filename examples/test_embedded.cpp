#include "../tests/test_framework.h"
#include "MemoryManagement/ByteRing.h"
#include "Serialize/Endian.h"

#include <algorithm>
#include <array>
#include <deque>
#include <limits>
#include <random>

using LSX_LIB::Memory::ByteRing;
namespace wire = LSX_LIB::Serialize;

LSX_TEST(ByteRing, SingleByteNullAndExtremeLengths) {
    ByteRing<1> ring;
    std::uint8_t value = 0x9F;
    const auto largest = (std::numeric_limits<std::size_t>::max)();
    LSX_EXPECT_TRUE(ring.empty() && !ring.full() && ring.capacity() == 1);
    LSX_EXPECT_TRUE(ring.tryWrite(nullptr, 0) && ring.tryRead(nullptr, 0));
    LSX_EXPECT_TRUE(!ring.tryWrite(nullptr, 1));
    LSX_EXPECT_TRUE(!ring.tryWrite(&value, largest) && ring.empty());
    LSX_EXPECT_EQ(ring.write(&value, largest), 1u);
    LSX_EXPECT_TRUE(ring.full() && ring.freeSpace() == 0);
    LSX_EXPECT_TRUE(!ring.tryRead(nullptr, 1) && !ring.tryRead(&value, largest));
    LSX_EXPECT_EQ(ring.read(nullptr, 1), 0u);
    LSX_EXPECT_EQ(ring.peek(&value, 1, largest), 0u);
    LSX_EXPECT_TRUE(ring.full() && ring.tryRead(&value, 1) && value == 0x9F && ring.empty());
    LSX_EXPECT_TRUE(ring.tryWrite(&value, 1));
    LSX_EXPECT_EQ(ring.discard(largest), 1u);
    LSX_EXPECT_TRUE(ring.empty());
}

LSX_TEST(ByteRing, WrapPartialWholeBlockAndPeek) {
    ByteRing<5> ring;
    const std::uint8_t input[] = {0, 1, 2, 3, 4, 5};
    LSX_EXPECT_EQ(ring.write(input, 6), 5u);
    LSX_EXPECT_EQ(ring.discard(3), 3u);
    LSX_EXPECT_TRUE(!ring.tryWrite(input, 4));
    LSX_EXPECT_TRUE(ring.tryWrite(input, 3));
    std::array<std::uint8_t, 6> output{};
    output.fill(42);
    LSX_EXPECT_TRUE(!ring.tryRead(output.data(), output.size()));
    LSX_EXPECT_TRUE(std::all_of(output.begin(), output.end(), [](auto b){ return b == 42; }));
    LSX_EXPECT_EQ(ring.peek(output.data(), 3, 1), 3u);
    LSX_EXPECT_TRUE(output[0] == 4 && output[1] == 0 && output[2] == 1 && ring.full());
    LSX_EXPECT_EQ(ring.read(output.data(), 6), 5u);
    LSX_EXPECT_EQ(output, (std::array<std::uint8_t, 6>{3, 4, 0, 1, 2, 42}));
    LSX_EXPECT_TRUE(ring.tryWrite(input, 4));
    ring.clear();
    LSX_EXPECT_TRUE(ring.empty() && ring.freeSpace() == 5);
}

LSX_TEST(ByteRing, DeterministicReferenceModel) {
    ByteRing<17> ring;
    std::deque<std::uint8_t> model;
    std::mt19937 generator(0x41B872U);
    for (int turn = 0; turn < 12000; ++turn) {
        std::uint8_t bytes[24]{};
        const std::size_t n = generator() % sizeof bytes;
        const std::size_t offset = generator() % sizeof bytes;
        const std::size_t available = model.size();
        const std::size_t space = ring.capacity() - available;
        switch (generator() % 7) {
        case 0:
        case 1: {
            for (auto& byte : bytes) byte = static_cast<std::uint8_t>(generator());
            const auto written = (std::min)(n, space);
            LSX_EXPECT_EQ(ring.write(bytes, n), written);
            model.insert(model.end(), bytes, bytes + written);
            break;
        }
        case 2: {
            const auto read = (std::min)(n, available);
            LSX_EXPECT_EQ(ring.read(bytes, n), read);
            LSX_EXPECT_TRUE(std::equal(bytes, bytes + read, model.begin()));
            model.erase(model.begin(), model.begin() + read);
            break;
        }
        case 3: {
            const auto visible = offset < available ? (std::min)(n, available - offset) : 0;
            LSX_EXPECT_EQ(ring.peek(bytes, n, offset), visible);
            if (visible) LSX_EXPECT_TRUE(std::equal(bytes, bytes + visible, model.begin() + offset));
            break;
        }
        case 4: {
            const auto discarded = (std::min)(n, available);
            LSX_EXPECT_EQ(ring.discard(n), discarded);
            model.erase(model.begin(), model.begin() + discarded);
            break;
        }
        case 5:
            LSX_EXPECT_EQ(ring.tryWrite(bytes, n), n <= space);
            if (n <= space) model.insert(model.end(), bytes, bytes + n);
            break;
        case 6:
            LSX_EXPECT_EQ(ring.tryRead(bytes, n), n <= available);
            if (n <= available) {
                LSX_EXPECT_TRUE(std::equal(bytes, bytes + n, model.begin()));
                model.erase(model.begin(), model.begin() + n);
            }
            break;
        }
        LSX_EXPECT_EQ(ring.size(), model.size());
        LSX_EXPECT_EQ(ring.freeSpace(), 17 - model.size());
        LSX_EXPECT_EQ(ring.full(), model.size() == 17);
        LSX_EXPECT_EQ(ring.empty(), model.empty());
        LSX_EXPECT_EQ(ring.peek(bytes, sizeof bytes), model.size());
        LSX_EXPECT_TRUE(std::equal(model.begin(), model.end(), bytes));
    }
}

template<class T>
static void checkWire(T word, const std::array<std::uint8_t, sizeof(T)>& big) {
    std::array<std::uint8_t, sizeof(T)+2> storage;
    storage.fill(0xCC);
    auto* data = storage.data() + 1; // 不要求对齐
    T actual = 17;
    const auto before = storage;
    for (std::size_t n = 0; n < sizeof(T); ++n) {
        LSX_EXPECT_TRUE(!wire::readLE(data, n, actual) && !wire::readBE(data, n, actual));
        LSX_EXPECT_TRUE(!wire::writeLE(data, n, word) && !wire::writeBE(data, n, word));
        LSX_EXPECT_TRUE(actual == 17 && storage == before);
    }
    LSX_EXPECT_TRUE(!wire::writeLE(nullptr, sizeof(T), word) && !wire::writeBE(nullptr, sizeof(T), word));
    LSX_EXPECT_TRUE(!wire::readBE(nullptr, sizeof(T), actual) && !wire::readLE(nullptr, sizeof(T), actual));
    LSX_EXPECT_TRUE(wire::writeBE(data, sizeof(T), word));
    LSX_EXPECT_TRUE(std::equal(big.begin(), big.end(), data));
    LSX_EXPECT_TRUE(wire::readBE(data, sizeof(T), actual) && actual == word);
    actual = 0;
    LSX_EXPECT_TRUE(wire::writeLE(data, sizeof(T)+1, word));
    LSX_EXPECT_TRUE(std::equal(big.rbegin(), big.rend(), data));
    LSX_EXPECT_TRUE(wire::readLE(data, sizeof(T)+1, actual) && actual == word);
    LSX_EXPECT_TRUE(storage.front() == 0xCC && storage.back() == 0xCC);
}

LSX_TEST(Endian, AllWidthsUnalignedKnownVectorsAndShortBuffers) {
    checkWire<std::uint8_t>(0xC1, {0xC1});
    checkWire<std::uint16_t>(0x8123, {0x81, 0x23});
    checkWire<std::uint32_t>(0x89ABCDEF, {0x89, 0xAB, 0xCD, 0xEF});
    checkWire<std::uint64_t>(0xFEDCBA9876543210ULL, {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10});
    checkWire<std::uint64_t>(0, {});
}
