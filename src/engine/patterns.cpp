#include "patterns.h"
#include "../core/config.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace fl {

// A loaded module's bytes, as they are. (Built with AddressSanitizer, the tests read their own program this way: its
// guard bytes around globals are part of the image, not an overflow - so this copy is not checked.)
#ifdef __SANITIZE_ADDRESS__
__declspec(no_sanitize_address) static void copy_image(u8 *to, const u8 *from, size_t n)
{
    for (size_t i = 0; i < n; i++) to[i] = ((const volatile u8 *)from)[i];
}
#else
static void copy_image(u8 *to, const u8 *from, size_t n) { memcpy(to, from, n); }
#endif

static bool layout_sections(const u8 *file, size_t file_size, bool mapped, ModuleImage &out, std::string *why)
{
    auto fail = [&](const char *w) { if (why) *why = w; return false; };
    if (file_size < sizeof(IMAGE_DOS_HEADER)) return fail("too small");
    auto *dos = (const IMAGE_DOS_HEADER *)file;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > file_size)
        return fail("not a PE file");
    auto *nt = (const IMAGE_NT_HEADERS64 *)(file + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return fail("not a 64-bit PE file");
    size_t image_size = nt->OptionalHeader.SizeOfImage;
    if (image_size == 0 || image_size > (512u << 20)) return fail("odd image size");
    out.stamp = nt->FileHeader.TimeDateStamp;
    out.bytes.assign(image_size, 0);
    out.code.clear();
    size_t headers = (std::min)((size_t)nt->OptionalHeader.SizeOfHeaders, (std::min)(image_size, file_size));
    copy_image(out.bytes.data(), file, headers);
    auto *sec = IMAGE_FIRST_SECTION(nt);
    if ((const u8 *)(sec + nt->FileHeader.NumberOfSections) > file + (mapped ? image_size : file_size)) return fail("section table cut off");
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        size_t rva = sec->VirtualAddress, vsize = sec->Misc.VirtualSize ? sec->Misc.VirtualSize : sec->SizeOfRawData;
        if (rva >= image_size) continue;
        vsize = (std::min)(vsize, image_size - rva);
        size_t from = mapped ? rva : sec->PointerToRawData;
        size_t n = mapped ? vsize : (std::min)((size_t)sec->SizeOfRawData, vsize);
        if (from < (mapped ? image_size : file_size)) {
            n = (std::min)(n, (mapped ? image_size : file_size) - from);
            copy_image(out.bytes.data() + rva, file + from, n);
        }
        if (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) out.code.push_back({ (u32)rva, (u32)vsize });
    }
    if (out.code.empty()) return fail("no code section");
    return true;
}

bool load_image_file(const std::string &path, ModuleImage &out, std::string *why)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) { if (why) *why = "cannot open"; return false; }
    std::vector<u8> data;
    u8 buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        data.insert(data.end(), buf, buf + n);
        if (data.size() > (512u << 20)) break;
    }
    fclose(f);
    return layout_sections(data.data(), data.size(), false, out, why);
}

bool load_image_memory(const void *module_base, ModuleImage &out)
{
    if (!module_base) return false;
    auto *base = (const u8 *)module_base;
    auto *nt = (const IMAGE_NT_HEADERS64 *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    return layout_sections(base, nt->OptionalHeader.SizeOfImage, true, out, nullptr);
}

std::vector<int> parse_pattern(const std::string &text)
{
    std::vector<int> out;
    for (const std::string &tok : split(trim(text), ' ')) {
        if (tok.empty()) continue;
        if (tok == "?" || tok == "??") out.push_back(-1);
        else out.push_back((int)strtoul(tok.c_str(), nullptr, 16) & 0xff);
    }
    return out;
}

std::vector<u32> scan_image(const ModuleImage &img, const std::vector<int> &pattern, size_t max_hits)
{
    std::vector<u32> hits;
    if (pattern.empty()) return hits;
    size_t anchor = 0;
    while (anchor < pattern.size() && pattern[anchor] < 0) anchor++;
    for (const ModuleImage::Range &r : img.code) {
        if (r.size < pattern.size() || (size_t)r.rva + r.size > img.bytes.size()) continue;
        const u8 *start = img.bytes.data() + r.rva, *end = start + r.size - pattern.size();
        for (const u8 *p = start; p <= end; p++) {
            if (anchor < pattern.size()) {
                p = (const u8 *)memchr(p + anchor, pattern[anchor], (size_t)(end - p) + 1);
                if (!p) break;
                p -= anchor;
            }
            bool same = true;
            for (size_t i = 0; i < pattern.size() && same; i++) same = pattern[i] < 0 || p[i] == (u8)pattern[i];
            if (same) {
                hits.push_back((u32)(p - img.bytes.data()));
                if (hits.size() >= max_hits) return hits;
            }
        }
    }
    return hits;
}

// Opcodes with a ModRM byte (one byte, and after 0F), the ones compilers use with RIP-relative operands.
static bool modrm_op1(u8 op)
{
    switch (op) {
    case 0x01: case 0x03: case 0x09: case 0x0B: case 0x21: case 0x23: case 0x29: case 0x2B: case 0x31: case 0x33:
    case 0x39: case 0x3B: case 0x63: case 0x69: case 0x6B: case 0x80: case 0x81: case 0x83: case 0x84: case 0x85:
    case 0x86: case 0x87: case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8D: case 0xC6: case 0xC7: case 0xF6:
    case 0xF7: case 0xFE: case 0xFF:
        return true;
    }
    return false;
}
static bool modrm_op2(u8 op)
{
    switch (op) {
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x16: case 0x17: case 0x18: case 0x1F: case 0x28: case 0x29:
    case 0x2A: case 0x2C: case 0x2D: case 0x2E: case 0x2F: case 0x51: case 0x54: case 0x57: case 0x58: case 0x59:
    case 0x5A: case 0x5C: case 0x5D: case 0x5E: case 0x5F: case 0x6E: case 0x6F: case 0x7E: case 0x7F: case 0xAF:
    case 0xB6: case 0xB7: case 0xBE: case 0xBF: case 0xC2: case 0xC6: case 0xD6: case 0xEF:
        return true;
    }
    return false;
}

std::vector<int> pattern_from(const u8 *p, size_t n)
{
    std::vector<int> out(p, p + n);
    auto wild = [&](size_t from, size_t count) {
        for (size_t k = from; k < from + count && k < n; k++) out[k] = -1;
    };
    // Every byte position is tried as an instruction start: a wrong guess only adds a wildcard or two, and the pattern
    // is checked for being unique afterwards.
    for (size_t i = 0; i < n; i++) {
        u8 b = p[i];
        if (b == 0xE8 || b == 0xE9) { wild(i + 1, 4); continue; }
        if (b == 0x0F && i + 1 < n && (p[i + 1] & 0xF0) == 0x80) { wild(i + 2, 4); continue; }
        size_t j = i;
        while (j < n && (p[j] == 0x66 || p[j] == 0xF2 || p[j] == 0xF3)) j++;      // operand-size / SSE prefixes
        if (j < n && (p[j] & 0xF0) == 0x40) j++;                                   // REX
        if (j >= n) continue;
        size_t modrm;
        if (modrm_op1(p[j])) modrm = j + 1;
        else if (p[j] == 0x0F && j + 1 < n && modrm_op2(p[j + 1])) modrm = j + 2;
        else continue;
        if (modrm < n && (p[modrm] & 0xC7) == 0x05) wild(modrm + 1, 4);         // [rip + disp32]
    }
    return out;
}

std::string pattern_text(const std::vector<int> &pattern)
{
    std::string s;
    char b[4];
    for (size_t i = 0; i < pattern.size(); i++) {
        if (i) s += ' ';
        if (pattern[i] < 0) s += "??";
        else { sprintf_s(b, "%02X", pattern[i]); s += b; }
    }
    return s;
}

static size_t fixed_bytes(const std::vector<int> &p)
{
    size_t n = 0;
    for (int v : p) n += v >= 0;
    return n;
}

static bool in_code(const ModuleImage &img, size_t from, size_t to)
{
    for (const ModuleImage::Range &r : img.code)
        if (from >= r.rva && to <= (size_t)r.rva + r.size) return true;
    return false;
}

MadePattern make_pattern(const ModuleImage &img, u32 rva, size_t max_len, size_t max_back)
{
    MadePattern m;
    if (!in_code(img, rva, (size_t)rva + 16)) { m.why = "the address is not in the module's code"; return m; }
    // forward: never past the end of the code, nor into the padding after the function (two int3 in a row)
    size_t limit = 0;
    while (limit < max_len && in_code(img, rva, (size_t)rva + limit + 1) &&
           !(limit > 0 && img.bytes[rva + limit] == 0xCC && img.bytes[rva + limit - 1] == 0xCC))
        limit++;
    if (limit >= 2 && img.bytes[rva + limit - 1] == 0xCC) limit--;
    std::vector<int> best;
    for (size_t len = (std::min)((size_t)16, limit); len <= limit; len = len == limit ? limit + 1 : (std::min)(len + 8, limit)) {
        std::vector<int> p = pattern_from(img.bytes.data() + rva, len);
        if (fixed_bytes(p) < 12) continue;
        std::vector<u32> hits = scan_image(img, p, 2);
        if (hits.size() == 1 && hits[0] == rva) {
            m.ok = true;
            m.text = pattern_text(p);
            return m;
        }
        best = p;
    }
    // backward: the same code can sit in more than one function (small wrappers); what comes before tells them apart
    for (size_t back = 8; back <= max_back && rva >= back; back += 8) {
        if (!in_code(img, rva - back, rva)) break;
        size_t len = back + (std::max)(limit, (size_t)16);
        if (!in_code(img, rva - back, rva - back + len)) len = back + limit;
        std::vector<int> p = pattern_from(img.bytes.data() + rva - back, len);
        if (fixed_bytes(p) < 12) continue;
        std::vector<u32> hits = scan_image(img, p, 2);
        if (hits.size() == 1 && hits[0] == rva - back) {
            m.ok = true;
            m.text = pattern_text(p);
            m.offset = (i64)back;
            return m;
        }
    }
    m.why = best.empty() ? "too little fixed code at the site" : "no pattern up to the limits matches only once";
    return m;
}

// the size of the immediate after a [rip + disp32] operand, by opcode (op2: after 0F)
static u32 imm_after(const u8 *op, bool two_byte, bool size16, u8 modrm)
{
    u8 o = *op;
    if (two_byte) return (o == 0xC2 || o == 0xC6) ? 1 : 0;
    switch (o) {
    case 0x80: case 0x83: case 0xC6: case 0x6B: return 1;
    case 0x81: case 0xC7: case 0x69: return size16 ? 2 : 4;
    case 0xF6: return ((modrm >> 3) & 7) <= 1 ? 1 : 0;
    case 0xF7: return ((modrm >> 3) & 7) <= 1 ? (size16 ? 2 : 4) : 0;
    }
    return 0;
}

std::vector<CodeRef> find_refs(const ModuleImage &img, u32 lo, u32 hi, size_t max_refs)
{
    std::vector<CodeRef> out;
    const u8 *b = img.bytes.data();
    for (const ModuleImage::Range &r : img.code) {
        if ((size_t)r.rva + r.size > img.bytes.size() || r.size < 8) continue;
        for (u32 q = r.rva + 3; q + 4 <= r.rva + r.size; q++) {
            i32 disp;
            memcpy(&disp, b + q, 4);
            u32 end = 0;
            u8 m = b[q - 1];
            if (m == 0xE8 || m == 0xE9 || (b[q - 2] == 0x0F && (m & 0xF0) == 0x80)) end = q + 4;
            else if ((m & 0xC7) == 0x05) {
                bool two = b[q - 3] == 0x0F && modrm_op2(b[q - 2]);
                if (!two && !modrm_op1(b[q - 2])) continue;
                const u8 *op = b + q - 2;
                const u8 *pre = op - (two ? 2 : 1);              // before the opcode: REX, then 66
                if ((*pre & 0xF0) == 0x40) pre--;
                end = q + 4 + imm_after(op, two, *pre == 0x66, m);
            } else continue;
            i64 target = (i64)end + disp;
            if (target < lo || target > hi) continue;
            out.push_back({ q, end, (u32)target });
            if (out.size() >= max_refs) return out;
        }
    }
    return out;
}

std::vector<int> loosen_pattern(const std::vector<int> &p, std::vector<LooseSpan> *spans)
{
    std::vector<int> out = p;
    if (spans) spans->clear();
    auto span = [&](size_t from, size_t len, bool field) {
        if (!spans || !len || from + len > p.size()) return;
        for (size_t k = from; k < from + len; k++) if (p[k] < 0) return;      // (already a wildcard: nothing to compare)
        for (const LooseSpan &s : *spans)                                      // (read again from inside an instruction)
            if (from < s.pos + s.len && s.pos < from + len) return;
        spans->push_back({ (u32)from, (u32)len, field });
    };
    size_t n = p.size();
    auto at = [&](size_t i) { return i < n ? p[i] : -1; };
    for (size_t i = 0; i < n; i++) {
        size_t j = i;
        bool size16 = false;
        while (at(j) == 0x66 || at(j) == 0xF2 || at(j) == 0xF3) { size16 |= at(j) == 0x66; j++; }
        if (at(j) >= 0 && (at(j) & 0xF0) == 0x40) j++;
        if (at(j) < 0) continue;
        u8 op = (u8)at(j);
        bool two = false;
        size_t modrm;
        if (modrm_op1(op)) modrm = j + 1;
        else if (op == 0x0F && at(j + 1) >= 0 && modrm_op2((u8)at(j + 1))) { two = true; op = (u8)at(j + 1); modrm = j + 2; }
        else continue;
        if (at(modrm) < 0) continue;
        u8 m = (u8)at(modrm);
        u32 mod = m >> 6, rm = m & 7;
        size_t disp = modrm + 1 + (mod != 3 && rm == 4 ? 1 : 0);       // (after the SIB byte)
        size_t dlen = mod == 1 ? 1 : mod == 2 ? 4 : 0;
        if (mod == 0 && rm == 5) dlen = 4;                              // rip-relative: already left out
        if (!(mod == 0 && rm == 5)) span(disp, dlen, true);
        for (size_t k = disp; k < disp + dlen && k < n; k++) out[k] = -1;
        u32 imm = mod == 3 ? 0 : imm_after(&op, two, size16, m);
        if (mod == 3 && !two && (op == 0xC7 || op == 0x81 || op == 0x69)) imm = size16 ? 2 : 4;
        if (mod == 3 && !two && (op == 0x80 || op == 0x83 || op == 0xC6 || op == 0x6B)) imm = 1;
        span(disp + dlen, imm, false);
        for (size_t k = disp + dlen; k < disp + dlen + imm && k < n; k++) out[k] = -1;
    }
    return out;
}

std::vector<FieldMove> field_moves(const std::vector<int> &p, const std::vector<LooseSpan> &spans, const u8 *at, size_t room)
{
    std::vector<FieldMove> out;
    for (const LooseSpan &s : spans) {
        if (s.pos + s.len > room || s.pos + s.len > p.size() || (s.len != 1 && s.len != 2 && s.len != 4)) continue;
        u8 was[4] = {}, now[4] = {};
        for (u32 k = 0; k < s.len; k++) { was[k] = (u8)p[s.pos + k]; now[k] = at[s.pos + k]; }
        if (!memcmp(was, now, s.len)) continue;
        auto value = [&](const u8 *b) -> i64 {
            if (s.len == 1) return (i8)b[0];
            if (s.len == 2) { i16 v; memcpy(&v, b, 2); return v; }
            i32 v;
            memcpy(&v, b, 4);
            return v;
        };
        out.push_back({ s.pos, s.len, s.field, value(was), value(now) });
    }
    return out;
}

bool ref_target(const u8 *bytes, size_t size, u32 hit, i64 at, i64 end, i64 add, u32 &out)
{
    if (at < 0 || (size_t)hit + at + 4 > size) return false;
    i32 disp;
    memcpy(&disp, bytes + hit + at, 4);
    i64 t = (i64)hit + end + disp + add;
    if (t < 0 || (size_t)t >= size) return false;
    out = (u32)t;
    return true;
}

MadeRef make_ref_pattern(const ModuleImage &img, u32 rva, int near_bytes)
{
    MadeRef m;
    u32 lo = rva > (u32)near_bytes ? rva - near_bytes : 0, hi = rva + near_bytes;
    std::vector<CodeRef> refs = find_refs(img, lo, hi);
    if (refs.empty()) { m.why = "no code points at it"; return m; }
    // the ones pointing exactly at the site first, then by how near
    std::stable_sort(refs.begin(), refs.end(), [&](const CodeRef &a, const CodeRef &b) {
        return std::llabs((i64)a.target - rva) < std::llabs((i64)b.target - rva);
    });
    const u8 *b = img.bytes.data();
    size_t tried = 0;
    for (const CodeRef &r : refs) {
        if (++tried > 256) break;
        // inside the function: not before the padding ahead of it, nor past the padding after it (two int3 in a row)
        u32 first = r.field, last = r.end;
        while (first > 0 && r.field - first < 48 && !(b[first - 1] == 0xCC && first >= 2 && b[first - 2] == 0xCC)) first--;
        while (last < img.bytes.size() && last - r.end < 48 && !(b[last] == 0xCC && last + 1 < img.bytes.size() && b[last + 1] == 0xCC)) last++;
        for (u32 back = 0; back <= 48; back += 8) {
            u32 start = r.field - (std::min)(back, r.field - first);
            if (back && start == r.field - (std::min)(back - 8, r.field - first)) break;     // no further back to go
            u32 need = r.end - start;
            u32 room = last > start ? last - start : 0;
            for (u32 len = (std::min)(need + 4, room); len >= need && len <= need + 48; len = len >= room ? need + 49 : (std::min)(len + 4, room)) {
                if (!in_code(img, start, (size_t)start + len)) break;
                std::vector<int> p = pattern_from(img.bytes.data() + start, len);
                for (u32 k = 0; k < 4; k++) p[r.field - start + k] = -1;
                if (fixed_bytes(p) < 12) continue;
                std::vector<u32> hits = scan_image(img, p, 2);
                if (hits.size() == 1 && hits[0] == start) {
                    m.ok = true;
                    m.text = pattern_text(p);
                    m.at = r.field - start;
                    m.end = r.end - start;
                    m.add = (i64)rva - r.target;
                    return m;
                }
            }
        }
    }
    m.why = "no unique pattern around the " + std::to_string(refs.size()) + " places that point at it";
    return m;
}

}  // namespace fl
