#include "Crypto/Aead.h"
#include "SecureZero.h"

#include <cstring>

namespace LSX_LIB {
namespace Crypto {
namespace {

inline std::uint32_t loadLE32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}

inline void storeLE32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

inline void storeLE64(std::uint8_t* p, std::uint64_t v) noexcept {
    storeLE32(p, static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
    storeLE32(p + 4, static_cast<std::uint32_t>(v >> 32));
}

inline std::uint32_t rotl32(std::uint32_t v, unsigned n) noexcept {
    return (v << n) | (v >> (32u - n));
}

inline void quarterRound(std::uint32_t& a, std::uint32_t& b,
                         std::uint32_t& c, std::uint32_t& d) noexcept {
    a += b; d ^= a; d = rotl32(d, 16);
    c += d; b ^= c; b = rotl32(b, 12);
    a += b; d ^= a; d = rotl32(d, 8);
    c += d; b ^= c; b = rotl32(b, 7);
}

void chacha20Block(const std::uint8_t key[32], const std::uint8_t nonce[12],
                   std::uint32_t counter, std::uint8_t out[64]) noexcept {
    std::uint32_t initial[16]{
        0x61707865u, 0x3320646eu, 0x79622d32u, 0x6b206574u,
        loadLE32(key + 0),  loadLE32(key + 4),  loadLE32(key + 8),  loadLE32(key + 12),
        loadLE32(key + 16), loadLE32(key + 20), loadLE32(key + 24), loadLE32(key + 28),
        counter,
        loadLE32(nonce + 0), loadLE32(nonce + 4), loadLE32(nonce + 8)
    };
    std::uint32_t s[16];
    std::memcpy(s, initial, sizeof(s));
    for (int i = 0; i < 10; ++i) {
        // Column rounds
        quarterRound(s[0], s[4], s[8],  s[12]);
        quarterRound(s[1], s[5], s[9],  s[13]);
        quarterRound(s[2], s[6], s[10], s[14]);
        quarterRound(s[3], s[7], s[11], s[15]);
        // Diagonal rounds
        quarterRound(s[0], s[5], s[10], s[15]);
        quarterRound(s[1], s[6], s[11], s[12]);
        quarterRound(s[2], s[7], s[8],  s[13]);
        quarterRound(s[3], s[4], s[9],  s[14]);
    }
    for (int i = 0; i < 16; ++i) {
        storeLE32(out + i * 4, s[i] + initial[i]);
    }
    detail::secureZero(initial, sizeof(initial));
    detail::secureZero(s, sizeof(s));
}

void chacha20Xor(const std::uint8_t key[32], const std::uint8_t nonce[12],
                 std::uint32_t initialCounter, const std::uint8_t* in,
                 std::size_t len, std::uint8_t* out) noexcept {
    std::uint8_t block[64];
    std::uint32_t counter = initialCounter;
    std::size_t offset = 0;
    while (offset < len) {
        chacha20Block(key, nonce, counter++, block);
        const std::size_t chunk = (len - offset) < 64u ? (len - offset) : 64u;
        for (std::size_t i = 0; i < chunk; ++i) {
            out[offset + i] = static_cast<std::uint8_t>(in[offset + i] ^ block[i]);
        }
        offset += chunk;
    }
    detail::secureZero(block, sizeof(block));
}

// Portable radix-2^26 Poly1305 (no __uint128_t required, safe on ARM32/ARM64/x86/MSVC).
struct Poly1305 {
    std::uint32_t r[5]{};
    std::uint32_t h[5]{};
    std::uint32_t pad[4]{};
    std::uint8_t buffer[16]{};
    std::size_t leftover = 0;

    explicit Poly1305(const std::uint8_t key[32]) noexcept {
        // Clamp r per RFC 8439 §2.5
        r[0] = (loadLE32(key + 0)) & 0x3ffffffu;
        r[1] = (loadLE32(key + 3) >> 2) & 0x3ffff03u;
        r[2] = (loadLE32(key + 6) >> 4) & 0x3ffc0ffu;
        r[3] = (loadLE32(key + 9) >> 6) & 0x3f03fffu;
        r[4] = (loadLE32(key + 12) >> 8) & 0x00fffffu;

        pad[0] = loadLE32(key + 16);
        pad[1] = loadLE32(key + 20);
        pad[2] = loadLE32(key + 24);
        pad[3] = loadLE32(key + 28);
    }

    ~Poly1305() noexcept {
        detail::secureZero(r, sizeof(r));
        detail::secureZero(h, sizeof(h));
        detail::secureZero(pad, sizeof(pad));
        detail::secureZero(buffer, sizeof(buffer));
    }

    void blocks(const std::uint8_t* m, std::size_t bytes, bool isFinal) noexcept {
        const std::uint32_t hibit = isFinal ? 0u : (1u << 24);
        const std::uint32_t r0 = r[0], r1 = r[1], r2 = r[2], r3 = r[3], r4 = r[4];
        const std::uint32_t s1 = r1 * 5u, s2 = r2 * 5u, s3 = r3 * 5u, s4 = r4 * 5u;
        std::uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];

        while (bytes >= 16u) {
            h0 += (loadLE32(m + 0)) & 0x3ffffffu;
            h1 += (loadLE32(m + 3) >> 2) & 0x3ffffffu;
            h2 += (loadLE32(m + 6) >> 4) & 0x3ffffffu;
            h3 += (loadLE32(m + 9) >> 6) & 0x3ffffffu;
            h4 += (loadLE32(m + 12) >> 8) | hibit;

            std::uint64_t d0 = static_cast<std::uint64_t>(h0) * r0 +
                               static_cast<std::uint64_t>(h1) * s4 +
                               static_cast<std::uint64_t>(h2) * s3 +
                               static_cast<std::uint64_t>(h3) * s2 +
                               static_cast<std::uint64_t>(h4) * s1;
            std::uint64_t d1 = static_cast<std::uint64_t>(h0) * r1 +
                               static_cast<std::uint64_t>(h1) * r0 +
                               static_cast<std::uint64_t>(h2) * s4 +
                               static_cast<std::uint64_t>(h3) * s3 +
                               static_cast<std::uint64_t>(h4) * s2;
            std::uint64_t d2 = static_cast<std::uint64_t>(h0) * r2 +
                               static_cast<std::uint64_t>(h1) * r1 +
                               static_cast<std::uint64_t>(h2) * r0 +
                               static_cast<std::uint64_t>(h3) * s4 +
                               static_cast<std::uint64_t>(h4) * s3;
            std::uint64_t d3 = static_cast<std::uint64_t>(h0) * r3 +
                               static_cast<std::uint64_t>(h1) * r2 +
                               static_cast<std::uint64_t>(h2) * r1 +
                               static_cast<std::uint64_t>(h3) * r0 +
                               static_cast<std::uint64_t>(h4) * s4;
            std::uint64_t d4 = static_cast<std::uint64_t>(h0) * r4 +
                               static_cast<std::uint64_t>(h1) * r3 +
                               static_cast<std::uint64_t>(h2) * r2 +
                               static_cast<std::uint64_t>(h3) * r1 +
                               static_cast<std::uint64_t>(h4) * r0;

            std::uint32_t c = static_cast<std::uint32_t>(d0 >> 26); h0 = static_cast<std::uint32_t>(d0) & 0x3ffffffu;
            d1 += c; c = static_cast<std::uint32_t>(d1 >> 26); h1 = static_cast<std::uint32_t>(d1) & 0x3ffffffu;
            d2 += c; c = static_cast<std::uint32_t>(d2 >> 26); h2 = static_cast<std::uint32_t>(d2) & 0x3ffffffu;
            d3 += c; c = static_cast<std::uint32_t>(d3 >> 26); h3 = static_cast<std::uint32_t>(d3) & 0x3ffffffu;
            d4 += c; c = static_cast<std::uint32_t>(d4 >> 26); h4 = static_cast<std::uint32_t>(d4) & 0x3ffffffu;
            h0 += c * 5u; c = h0 >> 26; h0 &= 0x3ffffffu;
            h1 += c;

            m += 16;
            bytes -= 16;
        }
        h[0] = h0; h[1] = h1; h[2] = h2; h[3] = h3; h[4] = h4;
    }

    void update(const std::uint8_t* m, std::size_t bytes) noexcept {
        if (!m || bytes == 0) return;
        if (leftover > 0) {
            const std::size_t want = 16u - leftover;
            const std::size_t take = bytes < want ? bytes : want;
            std::memcpy(buffer + leftover, m, take);
            bytes -= take;
            m += take;
            leftover += take;
            if (leftover < 16u) return;
            blocks(buffer, 16u, false);
            leftover = 0;
        }
        if (bytes >= 16u) {
            const std::size_t want = bytes & ~std::size_t{15u};
            blocks(m, want, false);
            m += want;
            bytes -= want;
        }
        if (bytes > 0) {
            std::memcpy(buffer, m, bytes);
            leftover = bytes;
        }
    }

    void pad16(std::size_t len) noexcept {
        const std::size_t rem = len & 15u;
        if (rem == 0) return;
        const std::uint8_t zeros[16]{};
        update(zeros, 16u - rem);
    }

    void finish(std::uint8_t mac[16]) noexcept {
        if (leftover > 0) {
            buffer[leftover++] = 1u;
            while (leftover < 16u) buffer[leftover++] = 0u;
            blocks(buffer, 16u, true);
            leftover = 0;
        }

        std::uint32_t h0 = h[0], h1 = h[1], h2 = h[2], h3 = h[3], h4 = h[4];
        std::uint32_t c = h1 >> 26; h1 &= 0x3ffffffu;
        h2 += c; c = h2 >> 26; h2 &= 0x3ffffffu;
        h3 += c; c = h3 >> 26; h3 &= 0x3ffffffu;
        h4 += c; c = h4 >> 26; h4 &= 0x3ffffffu;
        h0 += c * 5u; c = h0 >> 26; h0 &= 0x3ffffffu;
        h1 += c;

        // Compute h + -p
        std::uint32_t g0 = h0 + 5u; c = g0 >> 26; g0 &= 0x3ffffffu;
        std::uint32_t g1 = h1 + c;  c = g1 >> 26; g1 &= 0x3ffffffu;
        std::uint32_t g2 = h2 + c;  c = g2 >> 26; g2 &= 0x3ffffffu;
        std::uint32_t g3 = h3 + c;  c = g3 >> 26; g3 &= 0x3ffffffu;
        std::uint32_t g4 = h4 + c - (1u << 26);

        // Select h if h < p, or g if h >= p (constant-time)
        std::uint32_t mask = (g4 >> 31) - 1u;
        g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
        mask = ~mask;
        h0 = (h0 & mask) | g0;
        h1 = (h1 & mask) | g1;
        h2 = (h2 & mask) | g2;
        h3 = (h3 & mask) | g3;
        h4 = (h4 & mask) | g4;

        // Pack h into 4x32-bit words
        h0 = ((h0) | (h1 << 26)) & 0xffffffffu;
        h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffffu;
        h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffffu;
        h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffffu;

        std::uint64_t f = static_cast<std::uint64_t>(h0) + pad[0]; h0 = static_cast<std::uint32_t>(f);
        f = static_cast<std::uint64_t>(h1) + pad[1] + (f >> 32);   h1 = static_cast<std::uint32_t>(f);
        f = static_cast<std::uint64_t>(h2) + pad[2] + (f >> 32);   h2 = static_cast<std::uint32_t>(f);
        f = static_cast<std::uint64_t>(h3) + pad[3] + (f >> 32);   h3 = static_cast<std::uint32_t>(f);

        storeLE32(mac + 0, h0);
        storeLE32(mac + 4, h1);
        storeLE32(mac + 8, h2);
        storeLE32(mac + 12, h3);
    }
};

void computeTag(const std::uint8_t key[32], const std::uint8_t nonce[12],
                const std::uint8_t* aad, std::size_t aadLen,
                const std::uint8_t* ct, std::size_t ctLen,
                std::uint8_t tag[16]) noexcept {
    std::uint8_t block0[64];
    chacha20Block(key, nonce, 0u, block0);
    Poly1305 poly(block0);
    detail::secureZero(block0, sizeof(block0));

    poly.update(aad, aadLen);
    poly.pad16(aadLen);
    poly.update(ct, ctLen);
    poly.pad16(ctLen);
    std::uint8_t lengths[16];
    storeLE64(lengths, static_cast<std::uint64_t>(aadLen));
    storeLE64(lengths + 8, static_cast<std::uint64_t>(ctLen));
    poly.update(lengths, sizeof(lengths));
    poly.finish(tag);
}

bool constantTimeEqual16(const std::uint8_t a[16], const std::uint8_t b[16]) noexcept {
    unsigned diff = 0;
    for (std::size_t i = 0; i < 16u; ++i) {
        diff |= static_cast<unsigned>(a[i] ^ b[i]);
    }
    return diff == 0;
}

bool validLength(std::size_t len) noexcept {
#if SIZE_MAX > 0xFFFFFFFFULL
    constexpr std::uint64_t kMaxAeadLen = static_cast<std::uint64_t>(0xFFFFFFFEu) * 64u;
    return static_cast<std::uint64_t>(len) <= kMaxAeadLen;
#else
    (void)len;
    return true;
#endif
}

} // namespace

bool chacha20Poly1305Seal(const std::uint8_t key[kChaChaKeySize],
                          const std::uint8_t nonce[kChaChaNonceSize],
                          const std::uint8_t* aad, std::size_t aadLen,
                          const std::uint8_t* plaintext, std::size_t len,
                          std::uint8_t* ciphertext,
                          std::uint8_t tag[kPoly1305TagSize]) noexcept {
    if (!key || !nonce || !tag) return false;
    if (aadLen > 0 && !aad) return false;
    if (len > 0 && (!plaintext || !ciphertext)) return false;
    if (!validLength(len)) return false;

    if (len > 0) {
        chacha20Xor(key, nonce, 1u, plaintext, len, ciphertext);
    }
    computeTag(key, nonce, aad, aadLen, ciphertext, len, tag);
    return true;
}

bool chacha20Poly1305Open(const std::uint8_t key[kChaChaKeySize],
                          const std::uint8_t nonce[kChaChaNonceSize],
                          const std::uint8_t* aad, std::size_t aadLen,
                          const std::uint8_t* ciphertext, std::size_t len,
                          const std::uint8_t tag[kPoly1305TagSize],
                          std::uint8_t* plaintext) noexcept {
    if (!key || !nonce || !tag) return false;
    if (aadLen > 0 && !aad) return false;
    if (len > 0 && (!ciphertext || !plaintext)) return false;
    if (!validLength(len)) return false;

    std::uint8_t expected[kPoly1305TagSize];
    computeTag(key, nonce, aad, aadLen, ciphertext, len, expected);
    const bool ok = constantTimeEqual16(expected, tag);
    detail::secureZero(expected, sizeof(expected));
    if (!ok) return false;

    if (len > 0) {
        chacha20Xor(key, nonce, 1u, ciphertext, len, plaintext);
    }
    return true;
}

bool chacha20Poly1305Encrypt(const std::vector<std::uint8_t>& key,
                             const std::vector<std::uint8_t>& nonce,
                             const std::vector<std::uint8_t>& aad,
                             const std::vector<std::uint8_t>& plaintext,
                             std::vector<std::uint8_t>& ciphertextOut,
                             std::array<std::uint8_t, kPoly1305TagSize>& tagOut) {
    if (key.size() != kChaChaKeySize || nonce.size() != kChaChaNonceSize) return false;
    ciphertextOut.resize(plaintext.size());
    if (!chacha20Poly1305Seal(key.data(), nonce.data(),
                              aad.data(), aad.size(),
                              plaintext.data(), plaintext.size(),
                              ciphertextOut.data(), tagOut.data())) {
        ciphertextOut.clear();
        return false;
    }
    return true;
}

bool chacha20Poly1305Decrypt(const std::vector<std::uint8_t>& key,
                             const std::vector<std::uint8_t>& nonce,
                             const std::vector<std::uint8_t>& aad,
                             const std::vector<std::uint8_t>& ciphertext,
                             const std::array<std::uint8_t, kPoly1305TagSize>& tag,
                             std::vector<std::uint8_t>& plaintextOut) {
    if (key.size() != kChaChaKeySize || nonce.size() != kChaChaNonceSize) {
        plaintextOut.clear();
        return false;
    }
    std::vector<std::uint8_t> tmp(ciphertext.size());
    if (!chacha20Poly1305Open(key.data(), nonce.data(),
                              aad.data(), aad.size(),
                              ciphertext.data(), ciphertext.size(),
                              tag.data(), tmp.data())) {
        detail::secureZero(tmp.data(), tmp.size());
        plaintextOut.clear();
        return false;
    }
    plaintextOut = std::move(tmp);
    return true;
}

} // namespace Crypto
} // namespace LSX_LIB
