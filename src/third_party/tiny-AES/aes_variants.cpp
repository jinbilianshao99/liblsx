/**
 * @file aes_variants.cpp
 * @brief [LIBLSX 本地适配] 把上游 tiny-AES-c 编译成 128/192/256 三个命名空间实例。
 * @details 上游用编译期宏 AES128/AES192/AES256 决定密钥长度，一份源码只能有一种，
 * 且 AES_ctx 的 RoundKey 大小随密钥长度变化。这里每个实例把 aes.h 与 aes.c
 * 一起包进独立 namespace，生成互不冲突的三套符号。
 * 每次展开前 #undef 会重定义的宏，避免 GCC 的宏重定义警告。
 * 上游源码：kokke/tiny-AES-c（Unlicense），见 Include/third_party/README.md。
 */
#include <cstdint>
#include <cstring>

// 此源文件专用于三种密钥长度，隔离上层工程的 tiny-AES 开关。
#undef ECB
#undef CBC
#undef CTR
#include "Crypto/Aes.h"
#include "../../Crypto/SecureZero.h"

#undef _AES_H_
#undef AES_KEYLEN
#undef AES_keyExpSize
#undef AES_BLOCKLEN
#undef Nk
#undef Nr
#undef Nb
#undef AES128
#undef AES192
#undef AES256
#define AES128 1
namespace lsx_aes128 {
#include "third_party/tiny-AES/aes.h"
#include "aes.c"
static_assert(AES_KEYLEN == 16 && sizeof(AES_ctx) == 192, "unexpected AES-128 layout");
}
#undef AES128

#undef _AES_H_
#undef AES_KEYLEN
#undef AES_keyExpSize
#undef AES_BLOCKLEN
#undef Nk
#undef Nr
#undef Nb
#undef AES128
#undef AES192
#undef AES256
#define AES192 1
namespace lsx_aes192 {
#include "third_party/tiny-AES/aes.h"
#include "aes.c"
static_assert(AES_KEYLEN == 24 && sizeof(AES_ctx) == 224, "unexpected AES-192 layout");
}
#undef AES192

#undef _AES_H_
#undef AES_KEYLEN
#undef AES_keyExpSize
#undef AES_BLOCKLEN
#undef Nk
#undef Nr
#undef Nb
#undef AES128
#undef AES192
#undef AES256
#define AES256 1
namespace lsx_aes256 {
#include "third_party/tiny-AES/aes.h"
#include "aes.c"
static_assert(AES_KEYLEN == 32 && sizeof(AES_ctx) == 256, "unexpected AES-256 layout");
}
#undef AES256

#undef ECB
#undef CBC
#undef CTR

namespace LSX_LIB {
namespace Crypto {
namespace
{
// 直接构造正确类型的上下文；按实参关联查找对应变体的 C 函数。
template<class Fn>
void withContext(int bits, const Fn& fn)
{
    auto run = [&](auto& ctx) {
        struct Wipe {
            void* p;
            std::size_t n;
            ~Wipe() { detail::secureZero(p, n); }
        } wipe{&ctx, sizeof(ctx)};
        fn(ctx);
    };
    switch (bits)
    {
    case 128: { lsx_aes128::AES_ctx ctx{}; run(ctx); break; }
    case 192: { lsx_aes192::AES_ctx ctx{}; run(ctx); break; }
    case 256: { lsx_aes256::AES_ctx ctx{}; run(ctx); break; }
    }
}
} // namespace

void Aes::cryptEcb(std::uint8_t* buf, std::size_t len, bool enc) const
{
    withContext(key_bits_, [&](auto& ctx) {
        AES_init_ctx(&ctx, key_.data());
        for (std::size_t i = 0; i < len; i += 16)
            enc ? AES_ECB_encrypt(&ctx, buf + i) : AES_ECB_decrypt(&ctx, buf + i);
    });
}

void Aes::cryptCbc(std::uint8_t* buf, std::size_t len, const std::uint8_t* iv, bool enc) const
{
    withContext(key_bits_, [&](auto& ctx) {
        AES_init_ctx_iv(&ctx, key_.data(), iv);
        enc ? AES_CBC_encrypt_buffer(&ctx, buf, len) : AES_CBC_decrypt_buffer(&ctx, buf, len);
    });
}

void Aes::cryptCtr(std::uint8_t* buf, std::size_t len, const std::uint8_t* iv) const
{
    withContext(key_bits_, [&](auto& ctx) {
        AES_init_ctx_iv(&ctx, key_.data(), iv);
        AES_CTR_xcrypt_buffer(&ctx, buf, len);
    });
}
} // namespace Crypto
} // namespace LSX_LIB
