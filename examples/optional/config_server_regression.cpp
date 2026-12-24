// Standalone loopback-only fixture; no user data, fixed port or external endpoint.
#define CPPHTTPLIB_THREAD_POOL_COUNT 4
#include "Config/ConfigServer/ConfigServer.h"
#include <chrono>
#include <future>
#include <thread>

using namespace std::chrono_literals;
using ConfigServer = LSX_LIB::Config::ConfigServer;
#define REQUIRE(x) do { if (!(x)) throw std::runtime_error(#x); } while (false)

static int status(const httplib::Result& response) {
    REQUIRE(response);
    return response->status;
}

static void exercise(ConfigServer& server, int port) {
    // The same endpoint cannot silently distribute requests to a second database.
    ConfigServer conflict(":memory:", ".", port);
    REQUIRE(!conflict.runOn("127.0.0.1"));
    REQUIRE(conflict.listeningPort() == 0);
    REQUIRE(!server.run()); // no overlapping run on a single instance
    std::cout << "CFGS-01 bind conflict passed\n";

    httplib::Client client("127.0.0.1", port);
    const std::string body = R"({"key":"name","value":"first"})";
    const std::string edit = R"({"key":"name","value":"second"})";
    REQUIRE(!server.hasNewData());
    REQUIRE(status(client.Post("/api/data", "{}", "application/json")) == 400);
    REQUIRE(!server.hasNewData());
    REQUIRE(status(client.Post("/api/data", body, "application/json")) == 200);
    REQUIRE(server.hasNewData() && !server.hasNewData());
    REQUIRE(status(client.Delete("/api/data/1abc")) == 400);
    REQUIRE(!server.hasNewData());
    REQUIRE(status(client.Put("/api/data/1", edit, "application/json")) == 200);
    REQUIRE(server.hasNewData() && !server.hasNewData());

    auto erase = [port] {
        httplib::Client other("127.0.0.1", port);
        return status(other.Delete("/api/data/1"));
    };
    auto a = std::async(std::launch::async, erase);
    auto b = std::async(std::launch::async, erase);
    const int first = a.get(), second = b.get();
    REQUIRE((first == 200 && second == 404) || (first == 404 && second == 200));
    REQUIRE(server.hasNewData() && !server.hasNewData());
    REQUIRE(status(client.Delete("/api/data/1")) == 404);
    REQUIRE(!server.hasNewData());
    REQUIRE(status(client.Put("/api/data/1", edit, "application/json")) == 404);
    REQUIRE(!server.hasNewData());
    std::cout << "CFGS-02 mutations & notifications passed\n";
}

int main() {
    ConfigServer server(":memory:", ".", 0);
    server.initialize();
    REQUIRE(!server.runOn(""));
    auto serving = std::async(std::launch::async, [&] { return server.run(); });
    try {
        const auto deadline = std::chrono::steady_clock::now() + 5s;
        while (!server.listeningPort() && serving.wait_for(1ms) != std::future_status::ready &&
               std::chrono::steady_clock::now() < deadline) {}
        REQUIRE(server.listeningPort() > 0);
        exercise(server, server.listeningPort());
    } catch (...) {
        server.stop();
        throw;
    }
    server.stop();
    REQUIRE(serving.wait_for(5s) == std::future_status::ready && serving.get());
    REQUIRE(!server.listeningPort());
    std::cout << "CFGS-01 loopback, dynamic port & shutdown passed\n";

    // Stop called immediately after launching run() must not hang.
    {
        ConfigServer early(":memory:", ".", 0);
        early.initialize();
        auto task = std::async(std::launch::async, [&] { return early.run(); });
        early.stop();
        REQUIRE(task.wait_for(5s) == std::future_status::ready && task.get());
    }
    std::cout << "CFGS-01 immediate stop passed\n";
}
