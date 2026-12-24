/**
 * @file test_ipc.cpp
 * @brief IPC：本地流回环、超时、关闭唤醒与路径所有权。
 */
#include "../tests/test_framework.h"
#include "IPC/IpcSocket.h"
#include "../src/IPC/ListenerWait.h"

#include <poll.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <future>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <vector>

using namespace LSX_LIB;
using namespace std::chrono_literals;

namespace {

// 独立于被测库验证操作系统能力。仅对明确的权限/平台限制跳过；
// 资源耗尽、创建失败等其它错误仍然是失败，不能把库自身的错误当环境问题。
void requireLocalSockets()
{
    static const int error = [] {
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return errno;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::snprintf(addr.sun_path, sizeof(addr.sun_path), "/tmp/lsx_probe_%ld.sock",
                      static_cast<long>(::getpid()));
        const bool bound = ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
        const int result = bound && ::listen(fd, 1) == 0 ? 0 : errno;
        ::close(fd);
        if (bound) ::unlink(addr.sun_path);
        return result;
    }();
    if (!error) return;
    const auto reason = std::string("AF_UNIX socket/bind/listen: ") + std::strerror(error);
    if (error == EPERM || error == EACCES || error == EAFNOSUPPORT ||
        error == EPROTONOSUPPORT || error == EOPNOTSUPP || error == ENOSYS || error == EROFS)
        LSX_SKIP(reason);
    throw std::runtime_error(reason);
}

std::string sock_path(const char* tag)
{
    return std::string("/tmp/lsx_test_ipc_") + tag + "_" +
           std::to_string(static_cast<long>(::getpid())) + ".sock";
}

void listenLocal(IPC::IpcServer& server)
{
    requireLocalSockets();
    LSX_EXPECT_TRUE(server.setReceiveTimeout(2000));
    LSX_EXPECT_TRUE(server.create());
    LSX_EXPECT_TRUE(server.isListening());
}

void connectLocal(IPC::IpcServer& server, IPC::IpcClient& client)
{
    LSX_EXPECT_TRUE(client.setReceiveTimeout(2000));
    LSX_EXPECT_TRUE(client.create());
    LSX_EXPECT_TRUE(server.acceptClient());
    LSX_EXPECT_TRUE(client.isConnected() && server.hasClient());
}

template <typename Socket>
std::string readExactly(Socket& socket, std::size_t size)
{
    std::string value(size, '\0');
    std::size_t offset = 0;
    while (offset < value.size())
    {
        const int n = socket.receive(reinterpret_cast<std::uint8_t*>(value.data()) + offset,
                                     value.size() - offset);
        LSX_EXPECT_TRUE(n > 0);
        offset += static_cast<std::size_t>(n);
    }
    return value;
}

void roundtrip(IPC::IpcServer& server, IPC::IpcClient& client, const std::string& message)
{
    connectLocal(server, client);
    LSX_EXPECT_TRUE(client.send(reinterpret_cast<const std::uint8_t*>(message.data()), message.size()));
    const auto request = readExactly(server, message.size());
    LSX_EXPECT_TRUE(server.send(reinterpret_cast<const std::uint8_t*>(request.data()), request.size()));
    LSX_EXPECT_EQ(readExactly(client, message.size()), message);
}

} // namespace

LSX_TEST(IpcSocket, ClientServerRoundtrip) {
    const auto path = sock_path("rt");
    IPC::IpcServer server(path);
    listenLocal(server);
    IPC::IpcClient client(path);
    roundtrip(server, client, "ipc ping");
}

LSX_TEST(IpcSocket, LargePayloadRoundtrip) {
    const auto path = sock_path("big");
    IPC::IpcServer server(path);
    listenLocal(server);
    IPC::IpcClient client(path);
    connectLocal(server, client);

    // async 的 future 即使在断言抛异常时也会等待任务退出，双方均有超时。
    auto received = std::async(std::launch::async, [&] {
        std::size_t total = 0;
        std::uint8_t buf[4096];
        for (;;) {
            const int n = server.receive(buf, sizeof(buf));
            if (n <= 0) return total;
            total += static_cast<std::size_t>(n);
        }
    });
    const std::vector<std::uint8_t> chunk(64 * 1024, 0xA5);
    for (int i = 0; i < 16; ++i)
        LSX_EXPECT_TRUE(client.send(chunk.data(), chunk.size()));
    client.close();
    LSX_EXPECT_EQ(received.get(), chunk.size() * 16u);
}

LSX_TEST(IpcSocket, ConnectToNonexistentServerFails) {
    requireLocalSockets();
    const auto path = sock_path("ghost");
    struct stat state{};
    LSX_EXPECT_TRUE(::lstat(path.c_str(), &state) == -1 && errno == ENOENT);
    IPC::IpcClient client(path);
    LSX_EXPECT_TRUE(!client.create() && !client.isConnected());
}

LSX_TEST(IpcSocket, ReceiveTimeoutReturnsZero) {
    const auto path = sock_path("timeout");
    IPC::IpcServer server(path);
    listenLocal(server);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(100));
    LSX_EXPECT_TRUE(!server.acceptClient());
    IPC::IpcClient client(path);
    connectLocal(server, client);
    std::uint8_t buf[16];
    LSX_EXPECT_EQ(server.receive(buf, sizeof(buf)), 0);
}

LSX_TEST(IpcSocket, FailedCreateAndClosePreserveExistingFile) {
    requireLocalSockets();
    char path[] = "/tmp/lsx_ipc_file_XXXXXX";
    const int fd = ::mkstemp(path);
    LSX_EXPECT_TRUE(fd >= 0);
    const auto wrote = ::write(fd, "marker", 6);
    ::close(fd);
    bool created;
    {
        IPC::IpcServer server(path);
        created = server.create();
    }
    FILE* file = std::fopen(path, "r");
    const int byte = file ? std::fgetc(file) : EOF;
    if (file) std::fclose(file);
    ::unlink(path);
    LSX_EXPECT_TRUE(wrote == 6 && !created);
    LSX_EXPECT_EQ(byte, 'm');
}

LSX_TEST(IpcSocket, SecondServerPreservesFirstListener) {
    const auto path = sock_path("active");
    IPC::IpcServer first(path);
    listenLocal(first);
    {
        IPC::IpcServer second(path);
        LSX_EXPECT_TRUE(!second.create());
    }
    IPC::IpcClient client(path);
    connectLocal(first, client);
}

LSX_TEST(IpcSocket, ServerCloseRemovesSocketFile) {
    const auto path = sock_path("rm");
    {
        IPC::IpcServer server(path);
        listenLocal(server);
    }
    struct stat statbuf{};
    LSX_EXPECT_TRUE(::lstat(path.c_str(), &statbuf) == -1 && errno == ENOENT);
}

LSX_TEST(IpcSocket, ClientDetectsServerClose) {
    const auto path = sock_path("disc");
    IPC::IpcClient client(path);
    {
        IPC::IpcServer server(path);
        listenLocal(server);
        connectLocal(server, client);
    }
    std::uint8_t buf[16];
    LSX_EXPECT_EQ(client.receiveWithStatus(buf, sizeof(buf)).status, IPC::ReceiveStatus::PeerWriteClosed);
}

LSX_TEST(IpcSocket, SequentialClientsOnSameServer) {
    const auto path = sock_path("seq");
    IPC::IpcServer server(path);
    listenLocal(server);
    for (int i = 0; i < 3; ++i) {
        IPC::IpcClient client(path);
        roundtrip(server, client, "round" + std::to_string(i));
        server.closeClient();
    }
}

LSX_TEST(IpcSocket, SendBeforeClientAcceptedFails) {
    const auto path = sock_path("noconn");
    IPC::IpcServer server(path);
    listenLocal(server);
    LSX_EXPECT_TRUE(!server.send(reinterpret_cast<const std::uint8_t*>("x"), 1));
    LSX_EXPECT_EQ(server.receive(nullptr, 0), -1);
}

// These two primitive tests are independent of AF_UNIX permissions.
LSX_TEST(IpcSocket, WakePipeSignalsWithAnotherWriterOpen) {
    int wake[2]{-1, -1};
    LSX_EXPECT_TRUE(IPC::detail::openWakePipe(wake));
    const int flags = ::fcntl(wake[1], F_GETFL);
    const int duplicate = ::dup(wake[1]);
    IPC::detail::interruptListener(wake[1]);
    IPC::detail::interruptListener(wake[1]);
    pollfd signal{wake[0], POLLIN, 0};
    const int ready = ::poll(&signal, 1, 0);
    if (duplicate >= 0) ::close(duplicate);
    ::close(wake[0]);
    LSX_EXPECT_TRUE(duplicate >= 0 && flags >= 0 && (flags & O_NONBLOCK));
    LSX_EXPECT_EQ(wake[1], -1);
    LSX_EXPECT_TRUE(ready == 1 && (signal.revents & POLLIN) && !(signal.revents & POLLHUP));
}

LSX_TEST(IpcSocket, AcceptDeadlineIncludesQueue) {
    using Clock = std::chrono::steady_clock;
    std::timed_mutex queue;
    std::unique_lock<std::timed_mutex> first(queue);
    auto waiter = std::async(std::launch::async, [&] {
        IPC::detail::AcceptDeadline limit(Clock::now(), 80);
        std::unique_lock<std::timed_mutex> next(queue, std::defer_lock);
        return !limit.acquire(next) && limit.remainingMs() == 0;
    });
    const auto status = waiter.wait_for(1s);
    first.unlock();
    LSX_EXPECT_TRUE(waiter.get());
    LSX_EXPECT_EQ(status, std::future_status::ready);
    LSX_EXPECT_EQ(IPC::detail::AcceptDeadline(Clock::now(), 0).remainingMs(), -1);
}

LSX_TEST(IpcSocket, QueuedAcceptRespectsOwnTimeout) {
    IPC::IpcServer server(sock_path("queue"));
    listenLocal(server);
    auto first = std::async(std::launch::async, [&] { return server.acceptClient(); });
    const auto pending = first.wait_for(50ms);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(100));
    const auto start = std::chrono::steady_clock::now();
    const bool accepted = server.acceptClient();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto stillWaiting = first.wait_for(0ms);
    server.close();
    LSX_EXPECT_TRUE(!first.get() && !accepted);
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_EQ(stillWaiting, std::future_status::timeout);
    LSX_EXPECT_TRUE(elapsed >= 70ms && elapsed < 1s);
}

LSX_TEST(IpcSocket, CloseInterruptsAcceptWhileChildHasListener) {
    const auto path = sock_path("fork");
    IPC::IpcServer server(path);
    listenLocal(server);
    int gate[2];
    LSX_EXPECT_EQ(::pipe(gate), 0);
    const pid_t child = ::fork();
    if (child == 0) {
        // Hold inherited descriptors only. Wait for the parent to finish closing;
        // the child must not call inherited methods or destruct the server.
        ::close(gate[1]);
        pollfd release{gate[0], POLLIN, 0};
        const int result = ::poll(&release, 1, 4000);
        ::_exit(result == 1 && (release.revents & POLLHUP) ? 0 : 1);
    }
    ::close(gate[0]);
    if (child < 0) ::close(gate[1]);
    LSX_EXPECT_TRUE(child > 0);
    auto waiting = std::async(std::launch::async, [&] { return server.acceptClient(); });
    const auto pending = waiting.wait_for(50ms);
    server.close();
    const auto stopped = waiting.wait_for(1s);
    ::close(gate[1]);
    int status = 0;
    LSX_EXPECT_EQ(::waitpid(child, &status, 0), child);
    LSX_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    LSX_EXPECT_TRUE(!waiting.get());
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_EQ(stopped, std::future_status::ready);
    listenLocal(server);
    IPC::IpcClient client(path);
    roundtrip(server, client, "after fork");
}

LSX_TEST(IpcSocket, CloseInterruptsAcceptAndAllowsReuse) {
    const auto path = sock_path("close");
    IPC::IpcServer server(path);
    listenLocal(server);
    auto waiting = std::async(std::launch::async, [&] { return server.acceptClient(); });
    const auto pending = waiting.wait_for(30ms);
    const auto begin = std::chrono::steady_clock::now();
    server.close();
    LSX_EXPECT_TRUE(!waiting.get());
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - begin < 1s);
    listenLocal(server);
    IPC::IpcClient client(path);
    roundtrip(server, client, "again");
}

LSX_TEST(IpcSocket, ConcurrentReceiveAllowsSendAndClose) {
    const auto path = sock_path("duplex");
    IPC::IpcServer server(path);
    listenLocal(server);
    IPC::IpcClient client(path);
    connectLocal(server, client);
    auto waiting = std::async(std::launch::async, [&] {
        std::uint8_t byte;
        return client.receive(&byte, 1);
    });
    const auto pending = waiting.wait_for(30ms);
    const auto begin = std::chrono::steady_clock::now();
    const std::uint8_t message = 'x';
    LSX_EXPECT_TRUE(client.send(&message, 1));
    LSX_EXPECT_EQ(readExactly(server, 1), "x");
    client.close();
    LSX_EXPECT_TRUE(waiting.get() <= 0);
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_TRUE(std::chrono::steady_clock::now() - begin < 1s);
    LSX_EXPECT_TRUE(!client.isConnected());
}

LSX_TEST(IpcSocket, TransferStatusBeforeConnect) {
    IPC::IpcClient peer(sock_path("unused"));
    std::uint8_t b = 0;
    const auto sent = peer.sendWithProgress(&b, 1);
    LSX_EXPECT_TRUE(!sent.complete() && sent.error == ENOTCONN && sent.bytes == 0);
    LSX_EXPECT_EQ(peer.receiveWithStatus(&b, 1).status, IPC::ReceiveStatus::Error);
}

LSX_TEST(IpcSocket, ActivePeerTimeoutEofAndReconnect) {
    const auto path = sock_path("status");
    IPC::IpcServer server(path);
    IPC::IpcClient client(path);
    listenLocal(server);
    connectLocal(server, client);
    LSX_EXPECT_TRUE(server.setReceiveTimeout(80));
    LSX_EXPECT_TRUE(!server.acceptClient() && server.hasClient());
    std::uint8_t b = 3;
    LSX_EXPECT_EQ(server.receiveWithStatus(&b, 1).status, IPC::ReceiveStatus::Timeout);
    const auto sent = client.sendWithProgress(&b, 1);
    LSX_EXPECT_TRUE(sent.complete() && sent.bytes == 1);
    const auto received = server.receiveWithStatus(&b, 1);
    LSX_EXPECT_TRUE(received.status == IPC::ReceiveStatus::Data && received.bytes == 1);
    client.close();
    LSX_EXPECT_EQ(server.receiveWithStatus(&b, 1).status, IPC::ReceiveStatus::PeerWriteClosed);
    LSX_EXPECT_TRUE(server.hasClient());
    server.closeClient();
    roundtrip(server, client, "reconnect");
}

LSX_TEST(IpcSocket, RelativeNameSurvivesChdir) {
    requireLocalSockets();
    // Isolate all directory changes inside this child; never change the test runner's cwd.
    const pid_t child = ::fork();
    LSX_EXPECT_TRUE(child >= 0);
    if (child == 0) {
        if (::chdir("/tmp") != 0) ::_exit(1);
        const auto path = "lsx_cwd_" + std::to_string(static_cast<long>(::getpid())) + ".sock";
        IPC::IpcServer server(path);
        if (!server.create()) ::_exit(2);
        const bool changed = ::chdir("/") == 0;
        server.close();
        struct stat state{};
        const auto full = "/tmp/" + path;
        const bool cleaned = ::lstat(full.c_str(), &state) < 0 && errno == ENOENT;
        ::_exit(changed && cleaned ? 0 : 3);
    }
    int status = 0;
    LSX_EXPECT_EQ(::waitpid(child, &status, 0), child);
    LSX_EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

LSX_TEST(IpcSocket, LocalCloseReportsCancelledNotEof) {
    const auto path = sock_path("cancel");
    IPC::IpcServer server(path);
    listenLocal(server);
    IPC::IpcClient client(path);
    connectLocal(server, client);
    auto waiting = std::async(std::launch::async, [&] {
        std::uint8_t byte = 0;
        return client.receiveWithStatus(&byte, 1);
    });
    const auto pending = waiting.wait_for(40ms);
    client.close();
    const auto result = waiting.get();
    LSX_EXPECT_EQ(pending, std::future_status::timeout);
    LSX_EXPECT_EQ(result.status, IPC::ReceiveStatus::Error);
    LSX_EXPECT_EQ(result.error, ECANCELED);
}
