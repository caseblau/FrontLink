// Bit-level writer and reader. The reader never reads past its buffer: running out sets a flag and yields zeros, so a
// malformed or hostile datagram can make a message fail to decode but never crash the game.
#pragma once
#include "../core/types.h"
#include <cstring>

namespace fl {

inline u32 bit_mask(int bits) { return bits >= 32 ? 0xffffffffu : (1u << bits) - 1; }

// Bits needed to store every value of 0..range.
inline int bits_required(u32 range)
{
    int n = 0;
    while (range) { n++; range >>= 1; }
    return n;
}

class BitWriter {
public:
    BitWriter(u8 *buf, size_t cap) : data_(buf), cap_(cap) {}

    void write_bits(u32 value, int bits)
    {
        if (bits <= 0) return;
        scratch_ |= (u64)(value & bit_mask(bits)) << scratch_bits_;
        scratch_bits_ += bits;
        while (scratch_bits_ >= 8) {
            if (bytes_ < cap_) data_[bytes_] = (u8)scratch_;
            else overflow_ = true;
            bytes_++;
            scratch_ >>= 8;
            scratch_bits_ -= 8;
        }
    }
    void write_u8(u8 v) { write_bits(v, 8); }
    void write_u16(u16 v) { write_bits(v, 16); }
    void write_u32(u32 v) { write_bits(v, 32); }
    void write_u64(u64 v) { write_bits((u32)v, 32); write_bits((u32)(v >> 32), 32); }
    void write_varuint(u32 v)
    {
        do {
            u8 b = v & 0x7f;
            v >>= 7;
            write_u8(b | (v ? 0x80 : 0));
        } while (v);
    }
    void align() { if (scratch_bits_) write_bits(0, 8 - scratch_bits_); }
    void write_bytes(const void *p, size_t n)
    {
        align();
        if (bytes_ + n > cap_) { overflow_ = true; bytes_ += n; return; }
        memcpy(data_ + bytes_, p, n);
        bytes_ += n;
    }
    size_t bits_written() const { return bytes_ * 8 + scratch_bits_; }
    size_t bytes_written() const { return bytes_ + (scratch_bits_ ? 1 : 0); }
    size_t finish() { align(); return bytes_; }
    bool overflowed() const { return overflow_; }
    size_t capacity() const { return cap_; }

private:
    u8 *data_;
    size_t cap_, bytes_ = 0;
    u64 scratch_ = 0;
    int scratch_bits_ = 0;
    bool overflow_ = false;
};

class BitReader {
public:
    BitReader(const u8 *buf, size_t size) : data_(buf), size_(size) {}

    u32 read_bits(int bits)
    {
        if (bits <= 0) return 0;
        while (scratch_bits_ < bits) {
            u64 b = 0;
            if (pos_ < size_) b = data_[pos_];
            else overflow_ = true;
            pos_++;
            scratch_ |= b << scratch_bits_;
            scratch_bits_ += 8;
        }
        u32 v = (u32)(scratch_ & bit_mask(bits));
        scratch_ >>= bits;
        scratch_bits_ -= bits;
        return v;
    }
    u8 read_u8() { return (u8)read_bits(8); }
    u16 read_u16() { return (u16)read_bits(16); }
    u32 read_u32() { return read_bits(32); }
    u64 read_u64() { u64 lo = read_bits(32); return lo | (u64)read_bits(32) << 32; }
    u32 read_varuint()
    {
        u32 v = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            u8 b = read_u8();
            v |= (u32)(b & 0x7f) << shift;
            if (!(b & 0x80)) return v;
        }
        overflow_ = true;
        return 0;
    }
    void align()
    {
        int drop = scratch_bits_ % 8;
        scratch_ >>= drop;
        scratch_bits_ -= drop;
    }
    bool read_bytes(void *out, size_t n)
    {
        align();
        u8 *o = (u8 *)out;
        size_t i = 0;
        while (i < n && scratch_bits_) o[i++] = read_u8();     // bytes already buffered
        if (i < n) {
            if (pos_ + (n - i) > size_) { overflow_ = true; memset(o + i, 0, n - i); pos_ = size_; return false; }
            memcpy(o + i, data_ + pos_, n - i);
            pos_ += n - i;
        }
        return !overflow_;
    }
    size_t bits_remaining() const { return pos_ >= size_ ? scratch_bits_ : (size_ - pos_) * 8 + scratch_bits_; }
    size_t bytes_remaining() const { return bits_remaining() / 8; }
    bool overflowed() const { return overflow_; }

private:
    const u8 *data_;
    size_t size_, pos_ = 0;
    u64 scratch_ = 0;
    int scratch_bits_ = 0;
    bool overflow_ = false;
};

}  // namespace fl
