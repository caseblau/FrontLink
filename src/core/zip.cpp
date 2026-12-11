#include "zip.h"
#include "hash.h"
#include <cstring>

namespace fl {

static void put16(std::vector<u8> &b, u32 v) { b.push_back((u8)v); b.push_back((u8)(v >> 8)); }
static void put32(std::vector<u8> &b, u32 v) { put16(b, v & 0xffff); put16(b, v >> 16); }
static u32 get16(const u8 *p) { return p[0] | p[1] << 8; }
static u32 get32(const u8 *p) { return get16(p) | get16(p + 2) << 16; }

std::vector<u8> zip_store(const std::vector<ZipEntry> &entries)
{
    std::vector<u8> out, dir;
    for (const ZipEntry &e : entries) {
        u32 crc = crc32(e.data.data(), e.data.size()), size = (u32)e.data.size(), at = (u32)out.size();
        // local header: version 1.0, flags bit 11 (names are UTF-8), stored, no time
        put32(out, 0x04034b50); put16(out, 10); put16(out, 0x800); put16(out, 0); put16(out, 0); put16(out, 0x21);
        put32(out, crc); put32(out, size); put32(out, size); put16(out, (u32)e.name.size()); put16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), e.data.begin(), e.data.end());
        put32(dir, 0x02014b50); put16(dir, 10); put16(dir, 10); put16(dir, 0x800); put16(dir, 0); put16(dir, 0); put16(dir, 0x21);
        put32(dir, crc); put32(dir, size); put32(dir, size); put16(dir, (u32)e.name.size()); put16(dir, 0); put16(dir, 0);
        put16(dir, 0); put16(dir, 0); put32(dir, 0); put32(dir, at);
        dir.insert(dir.end(), e.name.begin(), e.name.end());
    }
    u32 dir_at = (u32)out.size(), dir_size = (u32)dir.size();
    out.insert(out.end(), dir.begin(), dir.end());
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, (u32)entries.size()); put16(out, (u32)entries.size());
    put32(out, dir_size); put32(out, dir_at); put16(out, 0);
    return out;
}

bool zip_read_stored(const std::vector<u8> &zip, std::vector<ZipEntry> &out)
{
    out.clear();
    size_t at = 0;
    while (at + 30 <= zip.size() && get32(&zip[at]) == 0x04034b50) {
        const u8 *h = &zip[at];
        if (get16(h + 8) != 0) return false;                 // only stored entries
        u32 crc = get32(h + 14), size = get32(h + 18), name_len = get16(h + 26), extra = get16(h + 28);
        size_t data_at = at + 30 + name_len + extra;
        if (data_at + size > zip.size() || get32(h + 22) != size) return false;
        ZipEntry e;
        e.name.assign((const char *)h + 30, name_len);
        e.data.assign((const char *)&zip[data_at], size);
        if (crc32(e.data.data(), e.data.size()) != crc) return false;
        out.push_back(e);
        at = data_at + size;
    }
    // the central directory (or, with no entries, its end) must follow the last entry
    return at + 4 <= zip.size() && (get32(&zip[at]) == 0x02014b50 || (out.empty() && get32(&zip[at]) == 0x06054b50));
}

}  // namespace fl