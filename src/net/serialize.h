// Unified serialization: one `template <class S> bool serialize(S &s)` per message serves both directions, so a
// message's read and write can never drift apart (MiusPlayer wrote and read every packed struct by hand on each side).
// Every read is range-checked: a value outside the declared range makes decoding fail instead of reaching the engine.
//
//   struct Chat {
//       u8 from; std::string text;
//       template <class S> bool serialize(S &s) { FL_SER(s.uint(from, 0, 31)); FL_SER(s.string(text, 200)); return true; }
//   };
#pragma once
#include "bitstream.h"
#include <cmath>
#include <string>
#include <vector>

#define FL_SER(x) do { if (!(x)) return false; } while (0)

namespace fl {

class WriteStream {
public:
    static constexpr bool writing = true, reading = false;
    WriteStream(u8 *buf, size_t cap) : w(buf, cap) {}

    bool bits(u32 &v, int n) { w.write_bits(v, n); return !w.overflowed(); }
    bool boolean(bool &b) { u32 v = b ? 1 : 0; return bits(v, 1); }
    template <class T> bool uint(T &v, u32 lo, u32 hi)
    {
        u32 u = (u32)v - lo;
        if ((u32)v < lo || (u32)v > hi) return false;
        return bits(u, bits_required(hi - lo));
    }
    bool sint(i32 &v, i32 lo, i32 hi)
    {
        if (v < lo || v > hi) return false;
        u32 u = (u32)(v - lo);
        return bits(u, bits_required((u32)(hi - lo)));
    }
    bool u32_(u32 &v) { return bits(v, 32); }
    bool u64_(u64 &v) { w.write_u64(v); return !w.overflowed(); }
    bool f32(float &f) { u32 u; memcpy(&u, &f, 4); return bits(u, 32); }
    // f quantised to `res` inside [lo, hi]; values outside are clamped (a game value just past the range is not an error)
    bool qfloat(float &f, float lo, float hi, float res)
    {
        u32 steps = (u32)std::ceil((hi - lo) / res);
        float c = f < lo ? lo : f > hi ? hi : f;
        u32 q = (u32)std::lround((c - lo) / res);
        if (q > steps) q = steps;
        return bits(q, bits_required(steps));
    }
    bool varuint(u32 &v) { w.write_varuint(v); return !w.overflowed(); }
    bool bytes(void *p, size_t n) { w.write_bytes(p, n); return !w.overflowed(); }
    bool string(std::string &s, size_t max_len)
    {
        if (s.size() > max_len) return false;
        u32 n = (u32)s.size();
        return varuint(n) && bytes((void *)s.data(), n);
    }
    bool blob(std::vector<u8> &b, size_t max_len)
    {
        if (b.size() > max_len) return false;
        u32 n = (u32)b.size();
        return varuint(n) && (n == 0 || bytes(b.data(), n));
    }
    bool align() { w.align(); return !w.overflowed(); }
    size_t finish() { return w.finish(); }
    bool overflowed() const { return w.overflowed(); }
    size_t bits_used() const { return w.bits_written(); }

    BitWriter w;
};

class ReadStream {
public:
    static constexpr bool writing = false, reading = true;
    ReadStream(const u8 *buf, size_t size) : r(buf, size) {}

    bool bits(u32 &v, int n) { v = r.read_bits(n); return !r.overflowed(); }
    bool boolean(bool &b) { u32 v; if (!bits(v, 1)) return false; b = v != 0; return true; }
    template <class T> bool uint(T &v, u32 lo, u32 hi)
    {
        u32 u;
        if (!bits(u, bits_required(hi - lo))) return false;
        if (u > hi - lo) return false;
        v = (T)(u + lo);
        return true;
    }
    bool sint(i32 &v, i32 lo, i32 hi)
    {
        u32 u;
        if (!bits(u, bits_required((u32)(hi - lo)))) return false;
        if (u > (u32)(hi - lo)) return false;
        v = (i32)u + lo;
        return true;
    }
    bool u32_(u32 &v) { return bits(v, 32); }
    bool u64_(u64 &v) { v = r.read_u64(); return !r.overflowed(); }
    bool f32(float &f)
    {
        u32 u;
        if (!bits(u, 32)) return false;
        memcpy(&f, &u, 4);
        return std::isfinite(f);       // NaN / inf never reach the engine
    }
    bool qfloat(float &f, float lo, float hi, float res)
    {
        u32 steps = (u32)std::ceil((hi - lo) / res), q;
        if (!bits(q, bits_required(steps)) || q > steps) return false;
        f = lo + q * res;
        return true;
    }
    bool varuint(u32 &v) { v = r.read_varuint(); return !r.overflowed(); }
    bool bytes(void *p, size_t n) { return r.read_bytes(p, n); }
    bool string(std::string &s, size_t max_len)
    {
        u32 n;
        if (!varuint(n) || n > max_len || n > r.bytes_remaining() + 8) return false;
        s.resize(n);
        return bytes(&s[0], n);        // an empty one too: the writer goes on to a whole byte after it, so must the reader
    }
    bool blob(std::vector<u8> &b, size_t max_len)
    {
        u32 n;
        if (!varuint(n) || n > max_len || n > r.bytes_remaining() + 8) return false;
        b.resize(n);
        return n == 0 || bytes(b.data(), n);
    }
    bool align() { r.align(); return !r.overflowed(); }
    bool overflowed() const { return r.overflowed(); }

    BitReader r;
};

// A message to bytes and back.
template <class M> std::vector<u8> encode(M &m, size_t max_size = 64 * 1024)
{
    std::vector<u8> buf(max_size);
    WriteStream s(buf.data(), buf.size());
    if (!m.serialize(s) || s.overflowed()) return {};
    buf.resize(s.finish());
    if (buf.empty()) buf.push_back(0);      // an empty message is still one byte, so "empty" can mean "failed"
    return buf;
}

template <class M> bool decode(const std::vector<u8> &data, M &m)
{
    ReadStream s(data.data(), data.size());
    return m.serialize(s) && !s.overflowed();
}

}  // namespace fl
