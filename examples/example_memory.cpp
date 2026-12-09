// 按数据模型选择容器。字节流用 Pipe，固定长度记录用块队列。
#include "example_temp_file.h"
#include "MemoryManagement/lsx_memory.h"

#include <cstdint>
#include <vector>

namespace mem = LSX_LIB::Memory;
using Bytes = std::vector<std::uint8_t>;

static void demo_stream()
{
    mem::Buffer buffer(8);
    buffer.Fill(0xAA);
    example::check(buffer.ReadAt(0, 2) == Bytes{0xAA, 0xAA}, "填充缓冲区");
    const Bytes packet{1, 2, 3};
    example::check(buffer.WriteAt(2, packet) == packet.size() && buffer.ReadAt(2, 3) == packet,
                   "按偏移存取字节");
    example::check(buffer.Resize(4) && buffer.GetSize() == 4, "缩小缓冲区");
    buffer.Clear();
    example::check(buffer.GetSize() == 0, "清空缓冲区");

    mem::Pipe pipe;
    example::check(pipe.Write(packet) == packet.size() && pipe.Read(2) == Bytes{1, 2},
                   "字节流可以分段读取");
    example::check(pipe.ReadBlocking(5, 30) == Bytes{3} && pipe.ReadBlocking(5, 30).empty(),
                   "读取剩余字节和空管道超时");
}

static void demo_queues()
{
    mem::FIFO<int> fifo;
    fifo.Put(7);
    fifo.Put(8);
    example::check(fifo.Get() == 7 && fifo.Get() == 8 && !fifo.Get(), "FIFO 顺序和队空");

    mem::Queue<int> queue;
    queue.Push(9);
    example::check(queue.PeekCopy() == 9 && queue.Pop() == 9 && !queue.Pop(),
                   "Queue 查看队首后仍可取出");

    mem::CircularQueue<int> ring(2);
    example::check(ring.Enqueue(10) && ring.Enqueue(11) && !ring.Enqueue(12) &&
                   ring.Peek() == 10 && ring.Dequeue() == 10 && ring.Enqueue(12) &&
                   ring.Dequeue() == 11 && ring.Dequeue() == 12,
                   "循环队列容量、查看、回绕及顺序");
}

static void demo_blocks()
{
    const Bytes first{1, 2};
    const Bytes second{3, 4};
    mem::FixedSizeQueue queue(2, 1);
    example::check(queue.Put(first) && !queue.Put(second) && queue.Peek() == first &&
                   queue.Get() == first && !queue.GetBlocking(20), "固定队列满、窥视及超时");

    mem::CircularFixedSizeQueue ring(2, 2);
    example::check(ring.Put(first) && ring.Put(second) && !ring.Put(first) &&
                   ring.Get() == first && ring.PutBlocking(first, 30) &&
                   ring.Get() == second && ring.Get() == first, "固定块循环队列回绕");

    mem::FixedSizePipe pipe(2, 1);
    example::check(!pipe.Write(Bytes{1}) && pipe.WriteBlocking(first, 30) &&
                   pipe.Peek() == first && pipe.ReadBlocking(30) == first &&
                   !pipe.ReadBlocking(20), "固定块管道校验长度、读取及超时");
}

static void demo_shared_memory()
{
    // Linux 的 ftok 需要一个存在的路径。让独立的对象附加同一共享段。
    example::TemporaryFile key;
    mem::SharedMemory owner;
    mem::SharedMemory reader;
    constexpr std::size_t capacity = 256;
    example::check(owner.Create(key.path, capacity) && reader.Open(key.path, capacity),
                   "创建并附加共享内存段");
    const Bytes message{'H', 'i'};
    example::check(owner.Write(4, message) == message.size() && reader.Read(4, message.size()) == message,
                   "跨对象读取共享数据");
    reader.Detach();
    example::check(owner.Destroy(), "创建者销毁共享段");
}

int main() try
{
    demo_stream();
    demo_queues();
    demo_blocks();
    demo_shared_memory();
    std::cout << "缓冲区、字节流、消息队列、固定块和共享内存验证通过\n";
    return 0;
}
catch (const std::exception& error)
{
    return example::fail(error);
}
