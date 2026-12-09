// Hashes: FNV-1a for content fingerprints, CRC-32 for packet integrity, SipHash-2-4 for keyed values (connect cookies,
// password proofs) that a third party must not be able to forge.
#pragma once
#include "types.h"
#include <cstring>

namespace fl {

inline u32 fnv32(const void *data, size_t n, u32 h = 2166136261u)
{
    const u8 *p = (const u8 *)data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

inline u64 fnv64(const void *data, size_t n, u64 h = 1469598103934665603ull)
{
    const u8 *p = (const u8 *)data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

inline u32 crc32(const void *data, size_t n, u32 crc = 0)
{
    static u32 table[256];
    static bool ready;
    if (!ready) {
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        ready = true;
    }
    const u8 *p = (const u8 *)data;
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
    return ~crc;
}

struct SipKey { u64 k0, k1; };

inline u64 siphash24(const SipKey &key, const void *data, size_t n)
{
    auto rotl = [](u64 x, int b) { return (x << b) | (x >> (64 - b)); };
    u64 v0 = 0x736f6d6570736575ull ^ key.k0, v1 = 0x646f72616e646f6dull ^ key.k1;
    u64 v2 = 0x6c7967656e657261ull ^ key.k0, v3 = 0x7465646279746573ull ^ key.k1;
    auto round = [&]() {
        v0 += v1; v1 = rotl(v1, 13); v1 ^= v0; v0 = rotl(v0, 32);
        v2 += v3; v3 = rotl(v3, 16); v3 ^= v2;
        v0 += v3; v3 = rotl(v3, 21); v3 ^= v0;
        v2 += v1; v1 = rotl(v1, 17); v1 ^= v2; v2 = rotl(v2, 32);
    };
    const u8 *p = (const u8 *)data;
    size_t blocks = n / 8;
    for (size_t i = 0; i < blocks; i++) {
        u64 m;
        memcpy(&m, p + i * 8, 8);
        v3 ^= m; round(); round(); v0 ^= m;
    }
    u64 last = (u64)n << 56;
    for (size_t i = 0; i < (n & 7); i++) last |= (u64)p[blocks * 8 + i] << (8 * i);
    v3 ^= last; round(); round(); v0 ^= last;
    v2 ^= 0xff;
    round(); round(); round(); round();
    return v0 ^ v1 ^ v2 ^ v3;
}

}  // namespace fl
