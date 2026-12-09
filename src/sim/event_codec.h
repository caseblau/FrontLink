// Encodings the world-event messages share (shots.h, hits.h).
#pragma once
#include "../net/serialize.h"
#include <cstring>

namespace fl {

static const u32 kNoDesc = 0xffffffffu;

// A description number: varuint of number + 1, so "none" is one byte.
template <class S> bool ser_desc(S &s, u32 &id)
{
    u32 v = id + 1;
    FL_SER(s.varuint(v));
    if (S::reading) id = v - 1;
    return true;
}

// A unit key, or 0 for none.
template <class S> bool ser_key(S &s, EntityKey &k)
{
    bool has = k != 0;
    FL_SER(s.boolean(has));
    if (!has) { k = 0; return true; }
    u32 kind = key_kind(k), id = key_id(k);
    FL_SER(s.uint(kind, 0, 3));
    FL_SER(s.varuint(id));
    if (S::reading) k = make_key(kind, id);
    return true;
}

// n bytes (a multiple of 4, at most 256) as 32-bit words: one bit per word, then the words that are not zero.
template <class S> bool ser_sparse(S &s, u8 *p, size_t n)
{
    const size_t words = n / 4;
    u32 mask[2] = {};
    for (size_t w = 0; S::writing && w < words; w++) {
        u32 v;
        memcpy(&v, p + w * 4, 4);
        if (v) mask[w / 32] |= 1u << (w % 32);
    }
    for (size_t at = 0; at < words; at += 32) FL_SER(s.bits(mask[at / 32], (int)(words - at < 32 ? words - at : 32)));
    if (S::reading) memset(p, 0, n);
    for (size_t w = 0; w < words; w++) {
        if (!(mask[w / 32] & (1u << (w % 32)))) continue;
        u32 v = 0;
        if (S::writing) memcpy(&v, p + w * 4, 4);
        FL_SER(s.u32_(v));
        if (S::reading) memcpy(p + w * 4, &v, 4);
    }
    return true;
}

// What identifies an ammunition description besides its number: its first two numbers and its type code. A number that
// leads to other ammunition here is refused - nothing rather than the wrong thing.
struct AmmoCheck {
    float two[2] = {};
    u32 code = 0;
    bool operator==(const AmmoCheck &o) const { return !memcmp(two, o.two, 8) && code == o.code; }
    bool operator!=(const AmmoCheck &o) const { return !(*this == o); }
    template <class S> bool serialize(S &s)
    {
        FL_SER(s.bytes(two, 8));
        FL_SER(s.u32_(code));
        return true;
    }
};

}  // namespace fl
