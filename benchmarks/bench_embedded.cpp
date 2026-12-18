// 采用重复中位数。计时包含数据生成与校验，不与物理总线吞吐量等同。
#include "MemoryManagement/ByteRing.h"
#include "Serialize/Endian.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace LSX_LIB;
using Clock = std::chrono::steady_clock;

template<std::size_t Block>
static void measure()
{
    constexpr std::size_t rounds = 8 * 1024 * 1024 / Block;
    Memory::ByteRing<1021> ring; // 刻意使用奇数容量，覆盖回绕和两段复制
    std::array<std::uint8_t, Block> input{}, output{};
    std::array<double, 9> samples{};
    std::uint64_t checksum = 0;
    for (int trial = -1; trial < static_cast<int>(samples.size()); ++trial) {
        ring.clear();
        checksum = 0;
        const auto start = Clock::now();
        for (std::uint32_t i = 0; i < rounds; ++i) {
            const auto index = i % (Block - 4);
            input[4 + index] = static_cast<std::uint8_t>(i);
            std::uint32_t seq{};
            if (!Serialize::writeBE(input.data(), 4, i) ||
                !ring.tryWrite(input.data(), Block) || !ring.tryRead(output.data(), Block) ||
                !Serialize::readBE(output.data(), 4, seq) || seq != i ||
                output[4 + index] != static_cast<std::uint8_t>(i)) std::abort();
            checksum += seq;
        }
        const auto elapsed = std::chrono::duration<double, std::nano>(Clock::now() - start);
        if (!ring.empty() || checksum != static_cast<std::uint64_t>(rounds) * (rounds - 1) / 2) std::abort();
        if (trial >= 0) samples[trial] = elapsed.count() / rounds;
    }
    std::sort(samples.begin(), samples.end());
    std::printf("%zu,%zu,%zu,%llu,%.3f,%.3f,%.3f\n", Block, sizeof(ring), rounds,
                static_cast<unsigned long long>(checksum), samples[4], samples[0], samples[8]);
}

int main()
{
    std::puts("block,object_bytes,rounds,sequence_sum,median_ns_per_round,min_ns,max_ns");
    measure<8>();
    measure<32>();
    measure<256>();
}
