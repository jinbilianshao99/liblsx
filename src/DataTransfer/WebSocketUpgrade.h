#pragma once

#include "WebSocketTransport.h"

namespace LSX_LIB::DataTransfer::WebSocket {
namespace {
constexpr std::size_t headerLimit = 8192;
constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// The standalone transport encodes just two fixed arrays: the 16-byte nonce
// and the 20-byte handshake digest. No dependency on a separately linked SDK.
template<std::size_t N>
std::string encode64(const std::array<Byte, N>& data) {
    std::string out;
    out.reserve(4 * ((N + 2) / 3));
    for (std::size_t i = 0; i < N; i += 3) {
        const unsigned a = data[i];
        const unsigned b = i + 1 < N ? data[i + 1] : 0;
        const unsigned c = i + 2 < N ? data[i + 2] : 0;
        out += alphabet[a >> 2];
        out += alphabet[((a & 3) << 4) | (b >> 4)];
        out += i + 1 < N ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
        out += i + 2 < N ? alphabet[c & 63] : '=';
    }
    return out;
}

bool validKey(std::string_view key) {
    // Exactly 16 bytes in canonical Base64: 21 full groups of six bits,
    // then two data bits, four zero bits, and two padding characters.
    return key.size() == 24 && key.substr(22) == "==" &&
           std::string_view("AQgw").find(key[21]) != key.npos &&
           key.substr(0, 21).find_first_not_of(alphabet) == key.npos;
}

std::uint32_t rotateLeft(std::uint32_t value, unsigned n) {
    return (value << n) | (value >> (32 - n));
}

// RFC 6455 handshake only, not a credential or a general-purpose hash API.
// SHA-1 input is always 24 ASCII key bytes + the 36-byte GUID (two blocks).
std::string acceptKey(std::string_view key) {
    constexpr std::string_view guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::array<Byte, 128> block{};
    std::memcpy(block.data(), key.data(), 24);
    std::memcpy(block.data() + 24, guid.data(), guid.size());
    block[60] = 0x80;
    block[126] = 0x01;
    block[127] = 0xe0; // 60 * 8 bits
    std::uint32_t h[] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0};
    for (std::size_t offset = 0; offset < block.size(); offset += 64) {
        std::uint32_t w[80]{};
        for (int i = 0; i < 64; ++i)
            w[i / 4] = (w[i / 4] << 8) | block[offset + i];
        for (int i = 16; i < 80; ++i)
            w[i] = rotateLeft(w[i-3] ^ w[i-8] ^ w[i-14] ^ w[i-16], 1);
        auto a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f, k;
            if (i < 20) { f = (b & c) | (~b & d); k = 0x5a827999; }
            else if (i < 40) { f = b ^ c ^ d; k = 0x6ed9eba1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc; }
            else { f = b ^ c ^ d; k = 0xca62c1d6; }
            const auto t = rotateLeft(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotateLeft(b, 30);
            b = a;
            a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }
    std::array<Byte, 20> digest{};
    for (std::size_t i = 0; i < digest.size(); ++i)
        digest[i] = static_cast<Byte>(h[i / 4] >> (24 - 8 * (i % 4)));
    return encode64(digest);
}

bool visibleAscii(std::string_view s) {
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return c > 32 && c < 127; });
}

bool validTarget(std::string_view s) {
    return !s.empty() && s.size() <= 4096 && s.front() == '/' &&
           s.find('#') == s.npos && visibleAscii(s);
}

bool asciiEqual(std::string_view a, std::string_view lower) {
    if (a.size() != lower.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (c != lower[i]) return false;
    }
    return true;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool hasToken(std::string_view value, std::string_view lower) {
    for (;;) {
        const auto comma = value.find(',');
        if (asciiEqual(trim(value.substr(0, comma)), lower)) return true;
        if (comma == value.npos) return false;
        value.remove_prefix(comma + 1);
    }
}

bool isFieldName(std::string_view s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               (c >= '0' && c <= '9') ||
               std::string_view("!#$%&'*+-.^_`|~").find(static_cast<char>(c)) != std::string_view::npos;
    });
}

struct Upgrade {
    std::string_view start, host, version, key, accept, origin, length;
    bool upgrade = false, connection = false, negotiated = false;

    // Default-constructed views represent absent fields; an explicitly empty
    // field still has a non-null data pointer into the caller's header.
    static bool once(std::string_view& field, std::string_view value) {
        if (field.data()) return false;
        field = value;
        return true;
    }

    bool parse(std::string_view header) {
        const auto lineEnd = header.find("\r\n");
        if (!lineEnd || lineEnd == header.npos) return false;
        start = header.substr(0, lineEnd);
        for (const unsigned char c : start)
            if (c < 32 || c == 127) return false;
        header.remove_prefix(lineEnd + 2);
        while (header != "\r\n") {
            const auto end = header.find("\r\n");
            if (end == header.npos) return false;
            const auto line = header.substr(0, end);
            header.remove_prefix(end + 2);
            const auto colon = line.find(':');
            const auto name = line.substr(0, colon);
            if (colon == line.npos || !isFieldName(name)) return false;
            const auto value = trim(line.substr(colon + 1));
            for (const unsigned char c : value)
                if ((c < 32 && c != '\t') || c == 127) return false;
            if (asciiEqual(name, "connection")) connection |= hasToken(value, "upgrade");
            else if (asciiEqual(name, "upgrade")) upgrade |= hasToken(value, "websocket");
            else if (asciiEqual(name, "host")) { if (!once(host, value)) return false; }
            else if (asciiEqual(name, "origin")) { if (!once(origin, value)) return false; }
            else if (asciiEqual(name, "sec-websocket-version")) { if (!once(version, value)) return false; }
            else if (asciiEqual(name, "sec-websocket-key")) { if (!once(key, value)) return false; }
            else if (asciiEqual(name, "sec-websocket-accept")) { if (!once(accept, value)) return false; }
            else if (asciiEqual(name, "sec-websocket-extensions") ||
                     asciiEqual(name, "sec-websocket-protocol")) negotiated = true;
            else if (asciiEqual(name, "transfer-encoding")) return false;
            else if (asciiEqual(name, "content-length") && (!once(length, value) || value != "0"))
                return false;
        }
        return upgrade && connection;
    }
};

Result<void> readHeader(Wire& wire, std::string& storage, Deadline end) {
    while (storage.size() < headerLimit) {
        char c;
        auto r = wire.readExact(&c, 1, end);
        if (r.isErr()) return r;
        storage += c;
        if (c == '\n' && storage.size() >= 4 && storage.compare(storage.size() - 4, 4, "\r\n\r\n") == 0)
            return {};
    }
    return failure(ErrorCode::Protocol, "WebSocket HTTP header limit exceeded");
}

Result<void> clientUpgrade(Wire& wire, const ClientOptions& o, Deadline end) {
    std::array<Byte, 16> nonce{};
    if (!randomBytes(nonce.data(), nonce.size())) return failure(ErrorCode::Io, "OS random source unavailable");
    const auto key = encode64(nonce);
    const auto host = o.host.find(':') == std::string::npos ? o.host : "[" + o.host + "]";
    std::string request = "GET " + o.target + " HTTP/1.1\r\nHost: " + host + ":" + std::to_string(o.port) +
        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
        key + "\r\n";
    if (!o.origin.empty()) request += "Origin: " + o.origin + "\r\n";
    request += "\r\n";
    if (request.size() > headerLimit)
        return failure(ErrorCode::InvalidArgument, "WebSocket HTTP request exceeds the header limit");
    auto r = wire.socket.writeAll(request.data(), request.size(), end);
    if (r.isErr()) return r;
    std::string response;
    r = readHeader(wire, response, end);
    if (r.isErr()) return r;
    const auto line = std::string_view(response).substr(0, response.find("\r\n"));
    if (line.size() < 12 || line.substr(0, 9) != "HTTP/1.1 " ||
        line.substr(9, 3).find_first_not_of("0123456789") != line.npos ||
        (line.size() > 12 && line[12] != ' '))
        return failure(ErrorCode::Protocol, "invalid HTTP upgrade response");
    if (line.substr(9, 3) != "101")
        return failure(ErrorCode::Rejected, "HTTP " + std::string(line.substr(9, 3)));
    Upgrade h;
    if (!h.parse(response) || h.negotiated || h.accept != acceptKey(key))
        return failure(ErrorCode::Protocol, "invalid WebSocket handshake response");
    return {};
}

Result<void> serverUpgrade(Wire& wire, const ServerOptions& o, Deadline end) {
    std::string request;
    auto r = readHeader(wire, request, end);
    if (r.isErr()) return r;
    Upgrade h;
    std::string_view status;
    if (!h.parse(request) || wire.buffered() || h.start.size() < 14 ||
        h.start.substr(0, 4) != "GET " || h.start.substr(h.start.size() - 9) != " HTTP/1.1" ||
        !validTarget(h.start.substr(4, h.start.size() - 13)) ||
        h.host.empty() || !visibleAscii(h.host) || !validKey(h.key)) {
        status = "400 Bad Request";
    } else if (h.version != "13") {
        status = "426 Upgrade Required";
    } else if (h.start.substr(4, h.start.size() - 13) != o.target) {
        status = "404 Not Found";
    } else if (!o.allowedOrigin.empty() && h.origin != o.allowedOrigin) {
        status = "403 Forbidden";
    }
    if (!status.empty()) {
        std::string reject = "HTTP/1.1 " + std::string(status) + "\r\nConnection: close\r\n";
        if (status.substr(0, 3) == "426") reject += "Sec-WebSocket-Version: 13\r\nUpgrade: websocket\r\n";
        reject += "Content-Length: 0\r\n\r\n";
        r = wire.socket.writeAll(reject.data(), reject.size(), end);
        if (r.isErr()) return r;
        return failure(ErrorCode::Rejected, "HTTP " + std::string(status.substr(0, 3)));
    }
    const auto response = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                          "Connection: Upgrade\r\nSec-WebSocket-Accept: " + acceptKey(h.key) + "\r\n\r\n";
    return wire.socket.writeAll(response.data(), response.size(), end);
}
} // namespace
} // namespace LSX_LIB::DataTransfer::WebSocket
