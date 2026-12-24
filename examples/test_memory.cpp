/**
 * @file test_memory.cpp
 * @brief Memory 模块深度测试：Buffer / Pipe / FIFO / CircularQueue / FixedSizeQueue / SharedMemory
 */
#include "../tests/test_framework.h"
#include "example_temp_file.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <future>
#include <thread>
#include <memory>
#include <limits>
#include <type_traits>
#include "Queue.h"
#include <vector>

#ifdef __linux__
#include "BRAMMapper.h"
#include "RegisterAccess.h"
#include <sys/wait.h>
#include <utility>

#endif

#include "Buffer.h"
#include "Pipe.h"
#include "FIFO.h"
#include "MemoryManagement/ByteRing.h"
#include "MemoryManagement/AtomicByteRing.h"
#include "CircularQueue.h"
#include "CircularFixedSizeQueue.h"
#include "FixedSizeQueue.h"
#include "FixedSizePipe.h"
#include "SharedMemory.h"

using namespace LSX_LIB;
using namespace std::chrono_literals;

// ---------- Buffer ----------

LSX_TEST(Buffer, ConstructAndResize) {
    Memory::Buffer buf;
    LSX_EXPECT_EQ(buf.GetSize(), 0u);
    LSX_EXPECT_TRUE(buf.Resize(128));
    LSX_EXPECT_EQ(buf.GetSize(), 128u);
    buf.Fill(0xAB);
    uint8_t* p = buf.GetData();
    LSX_EXPECT_TRUE(p != nullptr);
    LSX_EXPECT_EQ(p[0], 0xAB);
    LSX_EXPECT_EQ(p[127], 0xAB);
}

LSX_TEST(Buffer, CapacityIsWritableBytes) {
    Memory::Buffer buf(64);
    LSX_EXPECT_TRUE(buf.Resize(8));
    LSX_EXPECT_EQ(buf.Capacity(), 8u);
    LSX_EXPECT_EQ(buf.Capacity(), buf.GetSize());
    buf.Clear();
    LSX_EXPECT_EQ(buf.Capacity(), 0u);
}

LSX_TEST(Buffer, WriteReadAtOffsets) {
    Memory::Buffer buf(32);
    std::vector<uint8_t> data = {1, 2, 3, 4};
    LSX_EXPECT_EQ(buf.WriteAt(8, data), 4u);
    uint8_t out[4] = {};
    LSX_EXPECT_EQ(buf.ReadAt(8, out, 4), 4u);
    LSX_EXPECT_TRUE(std::memcmp(out, data.data(), 4) == 0);
    uint8_t miss[4] = {};
    LSX_EXPECT_EQ(buf.ReadAt(30, miss, 4), 2u);  // 越界部分截断
}

// ---------- Pipe ----------

LSX_TEST(Pipe, WriteThenReadRoundtrip) {
    Memory::Pipe pipe;
    std::vector<uint8_t> sent = {1, 2, 3, 4, 5};
    LSX_EXPECT_EQ(pipe.Write(sent), 5u);
    uint8_t recv[8] = {};
    size_t n = pipe.Read(recv, sizeof(recv));
    LSX_EXPECT_EQ(n, 5u);
    LSX_EXPECT_TRUE(std::memcmp(recv, sent.data(), 5) == 0);
    LSX_EXPECT_TRUE(pipe.IsEmpty());
}

LSX_TEST(Pipe, PeekDoesNotConsume) {
    Memory::Pipe pipe;
    pipe.Write(std::vector<uint8_t>{9, 8, 7});
    uint8_t peeked[3] = {};
    LSX_EXPECT_EQ(pipe.Peek(peeked, 3), 3u);
    LSX_EXPECT_TRUE(!pipe.IsEmpty());  // Peek 不消费
    uint8_t got[3] = {};
    LSX_EXPECT_EQ(pipe.Read(got, 3), 3u);
    LSX_EXPECT_EQ(got[0], 9);
}

LSX_TEST(Pipe, BlockingWriteReadAcrossThreads) {
    Memory::Pipe pipe;
    std::vector<uint8_t> payload(1024);
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = static_cast<uint8_t>(i & 0xFF);
    std::thread producer([&]() {
        for (int rep = 0; rep < 4; ++rep) {
            pipe.WriteBlocking(payload, 1000);
        }
    });
    size_t total = 0;
    uint8_t chunk[512];
    while (total < payload.size() * 4) {
        size_t n = pipe.ReadBlocking(chunk, sizeof(chunk), 1000);
        if (n == 0) break;
        total += n;
    }
    producer.join();
    LSX_EXPECT_EQ(total, payload.size() * 4);
}

// ---------- FIFO ----------

LSX_TEST(FIFO, PushPopOrder) {
    Memory::FIFO<int> q;
    q.Push(1); q.Push(2); q.Push(3);
    LSX_EXPECT_EQ(q.Size(), 3u);
    auto v1 = q.Pop();
    LSX_EXPECT_TRUE(v1.has_value() && *v1 == 1);
    auto v2 = q.Pop();
    LSX_EXPECT_TRUE(v2.has_value() && *v2 == 2);
    auto v3 = q.Pop();
    auto v4 = q.Pop();  // 空队列 Pop 返回 nullopt
    LSX_EXPECT_TRUE(v3.has_value() && *v3 == 3);
    LSX_EXPECT_TRUE(!v4.has_value());
    LSX_EXPECT_TRUE(q.IsEmpty());
}

LSX_TEST(FIFO, ConcurrentProducerConsumer) {
    Memory::FIFO<int> q;
    std::atomic<int> sum{0};
    std::thread producer([&]() {
        for (int i = 1; i <= 1000; ++i) q.Push(i);
    });
    std::thread consumer([&]() {
        int got = 0;
        while (got < 1000) {
            auto v = q.Pop();
            if (v.has_value()) {
                sum += *v;
                ++got;
            } else {
                std::this_thread::yield();
            }
        }
    });
    producer.join(); consumer.join();
    LSX_EXPECT_EQ(sum.load(), 500500);  // 1..1000 求和
}

// ---------- CircularQueue ----------

LSX_TEST(CircularQueue, WrapAroundPreservesOrder) {
    Memory::CircularQueue<int> q(4);
    for (int i = 0; i < 6; ++i) q.Enqueue(i);  // 触发回绕
    std::vector<int> drained;
    while (true) {
        auto v = q.Dequeue();
        if (!v.has_value()) break;
        drained.push_back(*v);
    }
    // 具体溢出语义以实现为准：至少不能乱序或崩溃
    LSX_EXPECT_TRUE(drained.size() >= 1);
    if (drained.size() >= 2) {
        bool ordered = true;
        for (size_t i = 1; i < drained.size(); ++i)
            if (drained[i] != drained[i-1] + 1) ordered = false;
        LSX_EXPECT_TRUE(ordered);
    }
}

LSX_TEST(CircularQueue, EmptyCheckAfterDrain) {
    Memory::CircularQueue<int> q(8);
    q.Enqueue(42);
    auto v = q.Dequeue();
    LSX_EXPECT_TRUE(v.has_value());
    LSX_EXPECT_EQ(*v, 42);
    LSX_EXPECT_TRUE(!q.Dequeue().has_value());  // 空队列取不出
}

LSX_TEST(CircularQueue, ReleasesCopyOnlyEventAfterRead) {
    struct Event {
        std::shared_ptr<int> token;
        ~Event() = default; // Suppress move construction.
    };
    Memory::CircularQueue<Event> q(2);
    std::weak_ptr<int> observed;
    {
        Event event{std::make_shared<int>(7)};
        observed = event.token;
        LSX_EXPECT_TRUE(q.Put(event));
    }
    {
        auto result = q.Get();
        LSX_EXPECT_TRUE(result && *result->token == 7);
        LSX_EXPECT_EQ(observed.use_count(), 1);
    }
    LSX_EXPECT_TRUE(q.IsEmpty() && observed.expired());
}

LSX_TEST(CircularQueue, ExceptionsDoNotCommitQueueChanges) {
    struct Event {
        bool& fail;
        explicit Event(bool& f) : fail(f) {}
        Event(const Event& e) : fail(e.fail) {
            if (fail) throw std::runtime_error("copy");
        }
        Event(Event&& e) : fail(e.fail) { throw std::runtime_error("unsafe move"); }
        ~Event() {}
    };
    bool fail = true;
    Event event(fail);
    Memory::CircularQueue<Event> q(1);
    bool threw = false;
    try { q.Put(event); } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw && q.IsEmpty());
    fail = false;
    LSX_EXPECT_TRUE(q.Put(event));
    fail = true;
    LSX_EXPECT_TRUE(!q.Put(event)); // No copy if already full.
    threw = false;
    try { (void)q.Get(); } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw && q.IsFull());
    fail = false;
    LSX_EXPECT_TRUE(q.Peek() && q.Get() && q.IsEmpty());
}

// ---------- FixedSizeQueue ----------

LSX_TEST(FixedSizeQueue, UmbrellaHeaderExample) {
    Memory::FixedSizeQueue q(3, 5);
    LSX_EXPECT_TRUE(q.Put(std::vector<uint8_t>{1, 2, 3}));
    LSX_EXPECT_EQ(q.Size(), 1u);
    LSX_EXPECT_TRUE(!q.Put(std::vector<uint8_t>{1, 2}));
}

LSX_TEST(FixedSizeQueue, PutGetRoundtripInBlocks) {
    Memory::FixedSizeQueue q(16 /*block_size*/, 4 /*block_count*/);
    std::vector<uint8_t> block(16, 0xAB);
    LSX_EXPECT_TRUE(q.Put(block));
    uint8_t out[16];
    LSX_EXPECT_TRUE(q.Get(out, sizeof(out)));
    LSX_EXPECT_EQ(out[0], 0xAB);
    LSX_EXPECT_EQ(out[15], 0xAB);
}

LSX_TEST(FixedSizeQueue, CapacityLimitEnforced) {
    Memory::FixedSizeQueue q(16, 2);
    std::vector<uint8_t> block(16, 1);
    LSX_EXPECT_TRUE(q.Put(block));
    LSX_EXPECT_TRUE(q.Put(block));
    LSX_EXPECT_TRUE(!q.Put(block));  // 满了应拒绝（非阻塞语义）
}

LSX_TEST(FixedSizeQueue, MultiThreadTransfer) {
    Memory::FixedSizeQueue q(64, 8);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    std::atomic<bool> done{false};
    int sent = 0;
    std::thread producer([&]() {
        std::vector<uint8_t> data(64, 7);
        for (; sent < 50 && std::chrono::steady_clock::now() < deadline; ++sent) {
            data.front() = static_cast<uint8_t>(sent);
            if (!q.PutBlocking(data, 500)) break;
        }
        done = true;
    });
    int got = 0;
    bool ordered = true;
    while (got < 50 && std::chrono::steady_clock::now() < deadline) {
        uint8_t buf[64]{};
        if (!q.GetBlocking(buf, sizeof(buf), 100)) {
            if (done && q.IsEmpty()) break;
            continue;
        }
        ordered = ordered && buf[0] == got &&
                  std::all_of(buf + 1, buf + sizeof(buf), [](auto value) { return value == 7; });
        ++got;
    }
    producer.join();
    LSX_EXPECT_EQ(sent, 50);
    LSX_EXPECT_EQ(got, 50);
    LSX_EXPECT_TRUE(ordered);
}

// ---------- SharedMemory ----------

LSX_TEST(SharedMemory, CreateWriteReadDestroy) {
    Memory::SharedMemory shm;
    // POSIX 实现用 ftok(key_path, 'R') 生成 key：key 必须是已存在的文件路径
    example::TemporaryFile keyFile;
    const auto key = keyFile.sharedKey();
    LSX_EXPECT_TRUE(shm.Create(key, 256));
    LSX_EXPECT_TRUE(shm.IsAttached());
    LSX_EXPECT_TRUE(shm.IsOwner());
    LSX_EXPECT_EQ(shm.GetSize(), 256u);
    std::vector<uint8_t> data = {0xDE, 0xAD, 0xBE, 0xEF};
    LSX_EXPECT_EQ(shm.Write(0, data), 4u);
    uint8_t back[4] = {};
    LSX_EXPECT_EQ(shm.Read(0, back, 4), 4u);
    LSX_EXPECT_TRUE(std::memcmp(back, data.data(), 4) == 0);
    shm.Detach();
    LSX_EXPECT_TRUE(!shm.IsAttached());
    LSX_EXPECT_TRUE(shm.Destroy());
}

LSX_TEST(SharedMemory, SecondProcessOrObjectOpensSameRegion) {
    Memory::SharedMemory shm1;
    example::TemporaryFile keyFile;
    const auto key = keyFile.sharedKey();
    LSX_EXPECT_TRUE(shm1.Create(key, 64));
    LSX_EXPECT_EQ(shm1.Write(0, std::vector<uint8_t>{1, 2, 3}), 3u);

    Memory::SharedMemory shm2;  // 同进程内第二个对象 Open 同一区域
#ifdef _WIN32
    LSX_EXPECT_TRUE(!shm2.Open(key, 0));
    LSX_EXPECT_TRUE(shm2.Open(key, 64));
#else
    LSX_EXPECT_TRUE(shm2.Open(key, 0));
#endif
    LSX_EXPECT_EQ(shm2.GetSize(), 64u);
    uint8_t back[3] = {};
    LSX_EXPECT_EQ(shm2.Read(0, back, 3), 3u);
    LSX_EXPECT_EQ(back[0], 1);
    LSX_EXPECT_EQ(back[2], 3);
    shm2.Detach();
    shm1.Detach();
    shm1.Destroy();
}

LSX_TEST(CircularFixedSizeQueue, NegativeTimeoutWaitsForDataAndSpace) {
    using Bytes = std::vector<std::uint8_t>;
    Memory::CircularFixedSizeQueue queue(1, 1);
    auto reader = std::async(std::launch::async, [&] { return queue.GetBlocking(-1); });
    const auto empty_state = reader.wait_for(20ms);
    const bool offered = queue.Put(Bytes{1});
    const auto first = reader.get();

    const bool filled = queue.Put(Bytes{2});
    auto writer = std::async(std::launch::async, [&] { return queue.PutBlocking(Bytes{3}, -1); });
    const auto full_state = writer.wait_for(20ms);
    const auto second = queue.Get();
    const bool written = writer.get();

    LSX_EXPECT_TRUE(offered && filled && written);
    LSX_EXPECT_EQ(empty_state, std::future_status::timeout);
    LSX_EXPECT_EQ(full_state, std::future_status::timeout);
    LSX_EXPECT_EQ(first, Bytes{1});
    LSX_EXPECT_EQ(second, Bytes{2});
    LSX_EXPECT_EQ(queue.Get(), Bytes{3});
}

LSX_TEST(SharedMemory, DetachedOwnerCannotLoseSegmentOnReuse) {
    example::TemporaryFile a, b;
    const auto first = a.sharedKey();
    const auto second = b.sharedKey();
    Memory::SharedMemory owner;
    LSX_EXPECT_TRUE(owner.Create(first, 64));
    owner.Detach();
    LSX_EXPECT_TRUE(owner.IsOwner() && !owner.IsAttached());
    LSX_EXPECT_TRUE(!owner.Open(first, 64));
    LSX_EXPECT_TRUE(!owner.Create(second, 64));
    LSX_EXPECT_TRUE(owner.Destroy());
    LSX_EXPECT_TRUE(owner.Create(first, 64)); // 相同 key 可再次创建
    LSX_EXPECT_TRUE(owner.Destroy());
}

LSX_TEST(FixedSizePipe, SizesPointersAndTimeouts) {
    Memory::FixedSizePipe pipe(2, 1);
    const std::uint8_t in[] = {11, 12};
    std::uint8_t out[2]{};
    LSX_EXPECT_TRUE(pipe.IsEmpty() && pipe.BlockSize() == 2 && pipe.TotalSize() == 2);
    LSX_EXPECT_TRUE(!pipe.Write(in, 1) && pipe.Write(in, 2));
    LSX_EXPECT_TRUE(pipe.IsFull() && !pipe.WriteBlocking(in, 2, 10));
    LSX_EXPECT_TRUE(!pipe.Read(out, 1) && pipe.Peek(out, 2));
    LSX_EXPECT_TRUE(out[0] == 11 && out[1] == 12 && pipe.Size() == 1);
    LSX_EXPECT_TRUE(pipe.ReadBlocking(out, 2, 10) && pipe.IsEmpty());
    LSX_EXPECT_TRUE(!pipe.ReadBlocking(out, 2, 10));
    LSX_EXPECT_TRUE(pipe.WriteBlocking(in, 2, 10));
    pipe.Clear();
    LSX_EXPECT_TRUE(pipe.IsEmpty());
}

#ifdef __linux__
// 只核对接口和映射前拒绝的参数。没有有效地址，不访问 /dev/mem 或执行 devmem。
static_assert(std::is_same_v<decltype(std::declval<Memory::RegisterAccess&>().readRegister()), unsigned int>);
static_assert(std::is_same_v<decltype(std::declval<Memory::RegisterAccess&>().writeRegister(0u)), void>);
LSX_TEST(BRAMMapper, RejectsInvalidRangeBeforeMapping) {
    bool negative = false, empty = false;
    try { Memory::BRAMMapper invalid(-1, 4); }
    catch (const std::invalid_argument&) { negative = true; }
    try { Memory::BRAMMapper invalid(0, 0); }
    catch (const std::invalid_argument&) { empty = true; }
    LSX_EXPECT_TRUE(negative && empty);
}

LSX_TEST(BRAMMapper, HighPhysicalAddressIsNotRejectedAsNegative) {
    if (::geteuid() == 0) LSX_SKIP("Skip /dev/mem probe when running as root");
    bool runtimeError = false;
    bool invalidArg = false;
    try {
        Memory::BRAMMapper mapper(0xF8000000u, 4);
        (void)mapper;
    } catch (const std::invalid_argument&) {
        invalidArg = true;
    } catch (const std::runtime_error&) {
        runtimeError = true;
    }
    LSX_EXPECT_TRUE(runtimeError && !invalidArg);
}
#endif

static_assert(!std::is_move_constructible_v<Memory::Buffer>);
static_assert(!std::is_move_assignable_v<Memory::Buffer>);
LSX_TEST(Buffer, VectorReadsAreSizedToAvailableData) {
    const auto maximum = std::numeric_limits<std::size_t>::max();
    Memory::Buffer buffer(8);
    buffer.Fill(42);
    LSX_EXPECT_EQ(buffer.ReadAt(7, maximum), std::vector<uint8_t>{42});
    LSX_EXPECT_TRUE(buffer.ReadAt(8, maximum).empty());
    Memory::SharedMemory detached;
    LSX_EXPECT_TRUE(detached.Read(0, maximum).empty());
    Memory::Pipe bytes;
    LSX_EXPECT_TRUE(bytes.ReadBlocking(maximum, 5).empty());
    LSX_EXPECT_TRUE(bytes.Write(std::vector<uint8_t>{7}) == 1);
    LSX_EXPECT_EQ(bytes.Peek(maximum), std::vector<uint8_t>{7});
    LSX_EXPECT_EQ(bytes.ReadBlocking(maximum, 20), std::vector<uint8_t>{7});
    LSX_EXPECT_TRUE(bytes.Read(maximum).empty());
}

namespace {
template<class Queue, class... Args>
void verifyClearOutsideLock(Args... args) {
    std::promise<void> entered, released;
    auto proceed = released.get_future();
    Queue queue{args...};
    queue.Put(std::shared_ptr<int>(new int(1), [&](int* value) {
        delete value;
        entered.set_value();
        proceed.wait_for(3s);
    }));
    auto clear = std::async(std::launch::async, [&] { queue.Clear(); });
    auto enteredState = entered.get_future().wait_for(1s);
    auto writer = std::async(std::launch::async, [&] { queue.Put(std::make_shared<int>(2)); });
    auto written = writer.wait_for(1s);
    released.set_value();
    clear.get();
    writer.get();
    LSX_EXPECT_EQ(enteredState, std::future_status::ready);
    LSX_EXPECT_EQ(written, std::future_status::ready);
    LSX_EXPECT_EQ(queue.Size(), 1u);
    LSX_EXPECT_EQ(**queue.Get(), 2);
}
} // namespace

LSX_TEST(FIFO, ClearReleasesOldElementsAfterUnlock) {
    verifyClearOutsideLock<Memory::FIFO<std::shared_ptr<int>>>();
    verifyClearOutsideLock<Memory::Queue<std::shared_ptr<int>>>();
}

LSX_TEST(CircularQueue, ClearReleasesOldElementsAfterUnlock) {
    verifyClearOutsideLock<Memory::CircularQueue<std::shared_ptr<int>>>(std::size_t{1});
}

#ifdef __linux__
LSX_TEST(SharedMemory, OnlyCreatingProcessCanRemoveSegment) {
    char path[] = "/tmp/lsx-shm-test-XXXXXX";
    int fd = ::mkstemp(path);
    LSX_EXPECT_TRUE(fd >= 0);
    ::close(fd);
    struct Key { const char* path; ~Key() { ::unlink(path); } } key{path};
    auto owner = std::make_unique<Memory::SharedMemory>();
    LSX_EXPECT_TRUE(owner->Create(path, 8));
    const pid_t child = ::fork();
    LSX_EXPECT_TRUE(child != -1);
    if (child == 0) {
        const bool inherited = !owner->IsOwner() && !owner->Destroy() && owner->IsAttached();
        owner.reset();
        ::_exit(inherited ? 0 : 1);
    }
    int status = 0;
    LSX_EXPECT_EQ(::waitpid(child, &status, 0), child);
    LSX_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    Memory::SharedMemory reader;
    LSX_EXPECT_TRUE(owner->IsOwner() && reader.Open(path, 0));
    LSX_EXPECT_EQ(reader.Read(7, std::numeric_limits<std::size_t>::max()).size(), 1u);
    reader.Detach();
    LSX_EXPECT_TRUE(owner->Destroy());
}

LSX_TEST(RegisterAccess, SimulatedToolStatusAndOutput) {
    using namespace Memory::detail;
    LSX_EXPECT_EQ(checkedRegisterValue("0x02A\n", 0), 42u);
    for (int status : {-1, 1 << 8, 9}) {
        bool failed = false;
        try { checkRegisterStatus(status); } catch (const std::runtime_error&) { failed = true; }
        LSX_EXPECT_TRUE(failed);
        failed = false;
        try { (void)checkedRegisterValue("0x2A", status); }
        catch (const std::runtime_error&) { failed = true; }
        LSX_EXPECT_TRUE(failed);
    }
    for (auto text : {"", "INVALID", "0xFFsuffix", "0x100000000"}) {
        bool failed = false;
        try { (void)checkedRegisterValue(text, 0); }
        catch (const std::runtime_error&) { failed = true; }
        LSX_EXPECT_TRUE(failed);
    }
}
#endif

LSX_TEST(Buffer, TruncationAndRejectedResizePreserveData) {
    Memory::Buffer buffer(4);
    const std::uint8_t input[] = {1, 2, 3};
    std::uint8_t output[] = {4, 4, 4};
    LSX_EXPECT_EQ(buffer.WriteAt(2, input, 3), 2u);
    LSX_EXPECT_EQ(buffer.ReadAt(2, output, 3), 2u);
    LSX_EXPECT_TRUE(output[0] == 1 && output[1] == 2 && output[2] == 4);
    const auto limit = (std::numeric_limits<std::size_t>::max)();
    LSX_EXPECT_EQ(buffer.WriteAt(limit, input, 3), 0u);
    LSX_EXPECT_EQ(buffer.ReadAt(limit, output, 3), 0u);
    LSX_EXPECT_TRUE(!buffer.Resize(limit));
    LSX_EXPECT_EQ(buffer.GetSize(), 4u);
    LSX_EXPECT_EQ(buffer.ReadAt(2, limit), (std::vector<std::uint8_t>{1, 2}));
    LSX_EXPECT_TRUE(buffer.Resize(6));
    LSX_EXPECT_EQ(buffer.ReadAt(2, 4), (std::vector<std::uint8_t>{1, 2, 0, 0}));
}

LSX_TEST(Buffer, OverlappingRangesFollowMoveSemantics) {
    Memory::Buffer buffer(5);
    const std::uint8_t bytes[] = {1, 2, 3, 4, 5};
    LSX_EXPECT_EQ(buffer.WriteAt(0, bytes, sizeof bytes), 5u);
    LSX_EXPECT_EQ(buffer.WriteAt(1, buffer.GetData(), 4), 4u);
    LSX_EXPECT_EQ(buffer.ReadAt(0, 5), (std::vector<std::uint8_t>{1, 1, 2, 3, 4}));
    LSX_EXPECT_EQ(buffer.ReadAt(1, buffer.GetData(), 4), 4u);
    LSX_EXPECT_EQ(buffer.ReadAt(0, 5), (std::vector<std::uint8_t>{1, 2, 3, 4, 4}));
}

LSX_TEST(ByteRing, ZeroCopySpansWrapAround) {
    Memory::ByteRing<8> ring;
    auto ws = ring.writeSpan();
    LSX_EXPECT_EQ(ws.size, 8u);
    const std::uint8_t first[] = {1, 2, 3, 4, 5, 6};
    std::memcpy(ws.data, first, sizeof(first));
    LSX_EXPECT_EQ(ring.commit(6), 6u);
    auto rs = ring.readSpan();
    LSX_EXPECT_EQ(rs.size, 6u);
    LSX_EXPECT_EQ(ring.consume(4), 4u);
    auto ws2 = ring.writeSpan();
    LSX_EXPECT_EQ(ws2.size, 2u);
    ws2.data[0] = 7;
    ws2.data[1] = 8;
    LSX_EXPECT_EQ(ring.commit(2), 2u);
    auto ws3 = ring.writeSpan();
    LSX_EXPECT_EQ(ws3.size, 4u);
    ws3.data[0] = 9;
    LSX_EXPECT_EQ(ring.commit(1), 1u);
    std::uint8_t out[5]{};
    LSX_EXPECT_EQ(ring.read(out, 5), 5u);
    LSX_EXPECT_EQ((std::vector<std::uint8_t>(out, out + 5)), (std::vector<std::uint8_t>{5, 6, 7, 8, 9}));
}

LSX_TEST(AtomicByteRing, SpscStressIntegrity) {
    Memory::AtomicByteRing<256> ring;
    constexpr std::size_t kTotal = 200000;
    std::thread producer([&] {
        std::uint8_t buf[37];
        std::size_t sent = 0;
        while (sent < kTotal) {
            const std::size_t chunk = std::min<std::size_t>(sizeof(buf), kTotal - sent);
            for (std::size_t i = 0; i < chunk; ++i) buf[i] = static_cast<std::uint8_t>((sent + i) & 0xFF);
            std::size_t off = 0;
            while (off < chunk) {
                const std::size_t w = ring.write(buf + off, chunk - off);
                off += w;
                if (w == 0) std::this_thread::yield();
            }
            sent += chunk;
        }
    });
    std::uint8_t rx[29];
    std::size_t got = 0;
    bool ok = true;
    while (got < kTotal) {
        const std::size_t r = ring.read(rx, std::min<std::size_t>(sizeof(rx), kTotal - got));
        for (std::size_t i = 0; i < r; ++i) {
            if (rx[i] != static_cast<std::uint8_t>((got + i) & 0xFF)) { ok = false; break; }
        }
        got += r;
        if (r == 0) std::this_thread::yield();
    }
    producer.join();
    LSX_EXPECT_TRUE(ok);
    LSX_EXPECT_TRUE(ring.empty());
}
