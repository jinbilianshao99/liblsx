#include "DataTransfer/WebSocket.h"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/version.hpp>

#include <algorithm>
#include <utility>

#if BOOST_VERSION < 107400
#error "liblsx WebSocket requires Boost 1.74 or newer"
#endif

namespace LSX_LIB::DataTransfer::WebSocket {
namespace {
namespace net = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace ws = beast::websocket;
using tcp = net::ip::tcp;
using Ec = boost::system::error_code;
using Clock = std::chrono::steady_clock;
using LSX_LIB::Result::Err;
using LSX_LIB::Result::Ok;

constexpr std::size_t headerLimit = 8192;
constexpr std::size_t hardMessageLimit = 64 * 1024 * 1024;

auto failure(ErrorCode code, std::string detail) {
    return Err(Error{code, std::move(detail)});
}

auto failure(const Ec& e, ErrorCode fallback = ErrorCode::Io) {
    auto code = fallback;
    if (e == net::error::timed_out) code = ErrorCode::Timeout;
    else if (e == ws::error::upgrade_declined) code = ErrorCode::Rejected;
    else if (e == ws::error::message_too_big) code = ErrorCode::MessageTooLarge;
    else if (e == ws::condition::protocol_violation || e == ws::condition::handshake_failed)
        code = ErrorCode::Protocol;
    else if (e.category() == http::make_error_code(http::error::bad_method).category() &&
             e != http::error::end_of_stream && e != http::error::partial_message)
        code = ErrorCode::Protocol;
    return failure(code, e.message());
}

bool validOptions(const Options& o) {
    return o.timeout.count() > 0 && o.timeout <= std::chrono::hours(24) &&
           o.maxMessageBytes > 0 && o.maxMessageBytes <= hardMessageLimit;
}

bool visibleAscii(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return c > 32 && c < 127; });
}

bool validTarget(std::string_view s) {
    return !s.empty() && s.size() <= 4096 && s.front() == '/' &&
           s.find('#') == s.npos && visibleAscii(s);
}

bool validHost(std::string_view s) {
    if (s.empty() || s.size() > 253 || s.find_first_of("/?#@[]\\") != s.npos ||
        !visibleAscii(s)) return false;
    if (s.find(':') == s.npos) return true;
    Ec ec;
    net::ip::make_address_v6(std::string(s), ec);
    return !ec;
}

bool validUtf8(std::string_view s) {
    unsigned pending = 0;
    unsigned lo = 0x80;
    unsigned hi = 0xbf;
    for (unsigned char c : s) {
        if (pending) {
            if (c < lo || c > hi) return false;
            --pending;
            lo = 0x80;
            hi = 0xbf;
        } else if (c < 0x80) {
            continue;
        } else if (c >= 0xc2 && c <= 0xdf) {
            pending = 1;
        } else if (c >= 0xe0 && c <= 0xef) {
            pending = 2;
            if (c == 0xe0) lo = 0xa0;
            if (c == 0xed) hi = 0x9f;
        } else if (c >= 0xf0 && c <= 0xf4) {
            pending = 3;
            if (c == 0xf0) lo = 0x90;
            if (c == 0xf4) hi = 0x8f;
        } else {
            return false;
        }
    }
    return pending == 0;
}

// Run exactly one operation locally. Drain both completions before returning so
// captured buffers remain alive even when the deadline cancels the operation.
template<class Start, class Cancel>
Ec run(net::io_context& io, Clock::time_point deadline, Start start, Cancel cancel) {
    if (Clock::now() >= deadline) return net::error::timed_out;
    net::steady_timer timer(io);
    timer.expires_at(deadline);
    Ec result;
    bool complete = false;
    bool expired = false;
    io.restart();
    start([&](Ec e, auto&&...) {
        result = e;
        complete = true;
        timer.cancel();
    });
    timer.async_wait([&](Ec e) {
        if (!e && !complete) {
            expired = true;
            cancel();
        }
    });
    io.run();
    return expired ? Ec(net::error::timed_out) : result;
}

void closeSocket(tcp::socket& socket) noexcept {
    Ec ignored;
    socket.close(ignored);
}
} // namespace

struct Session::Impl {
    net::io_context io;
    ws::stream<tcp::socket, false> stream{io};
    Options options;

    explicit Impl(Options o) : options(o) { stream.read_message_max(o.maxMessageBytes); }
    void abort() noexcept { closeSocket(stream.next_layer()); }

    template<class Start>
    Ec perform(Clock::time_point deadline, Start start) {
        return run(io, deadline, std::move(start), [this] { abort(); });
    }
    template<class Start>
    Ec perform(Start start) {
        return perform(Clock::now() + options.timeout, std::move(start));
    }
};

Session::Session(std::unique_ptr<Impl> p) : impl_(std::move(p)) {}
Session::Session(Session&&) noexcept = default;
Session& Session::operator=(Session&&) noexcept = default;
Session::~Session() = default;

Result<Session> Session::connect(const ClientOptions& o) {
    if (!validOptions(o.session) || !validHost(o.host) || !o.port || !validTarget(o.target) ||
        o.origin.size() > 4096 || !visibleAscii(o.origin) ||
        (!o.connectAddress.empty() && !validHost(o.connectAddress)))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket client options");

    auto impl = std::make_unique<Impl>(o.session);
    const auto deadline = Clock::now() + o.session.timeout;
    const auto service = std::to_string(o.port);
    // async_resolve starts a worker owned by the io_context. Never start one
    // per Session, including on the common numeric-address path.
    Ec ec;
    auto& socket = impl->stream.next_layer();
    const auto route = net::ip::make_address(o.connectAddress.empty() ? o.host : o.connectAddress, ec);
    if (!ec) {
        const tcp::endpoint endpoint(route, o.port);
        ec = impl->perform(deadline, [&](auto done) {
            socket.async_connect(endpoint, std::move(done));
        });
    } else {
        if (!o.connectAddress.empty())
            return failure(ErrorCode::InvalidArgument, "connectAddress must be a numeric IP");
        // getaddrinfo is synchronous: a slow system resolver can exceed the
        // deadline. A pre-resolved connectAddress avoids that platform limit.
        tcp::resolver resolver(impl->io);
        const auto addresses = resolver.resolve(o.host, service, ec);
        if (Clock::now() >= deadline) return failure(net::error::timed_out);
        if (ec) return failure(ec);
        ec = impl->perform(deadline, [&](auto done) {
            net::async_connect(socket, addresses, std::move(done));
        });
    }
    if (ec) return failure(ec);

    const auto host = (o.host.find(':') == std::string::npos ? o.host : "[" + o.host + "]") +
                      ":" + service;
    if (!o.origin.empty()) {
        impl->stream.set_option(ws::stream_base::decorator(
            [origin = o.origin](ws::request_type& request) {
                request.set(http::field::origin, origin);
            }));
    }
    ec = impl->perform(deadline, [&](auto done) {
        impl->stream.async_handshake(host, o.target, std::move(done));
    });
    if (ec) return failure(ec);
    return Ok(Session(std::move(impl)));
}

bool Session::isOpen() const noexcept {
    return impl_ && impl_->stream.next_layer().is_open() && impl_->stream.is_open();
}

Result<void> Session::send(std::string_view bytes, bool text) {
    if (!isOpen()) return failure(ErrorCode::NotOpen, "WebSocket session is closed");
    if (bytes.size() > impl_->options.maxMessageBytes)
        return failure(ErrorCode::MessageTooLarge, "outgoing message exceeds the configured limit");
    if (text && !validUtf8(bytes))
        return failure(ErrorCode::InvalidArgument, "text must be valid UTF-8");
    impl_->stream.text(text);
    auto ec = impl_->perform([&](auto done) {
        impl_->stream.async_write(net::buffer(bytes.data(), bytes.size()), std::move(done));
    });
    if (ec) {
        impl_->abort();
        return failure(ec);
    }
    return {};
}

Result<void> Session::sendText(std::string_view text) { return send(text, true); }
Result<void> Session::sendBinary(std::string_view bytes) { return send(bytes, false); }

Result<Message> Session::receive() {
    if (!isOpen()) return failure(ErrorCode::NotOpen, "WebSocket session is closed");
    beast::flat_buffer buffer;
    auto ec = impl_->perform([&](auto done) {
        impl_->stream.async_read(buffer, std::move(done));
    });
    if (ec == ws::error::closed) {
        const auto reason = impl_->stream.reason();
        impl_->abort();
        return Ok(Message{MessageType::Closed, std::string(reason.reason.data(), reason.reason.size()),
                          static_cast<std::uint16_t>(reason.code)});
    }
    if (ec) {
        impl_->abort();
        return failure(ec);
    }
    return Ok(Message{impl_->stream.got_text() ? MessageType::Text : MessageType::Binary,
                      beast::buffers_to_string(buffer.data()), 0});
}

Result<void> Session::close() {
    if (!isOpen()) {
        if (impl_) impl_->abort();
        return {};
    }
    auto ec = impl_->perform([&](auto done) {
        impl_->stream.async_close(ws::close_code::normal, std::move(done));
    });
    impl_->abort();
    if (ec && ec != ws::error::closed) return failure(ec);
    return {};
}

struct Listener::Impl {
    net::io_context io;
    tcp::acceptor acceptor{io};
    ServerOptions options;
    std::uint16_t port = 0;

    explicit Impl(ServerOptions o) : options(std::move(o)) {}
};

Listener::Listener(std::unique_ptr<Impl> p) : impl_(std::move(p)) {}
Listener::Listener(Listener&&) noexcept = default;
Listener& Listener::operator=(Listener&&) noexcept = default;
Listener::~Listener() = default;

Result<Listener> Listener::listen(const ServerOptions& o) {
    if (!validOptions(o.session) || !validTarget(o.target) ||
        o.allowedOrigin.size() > 4096 || !visibleAscii(o.allowedOrigin))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket server options");
    Ec ec;
    const auto address = net::ip::make_address(o.address, ec);
    if (ec) return failure(ec, ErrorCode::InvalidArgument);
    auto impl = std::make_unique<Impl>(o);
    const tcp::endpoint endpoint(address, o.port);
    impl->acceptor.open(endpoint.protocol(), ec);
    if (!ec) impl->acceptor.bind(endpoint, ec);
    if (!ec) impl->acceptor.listen(net::socket_base::max_listen_connections, ec);
    if (!ec) impl->port = impl->acceptor.local_endpoint(ec).port();
    if (ec) return failure(ec);
    return Ok(Listener(std::move(impl)));
}

std::uint16_t Listener::port() const noexcept {
    return impl_ && impl_->acceptor.is_open() ? impl_->port : 0;
}

Result<Session> Listener::accept() {
    if (!port()) return failure(ErrorCode::NotOpen, "WebSocket listener is closed");
    const auto& options = impl_->options;
    auto peer = std::make_unique<Session::Impl>(options.session);
    const auto deadline = Clock::now() + options.session.timeout;
    auto ec = run(impl_->io, deadline, [&](auto done) {
        impl_->acceptor.async_accept(peer->stream.next_layer(), std::move(done));
    }, [&] {
        Ec ignored;
        impl_->acceptor.cancel(ignored);
    });
    if (ec) return failure(ec);

    beast::flat_buffer buffer(headerLimit);
    http::request_parser<http::empty_body> parser;
    parser.header_limit(headerLimit);
    parser.body_limit(0);
    ec = peer->perform(deadline, [&](auto done) {
        http::async_read_header(peer->stream.next_layer(), buffer, parser, std::move(done));
    });
    if (ec) return failure(ec);

    const auto& request = parser.get();
    auto status = http::status::switching_protocols;
    if (buffer.size() || !parser.is_done() || !ws::is_upgrade(request))
        status = http::status::bad_request;
    else if (request.target() != options.target)
        status = http::status::not_found;
    else if (!options.allowedOrigin.empty() &&
             (request.count(http::field::origin) != 1 ||
              request[http::field::origin] != options.allowedOrigin))
        status = http::status::forbidden;

    if (status != http::status::switching_protocols) {
        http::response<http::empty_body> response{status, request.version()};
        response.keep_alive(false);
        response.content_length(0);
        ec = peer->perform(deadline, [&](auto done) {
            http::async_write(peer->stream.next_layer(), response, std::move(done));
        });
        if (ec) return failure(ec);
        return failure(ErrorCode::Rejected, "HTTP " + std::to_string(response.result_int()));
    }

    ec = peer->perform(deadline, [&](auto done) {
        peer->stream.async_accept(request, std::move(done));
    });
    if (ec) return failure(ec);
    return Ok(Session(std::move(peer)));
}

void Listener::close() noexcept {
    if (impl_) {
        Ec ignored;
        impl_->acceptor.close(ignored);
    }
}

} // namespace LSX_LIB::DataTransfer::WebSocket
