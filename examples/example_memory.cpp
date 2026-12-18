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
    // 只有确保本线程独占时才借用裸指针，Resize/Clear 后不可继续使用。
    std::uint8_t byte = 0;
    example::check(buffer.Capacity() == 4 && buffer.GetData() != nullptr &&
                   buffer.WriteAt(3, packet.data(), 3) == 1 && buffer.ReadAt(3, &byte, 1) == 1 &&
                   byte == 1, "按可用窗口截断写入");
    buffer.Clear();
    example::check(buffer.IsEmpty() && buffer.GetSize() == 0, "清空缓冲区");

    mem::Pipe pipe;
    example::check(pipe.Put(packet) == 3 && pipe.Peek(2) == Bytes{1, 2} && pipe.Size() == 3 &&
                   pipe.Get(3) == packet, "查看不消费，Put/Get 为字节流别名");
    example::check(pipe.WriteBlocking(packet, 30) == 3, "写入可扩容管道");
    pipe.Clear();
    example::check(pipe.IsEmpty(), "清空管道");
    example::check(pipe.Write(packet) == packet.size() && pipe.Read(2) == Bytes{1, 2},
                   "字节流可以分段读取");
    example::check(pipe.ReadBlocking(5, 30) == Bytes{3} && pipe.ReadBlocking(5, 30).empty(),
                   "读取剩余字节和空管道超时");
}

static void demo_queues()
{
    mem::FIFO<int> fifo;
    fifo.Put(7);
    fifo.Push(8);
    example::check(fifo.Peek() == 7 && fifo.PeekCopy() == 7 && fifo.Size() == 2, "FIFO 查看队首");
    example::check(fifo.Get() == 7 && fifo.Pop() == 8 && !fifo.Get(), "FIFO 顺序和队空");

    fifo.Clear();
    example::check(fifo.IsEmpty(), "清空 FIFO");

    mem::Queue<int> queue;
    queue.Push(9);
    example::check(queue.PeekCopy() == 9 && queue.Pop() == 9 && !queue.Pop(),
                   "Queue 查看队首后仍可取出");

    queue.Put(1);
    example::check(queue.Size() == 1 && queue.Peek() == 1 && queue.Get() == 1, "队列别名和只读访问");
    queue.Clear();
    example::check(queue.IsEmpty(), "清空 Queue");

    mem::CircularQueue<int> ring(2);
    example::check(ring.Capacity() == 2 && ring.Put(9) && ring.Get() == 9, "循环队列容量与别名");
    example::check(ring.Enqueue(10) && ring.Enqueue(11) && ring.IsFull() && !ring.Enqueue(12) &&
                   ring.Peek() == 10 && ring.Dequeue() == 10 && ring.Enqueue(12) &&
                   ring.Dequeue() == 11 && ring.Dequeue() == 12,
                   "循环队列容量、查看、回绕及顺序");
    ring.Clear();
    example::check(ring.IsEmpty() && ring.Size() == 0, "清空循环队列");
}

template <typename Queue>
static void check_block_queue(Queue& queue)
{
    const Bytes block{4, 5};
    Bytes out(2);
    example::check(queue.BlockSize() == 2 && queue.TotalSize() == 2 * queue.BlockCount() &&
                   queue.IsEmpty() && queue.PutBlocking(block.data(), 2, 20) &&
                   queue.Size() == 1 && queue.Peek(out.data(), 2) && out == block &&
                   queue.GetBlocking(out.data(), 2, 20) && out == block,
                   "固定块尺寸、阻塞存取与查看");
    while (queue.Size() < queue.BlockCount())
        example::check(queue.Put(block.data(), 2), "装满固定块队列");
    example::check(queue.IsFull() && !queue.PutBlocking(block, 0) && queue.Get(out.data(), 2),
                   "队满时立即返回");
    queue.Clear();
    example::check(!queue.GetBlocking(0) && !queue.Peek(), "清空固定块队列");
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

    check_block_queue(queue);
    check_block_queue(ring);

    mem::FixedSizePipe pipe(2, 1);
    Bytes out(2);
    example::check(pipe.BlockSize() == 2 && pipe.BlockCount() == 1 && pipe.TotalSize() == 2 &&
                   pipe.Write(first) && pipe.IsFull() && pipe.Size() == 1 &&
                   pipe.Peek(out.data(), 2) && pipe.Read(out.data(), 2) && out == first &&
                   pipe.WriteBlocking(second.data(), 2, 30) && pipe.ReadBlocking(out.data(), 2, 30) &&
                   out == second && pipe.Write(first.data(), 2) && pipe.Read() == first,
                   "固定块管道尺寸和两种读写接口");
    pipe.Clear();
    example::check(pipe.IsEmpty(), "清空固定块管道");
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
    example::check(owner.Create(key.sharedKey(), capacity) && reader.Open(key.sharedKey(), capacity),
                   "创建并附加共享内存段");
    const Bytes message{'H', 'i'};
    example::check(owner.Write(4, message) == message.size() && reader.Read(4, message.size()) == message,
                   "跨对象读取共享数据");
    example::check(owner.IsOwner() && reader.IsAttached() && !reader.IsOwner() &&
                   reader.GetSize() == capacity && reader.GetAddress() != nullptr &&
                   !reader.Destroy(), "区分映射使用者与销毁责任");
    reader.Detach();
    owner.Detach();
    example::check(owner.IsOwner() && !owner.IsAttached(), "分离不丢失所有权");
    example::check(owner.Destroy(), "创建者销毁共享段");
    example::check(owner.Create(key.sharedKey(), capacity) && owner.Destroy(), "销毁后可复用所有者");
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
