#include "WebSocketUpgrade.h"

namespace LSX_LIB::DataTransfer::WebSocket {
namespace {
constexpr std::size_t hardMessageLimit = 64 * 1024 * 1024;

bool validOptions(const Options& o) {
    return o.timeout.count() > 0 && o.timeout <= std::chrono::hours(24) &&
           o.maxMessageBytes > 0 && o.maxMessageBytes <= hardMessageLimit;
}

// Unbracketed addresses at the API boundary. Numeric IPv6 scope identifiers
// are resolved by getaddrinfo, not appended to the socket address by hand.
bool numericAddress(const std::string& address) {
    if (address.empty() || address.size() > 253 || !visibleAscii(address)) return false;
    in_addr v4{};
    if (::inet_pton(AF_INET, address.c_str(), &v4) == 1) return true;
    in6_addr v6{};
    const auto scope = address.find('%');
    return (scope == address.npos || scope + 1 < address.size()) &&
           ::inet_pton(AF_INET6, address.substr(0, scope).c_str(), &v6) == 1;
}

bool validHost(const std::string& host) {
    if (host.empty() || host.size() > 253 || host.find_first_of("/?#@[]\\") != host.npos ||
        !visibleAscii(host)) return false;
    return host.find(':') == host.npos || numericAddress(host);
}

struct AddressList {
    addrinfo* first = nullptr;
    AddressList() = default;
    AddressList(const AddressList&) = delete;
    AddressList& operator=(const AddressList&) = delete;
    ~AddressList() { if (first) ::freeaddrinfo(first); }

    Result<void> resolve(const std::string& host, std::uint16_t port, bool numeric) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;
        hints.ai_flags = AI_NUMERICSERV | (numeric ? AI_NUMERICHOST : 0);
        const auto service = std::to_string(port);
        const auto rc = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &first);
        if (rc != 0 || !first)
            return failure(numeric ? ErrorCode::InvalidArgument : ErrorCode::Io,
                           "address resolution failed (" + std::to_string(rc) + ")");
        return {};
    }
};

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

enum Opcode : Byte { Continuation = 0, Text = 1, Binary = 2, Close = 8, Ping = 9, Pong = 10 };

bool validCloseStatus(std::uint16_t code) {
    return (code >= 1000 && code <= 1014 && code != 1004 && code != 1005 && code != 1006) ||
           (code >= 3000 && code <= 4999);
}

struct Frame {
    Byte opcode = 0;
    bool final = true;
    std::uint64_t size = 0;
    std::array<Byte, 4> mask{};
};

// Only data frames may use extended lengths or be fragmented. Keep lengths
// in 64 bits until after the per-message limit check, including on ARM32.
Result<Frame> readFrameHeader(Wire& wire, bool client, Deadline end) {
    Byte first[2];
    auto r = wire.readExact(first, sizeof(first), end);
    if (r.isErr()) return Err(std::move(r).error());

    Frame frame;
    frame.opcode = first[0] & 0x0f;
    frame.final = (first[0] & 0x80) != 0;
    frame.size = first[1] & 0x7f;
    const bool masked = (first[1] & 0x80) != 0;
    if (masked == client || (first[0] & 0x70) ||
        (frame.opcode > Binary && frame.opcode < Close) || frame.opcode > Pong ||
        (frame.opcode >= Close && (!frame.final || frame.size > 125)))
        return failure(ErrorCode::Protocol, "invalid WebSocket frame header");
    if (frame.size >= 126) {
        const unsigned count = frame.size == 126 ? 2 : 8;
        Byte bytes[8];
        r = wire.readExact(bytes, count, end);
        if (r.isErr()) return Err(std::move(r).error());
        frame.size = 0;
        for (unsigned i = 0; i < count; ++i) frame.size = (frame.size << 8) | bytes[i];
        if ((count == 2 && frame.size < 126) ||
            (count == 8 && (frame.size <= 65535 || (bytes[0] & 0x80))))
            return failure(ErrorCode::Protocol, "invalid WebSocket payload length");
    }
    if (masked) {
        r = wire.readExact(frame.mask.data(), frame.mask.size(), end);
        if (r.isErr()) return Err(std::move(r).error());
    }
    return Ok(frame);
}

Result<void> appendFrame(Wire& wire, bool client, const Frame& frame, std::string& out, Deadline end) {
    // Only grow storage as bytes arrive. A short read need not reserve the
    // entire configured maximum for a frame that has not been received yet.
    const auto size = static_cast<std::size_t>(frame.size);
    for (std::size_t pos = 0; pos < size; ) {
        const auto count = std::min<std::size_t>(size - pos, 16384);
        const auto start = out.size();
        out.resize(start + count);
        auto* dst = reinterpret_cast<Byte*>(out.data() + start);
        auto r = wire.readExact(dst, count, end);
        if (r.isErr()) return r;
        if (!client) {
            for (std::size_t i = 0; i < count; ++i)
                dst[i] ^= frame.mask[(pos + i) % 4];
        }
        pos += count;
    }
    return {};
}

Result<void> writeFrame(ByteStream& stream, bool client, Byte opcode, std::string_view data, Deadline end) {
    // The public API sends a single complete message. Large client writes
    // mask bounded slices; don't duplicate the caller's entire buffer.
    std::array<Byte, 4096> packet;
    packet[0] = 0x80 | opcode;
    packet[1] = client ? 0x80 : 0;
    std::size_t n = 2;
    const auto size = static_cast<std::uint64_t>(data.size());
    if (size < 126) {
        packet[1] |= static_cast<Byte>(size);
    } else {
        const unsigned count = size <= 65535 ? 2 : 8;
        packet[1] |= count == 2 ? 126 : 127;
        for (unsigned k = count; k > 0; --k)
            packet[n++] = static_cast<Byte>(size >> (8 * (k - 1)));
    }
    if (!client) {
        if (data.size() <= packet.size() - n) {
            if (!data.empty()) std::memcpy(packet.data() + n, data.data(), data.size());
            return stream.writeAll(packet.data(), n + data.size(), end);
        }
        auto r = stream.writeAll(packet.data(), n, end);
        if (r.isErr()) return r;
        return stream.writeAll(data.data(), data.size(), end);
    }
    std::array<Byte, 4> mask;
    if (!randomBytes(mask.data(), mask.size()))
        return failure(ErrorCode::Io, "OS random source unavailable");
    std::memcpy(packet.data() + n, mask.data(), mask.size());
    n += mask.size();
    std::size_t offset = 0;
    do {
        const auto count = std::min(packet.size() - n, data.size() - offset);
        for (std::size_t i = 0; i < count; ++i)
            packet[n + i] = static_cast<Byte>(data[offset + i]) ^ mask[(offset + i) % 4];
        auto r = stream.writeAll(packet.data(), n + count, end);
        if (r.isErr()) return r;
        n = 0;
        offset += count;
    } while (offset < data.size());
    return {};
}

// Discard a partially processed stream on any failed I/O, including an
// exception while assembling the message. Local precondition errors are
// checked before constructing this guard and leave the session usable.
struct AbortUnlessComplete {
    ByteStream& stream;
    bool complete = false;
    ~AbortUnlessComplete() { if (!complete) stream.close(); }
};
} // namespace

struct Session::Impl {
    Wire wire;
    Options options;
    bool client;
    bool idleTimeout = false;
    explicit Impl(Options o, bool isClient) : options(o), client(isClient) {}
    explicit Impl(std::unique_ptr<ByteStream> s, Options o, bool isClient)
        : wire(std::move(s)), options(o), client(isClient) {}

    Result<Message> readMessage(Deadline end, bool closing) {
        idleTimeout = false;
        const auto fail = [&](std::uint16_t code, Error error) -> Result<Message> {
            if (!closing) {
                const char status[] = {static_cast<char>(code >> 8), static_cast<char>(code & 255)};
                // A failed close must not obscure the original diagnostic.
                (void)writeFrame(wire.stream(), client, Close, {status, 2}, end);
            }
            return Err(std::move(error));
        };

        Message message{MessageType::Binary, {}, 0};
        bool fragmented = false;
        for (;;) {
            if (!fragmented && message.payload.empty() && !wire.buffered()) {
                auto ready = wire.stream().waitReadable(end);
                if (ready.isErr()) {
                    if (ready.error().code == ErrorCode::Timeout) idleTimeout = true;
                    return Err(std::move(ready).error());
                }
            }
            auto header = readFrameHeader(wire, client, end);
            if (header.isErr()) {
                if (header.error().code == ErrorCode::Protocol)
                    return fail(1002, std::move(header).error());
                return Err(std::move(header).error());
            }
            const auto& frame = header.value();
            if (frame.opcode >= Close) {
                std::string control;
                auto r = appendFrame(wire, client, frame, control, end);
                if (r.isErr()) return Err(std::move(r).error());
                if (frame.opcode == Ping) {
                    if (!closing) {
                        r = writeFrame(wire.stream(), client, Pong, control, end);
                        if (r.isErr()) return Err(std::move(r).error());
                    }
                    continue;
                }
                if (frame.opcode == Pong) continue;

                std::uint16_t code = 0;
                if (!control.empty()) {
                    if (control.size() == 1)
                        return fail(1002, {ErrorCode::Protocol, "incomplete close status"});
                    code = static_cast<std::uint16_t>((static_cast<Byte>(control[0]) << 8) |
                                                     static_cast<Byte>(control[1]));
                    if (!validCloseStatus(code))
                        return fail(1002, {ErrorCode::Protocol, "invalid close status"});
                    if (!validUtf8(std::string_view(control).substr(2)))
                        return fail(1007, {ErrorCode::Protocol, "invalid UTF-8 close reason"});
                }
                if (!closing) {
                    r = writeFrame(wire.stream(), client, Close, control, end);
                    if (r.isErr()) return Err(std::move(r).error());
                }
                if (code) control.erase(0, 2);
                return Ok(Message{MessageType::Closed, std::move(control), code});
            }

            if ((frame.opcode == Continuation) != fragmented)
                return fail(1002, {ErrorCode::Protocol, "unexpected WebSocket fragment"});
            if (frame.size > options.maxMessageBytes - message.payload.size())
                return fail(1009, {ErrorCode::MessageTooLarge, "incoming message exceeds limit"});
            if (!fragmented)
                message.type = frame.opcode == Text ? MessageType::Text : MessageType::Binary;
            auto r = appendFrame(wire, client, frame, message.payload, end);
            if (r.isErr()) return Err(std::move(r).error());
            fragmented = !frame.final;
            if (fragmented) continue;
            // A valid UTF-8 sequence may straddle multiple fragments.
            if (message.type == MessageType::Text && !validUtf8(message.payload))
                return fail(1007, {ErrorCode::Protocol, "invalid UTF-8 text"});
            if (!closing) return Ok(std::move(message));
            if (Clock::now() >= end) return timedOut();
            // Ignore messages already in flight while waiting for the peer's close.
            message.payload.clear();
        }
    }
};

Session::Session(std::unique_ptr<Impl> p) : impl_(std::move(p)) {}
Session::Session(Session&&) noexcept = default;
Session& Session::operator=(Session&&) noexcept = default;
Session::~Session() = default;

Result<Session> Session::connect(const ClientOptions& o) {
    if (!networkReady()) return failure(ErrorCode::Io, "socket subsystem unavailable");
    if (!validOptions(o.session) || !validHost(o.host) || !o.port || !validTarget(o.target) ||
        o.origin.size() > 4096 || !visibleAscii(o.origin) ||
        (!o.connectAddress.empty() && !numericAddress(o.connectAddress)))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket client options");

    const auto end = Clock::now() + o.session.timeout;
    AddressList addresses;
    const auto& route = o.connectAddress.empty() ? o.host : o.connectAddress;
    // The synchronous system resolver cannot be interrupted. A numeric route
    // selects AI_NUMERICHOST (no DNS) while preserving the HTTP Host header.
    auto r = addresses.resolve(route, o.port, numericAddress(route));
    if (Clock::now() >= end) return timedOut();
    if (r.isErr()) return Err(std::move(r).error());

    auto impl = std::make_unique<Impl>(o.session, true);
    auto* rawSocket = impl->wire.rawSocket();
    std::size_t totalCandidates = 0;
    for (auto* addr = addresses.first; addr; addr = addr->ai_next) ++totalCandidates;
    std::size_t remainingCandidates = totalCandidates;
    for (auto* addr = addresses.first; addr; addr = addr->ai_next, --remainingCandidates) {
        const auto now = Clock::now();
        if (now >= end) break;
        const auto budget = (end - now) / static_cast<std::int64_t>(remainingCandidates);
        const auto attemptEnd = remainingCandidates > 1 ? (now + budget) : end;
        r = rawSocket->connectTo(*addr, attemptEnd);
        if (r.isOk() || Clock::now() >= end) break;
    }
    if (r.isErr()) return Err(std::move(r).error());
    r = clientUpgrade(impl->wire, o, end);
    if (r.isErr()) return Err(std::move(r).error());
    return Ok(Session(std::move(impl)));
}

Result<Session> Session::attachClient(std::unique_ptr<ByteStream> stream, const ClientOptions& o) {
    if (!stream || !stream->isOpen())
        return failure(ErrorCode::InvalidArgument, "ByteStream is null or closed");
    if (!validOptions(o.session) || !validHost(o.host) || !o.port || !validTarget(o.target) ||
        o.origin.size() > 4096 || !visibleAscii(o.origin))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket client options");
    const auto end = Clock::now() + o.session.timeout;
    auto impl = std::make_unique<Impl>(std::move(stream), o.session, true);
    auto r = clientUpgrade(impl->wire, o, end);
    if (r.isErr()) return Err(std::move(r).error());
    return Ok(Session(std::move(impl)));
}

Result<Session> Session::attachServer(std::unique_ptr<ByteStream> stream, const ServerOptions& o) {
    if (!stream || !stream->isOpen())
        return failure(ErrorCode::InvalidArgument, "ByteStream is null or closed");
    if (!validOptions(o.session) || !validTarget(o.target) ||
        o.allowedOrigin.size() > 4096 || !visibleAscii(o.allowedOrigin))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket server options");
    const auto end = Clock::now() + o.session.timeout;
    auto impl = std::make_unique<Impl>(std::move(stream), o.session, false);
    auto r = serverUpgrade(impl->wire, o, end);
    if (r.isErr()) return Err(std::move(r).error());
    return Ok(Session(std::move(impl)));
}

bool Session::isOpen() const noexcept { return impl_ && impl_->wire.isOpen(); }

Result<void> Session::send(std::string_view bytes, bool text) {
    if (!isOpen()) return failure(ErrorCode::NotOpen, "WebSocket session is closed");
    if (bytes.size() > impl_->options.maxMessageBytes)
        return failure(ErrorCode::MessageTooLarge, "outgoing message exceeds the configured limit");
    if (text && !validUtf8(bytes))
        return failure(ErrorCode::InvalidArgument, "text must be valid UTF-8");
    auto& stream = impl_->wire.stream();
    AbortUnlessComplete guard{stream};
    auto r = writeFrame(stream, impl_->client, text ? Text : Binary, bytes,
                        Clock::now() + impl_->options.timeout);
    guard.complete = r.isOk();
    return r;
}

Result<void> Session::sendText(std::string_view text) { return send(text, true); }
Result<void> Session::sendBinary(std::string_view bytes) { return send(bytes, false); }

Result<void> Session::sendPing(std::string_view payload) {
    if (!isOpen()) return failure(ErrorCode::NotOpen, "WebSocket session is closed");
    if (payload.size() > 125)
        return failure(ErrorCode::InvalidArgument, "ping payload must be at most 125 bytes");
    auto& stream = impl_->wire.stream();
    AbortUnlessComplete guard{stream};
    auto r = writeFrame(stream, impl_->client, Ping, payload,
                        Clock::now() + impl_->options.timeout);
    guard.complete = r.isOk();
    return r;
}

Result<Message> Session::receive() {
    if (!isOpen()) return failure(ErrorCode::NotOpen, "WebSocket session is closed");
    AbortUnlessComplete guard{impl_->wire.stream()};
    auto r = impl_->readMessage(Clock::now() + impl_->options.timeout, false);
    guard.complete = (r.isOk() && r.value().type != MessageType::Closed) || impl_->idleTimeout;
    return r;
}

Result<void> Session::close() {
    return close(1000, {});
}

Result<void> Session::close(std::uint16_t code, std::string_view reason) {
    if (!isOpen()) return {};
    if (!validCloseStatus(code))
        return failure(ErrorCode::InvalidArgument, "invalid close status code");
    if (reason.size() > 123 || !validUtf8(reason))
        return failure(ErrorCode::InvalidArgument, "invalid close reason");
    std::string payload;
    payload.reserve(2 + reason.size());
    payload.push_back(static_cast<char>((code >> 8) & 0xff));
    payload.push_back(static_cast<char>(code & 0xff));
    payload.append(reason.data(), reason.size());
    auto& stream = impl_->wire.stream();
    AbortUnlessComplete guard{stream};
    const auto end = Clock::now() + impl_->options.timeout;
    auto r = writeFrame(stream, impl_->client, Close, payload, end);
    if (r.isErr()) return r;
    auto peer = impl_->readMessage(end, true);
    if (peer.isErr()) return Err(std::move(peer).error());
    return {};
}

struct Listener::Impl {
    Socket socket;
    ServerOptions options;
    std::uint16_t port = 0;
    explicit Impl(ServerOptions o) : options(std::move(o)) {}
};

Listener::Listener(std::unique_ptr<Impl> p) : impl_(std::move(p)) {}
Listener::Listener(Listener&&) noexcept = default;
Listener& Listener::operator=(Listener&&) noexcept = default;
Listener::~Listener() = default;

Result<Listener> Listener::listen(const ServerOptions& o) {
    if (!networkReady()) return failure(ErrorCode::Io, "socket subsystem unavailable");
    if (!validOptions(o.session) || !validTarget(o.target) || !numericAddress(o.address) ||
        o.allowedOrigin.size() > 4096 || !visibleAscii(o.allowedOrigin))
        return failure(ErrorCode::InvalidArgument, "invalid WebSocket server options");
    AddressList addresses;
    auto r = addresses.resolve(o.address, o.port, true);
    if (r.isErr()) return Err(std::move(r).error());
    auto impl = std::make_unique<Impl>(o);
    r = impl->socket.listenOn(*addresses.first, impl->port);
    if (r.isErr()) return Err(std::move(r).error());
    return Ok(Listener(std::move(impl)));
}

std::uint16_t Listener::port() const noexcept {
    return impl_ && impl_->socket.open() ? impl_->port : 0;
}

Result<Session> Listener::accept() {
    if (!port()) return failure(ErrorCode::NotOpen, "WebSocket listener is closed");
    const auto& options = impl_->options;
    const auto end = Clock::now() + options.session.timeout;
    auto peer = std::make_unique<Session::Impl>(options.session, false);
    auto r = impl_->socket.acceptInto(*peer->wire.rawSocket(), end);
    if (r.isErr()) return Err(std::move(r).error());
    r = serverUpgrade(peer->wire, options, end);
    if (r.isErr()) return Err(std::move(r).error());
    return Ok(Session(std::move(peer)));
}

void Listener::close() noexcept { if (impl_) impl_->socket.reset(); }

} // namespace LSX_LIB::DataTransfer::WebSocket
