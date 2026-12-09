// Basic integer types and small helpers shared by every layer.
#pragma once
#include <cstdint>
#include <cstddef>

namespace fl {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i8 = int8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

// A unit in a battle: kind << 32 | id. kind 1 = vehicle (i_techn), 2 = soldier (i_human); id = the hex number at the end of
// the engine object's name. Both games load the same battle description, so the same unit has the same key on every PC.
using EntityKey = u64;
enum EntityKind : u32 { ENTITY_VEHICLE = 1, ENTITY_SOLDIER = 2 };
inline EntityKey make_key(u32 kind, u32 id) { return (u64)kind << 32 | id; }
inline u32 key_kind(EntityKey k) { return (u32)(k >> 32); }
inline u32 key_id(EntityKey k) { return (u32)k; }

// Sequence numbers wrap at 2^16; a is newer than b when it is ahead by less than half the range.
inline bool seq_greater(u16 a, u16 b) { return a != b && (u16)(a - b) < 0x8000; }
inline bool seq_less(u16 a, u16 b) { return seq_greater(b, a); }

template <class T> inline T clamp(T v, T lo, T hi) { return v < lo ? lo : v > hi ? hi : v; }

}  // namespace fl
