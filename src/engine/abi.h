// Gravitech 3 object ABI (Graviteam Tactics: Mius Front), as recovered by MiusPlayer (src/engine.h, 0BSD, VampyrCat).
// Only what the plugin needs to exist as an engine object; everything build-specific is in the game database.
//
// The engine builds programs from .codelib modules (ordinary DLLs exporting GetFactory3). A program definition (progpack)
// names the modules, the objects to create and each pipeline's order; the stock game reserves an i_network object and
// ships a basic_network.codelib that does nothing with it. FrontLink is a replacement basic_network.codelib.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include "../core/types.h"

namespace fl {
namespace engine {

struct Object;
typedef void (*Handler)(Object *self, void *msg);
typedef u32 (*HashFn)(const char **key, u32 slots);

// Command table embedded in every object at +0x80: open-addressed hash, name -> handler. Pipelines look handlers up here
// directly, so it is laid out exactly like the engine's.
struct HashSlot { u32 hash, index; };       // hash has bit 31 set when the slot is used
struct CmdTable {
    Handler *vals;
    u32 pad08, count;
    u32 cap, pad14;
    const char **keys;
    u32 pad20, key_count;
    u32 key_cap, pad2c;
    HashSlot *slots;
    u32 pad38, nslots;
    u32 slot_cap, pad44;
    HashFn hash;
    u32 factor, limit;
};

// Object manager, reachable from every object at +0x60. vtbl[9] find(objman, key{class, name}), vtbl[12] broadcast.
struct ObjMan { void **vtbl; };

// Base header shared by every engine class (0xf0 bytes).
//   vtbl[0] deleting destructor(self, flags)   vtbl[1] query(self, u32 *out)   vtbl[2] dispatch(self, msg)
struct Object {
    void **vtbl;            // +0x00
    char full[64];          // +0x08 "i_network:network"
    const char *iface;      // +0x48
    char *inst;             // +0x50 points into full[]
    const char *author;     // +0x58
    ObjMan *objman;         // +0x60
    u32 z68, refs;          // +0x68
    u64 z70, z78;           // +0x70
    CmdTable cmds;          // +0x80
    u64 zd8;                // +0xd8
    void *deps;             // +0xe0
    u32 dep_n;              // +0xe8
    u32 flags;              // +0xec bit 0 synced, bit 1 single instance
};
static_assert(offsetof(Object, iface) == 0x48, "layout");
static_assert(offsetof(Object, objman) == 0x60, "layout");
static_assert(offsetof(Object, cmds) == 0x80, "layout");
static_assert(offsetof(Object, cmds.hash) == 0xc8, "layout");
static_assert(offsetof(Object, flags) == 0xec, "layout");
static_assert(sizeof(Object) == 0xf0, "layout");

// Message passed to dispatch and handlers: vtable, command name, then the command's payload.
struct Msg { void **vtbl; const char *name; };
// Config reader field ("u:port", "b:flag", "f:value", "$:text").
struct Field { const char *key; void *dest; };
// Creation context: +0x10 instance name, +0x18 object manager, +0x20 config reader.
struct CreateCtx { void *p0, *p8; const char *inst; ObjMan *objman; void **reader; };

inline u32 engine_hash(const char **key, u32 n)
{
    u32 h = 0, m = 0x7e9f;
    for (const char *s = *key; *s; s++) {
        h = (m * h + (int)*s) % n;
        m = (m * 0x6a2f) % (n - 1);
    }
    return h;
}

// The engine's list of objects as its routines take it: pointer array at +0, count at +0xc.
struct EngList { Object **data; u32 a8, count, cap, pad; };
static_assert(offsetof(EngList, count) == 0xc, "layout");

// Memory that can be read (committed, not a guard page). Asking the system takes as long as the region is large - MiusPlayer
// measured 55 microseconds a call where the game keeps its units, and a quarter of a joining game's time in a battle of
// 1280 units - so each thread keeps the regions it found readable for half a second (readable_new_step, every frame and
// step) or until the game's objects change (readable_forget). The game gives none of that memory back in between. For a
// value that may be no pointer at all: readable_span, which always asks.
inline std::atomic<u32> g_readable_generation{ 1 };
inline std::atomic<u32> g_readable_since{ 0 };

inline void readable_forget()
{
    g_readable_since = (u32)GetTickCount();
    g_readable_generation++;
}

inline void readable_new_step()
{
    if ((u32)GetTickCount() - g_readable_since >= 500) readable_forget();
}

struct ReadableRegion { const u8 *from, *to; };
static const u32 kReadableRegions = 4096;
inline thread_local ReadableRegion *t_readable = nullptr;        // sorted, none overlapping (one block a thread, never freed)
inline thread_local u32 t_readable_n = 0, t_readable_generation = 0;

inline bool readable(const void *p, size_t n)
{
    const u8 *a = (const u8 *)p, *b = a + n;
    if (!p || b < a) return false;
    const u32 generation = g_readable_generation.load(std::memory_order_relaxed);
    if (t_readable_generation != generation) {
        t_readable_n = 0;
        t_readable_generation = generation;
    }
    u32 lo = 0, hi = t_readable_n;                 // the first region that starts after a
    while (lo < hi) {
        u32 m = (lo + hi) / 2;
        if (t_readable[m].from <= a) lo = m + 1;
        else hi = m;
    }
    if (lo && b <= t_readable[lo - 1].to) return true;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
    const ReadableRegion r = { (const u8 *)mbi.BaseAddress, (const u8 *)mbi.BaseAddress + mbi.RegionSize };
    if (b > r.to) return false;
    if (!t_readable && !(t_readable = (ReadableRegion *)malloc(kReadableRegions * sizeof(ReadableRegion)))) return true;
    if (t_readable_n == kReadableRegions) t_readable_n = lo = 0;
    // (the system says where a region starts as the address's own page: one already here from a later page grows down)
    if (lo && t_readable[lo - 1].to > r.from) {
        t_readable[lo - 1].to = r.to > t_readable[lo - 1].to ? r.to : t_readable[lo - 1].to;
        return true;
    }
    if (lo < t_readable_n && t_readable[lo].from < r.to) {
        t_readable[lo].from = r.from;
        t_readable[lo].to = r.to > t_readable[lo].to ? r.to : t_readable[lo].to;
        return true;
    }
    memmove(t_readable + lo + 1, t_readable + lo, (t_readable_n - lo) * sizeof(ReadableRegion));
    t_readable[lo] = r;
    t_readable_n++;
    return true;
}

// How many of the n bytes at p can be read now, asked of the system at once (no cache: a page freed a moment ago is not
// taken as readable). Follows the region boundary into the next region.
inline size_t readable_span(const void *p, size_t n)
{
    size_t got = 0;
    const u8 *at = (const u8 *)p;
    while (got < n) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!at || !VirtualQuery(at, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) break;
        size_t in_region = (size_t)((const u8 *)mbi.BaseAddress + mbi.RegionSize - at);
        got += in_region;
        at += in_region;
    }
    return got < n ? got : n;
}

// The object manager's find (vtbl[9]) takes a link record and reads only its class and name (every build).
inline Object *find_object(ObjMan *om, const char *iface, const char *name)
{
    if (!om) return nullptr;
    struct Key { const char *iface, *name; void *dest; u32 flags, pad; } key = { iface, name, nullptr, 0, 0 };
    return ((Object *(*)(ObjMan *, Key *))om->vtbl[9])(om, &key);
}

// [base, base + size) of a loaded module
inline bool module_range(const void *base, size_t &size)
{
    if (!base) return false;
    auto *dos = (const IMAGE_DOS_HEADER *)base;
    auto *nt = (const IMAGE_NT_HEADERS *)((const u8 *)base + dos->e_lfanew);
    size = nt->OptionalHeader.SizeOfImage;
    return true;
}

inline Handler lookup(Object *o, const char *name)
{
    CmdTable &t = o->cmds;
    if (!t.nslots || !t.hash) return nullptr;
    u32 h = t.hash(&name, t.nslots);
    for (u32 i = 0; i < t.nslots; i++) {
        HashSlot &s = t.slots[(i + h) & (t.nslots - 1)];
        if (!(s.hash & 0x80000000u)) return nullptr;
        if ((s.hash & 0x7fffffffu) == h && !strcmp(t.keys[s.index], name)) return t.vals[s.index];
    }
    return nullptr;
}

}  // namespace engine
}  // namespace fl
