#include "game_font.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace fl {

namespace {

u32 rd32(const u8 *p) { u32 v; memcpy(&v, p, 4); return v; }
u64 rd64(const u8 *p) { u64 v; memcpy(&v, p, 8); return v; }
u16 rd16(const u8 *p) { u16 v; memcpy(&v, p, 2); return v; }

bool fail(std::string *why, const std::string &s)
{
    if (why) *why = s;
    return false;
}

// One AZP3 entry by name: its bytes' place in the pack.
bool find_entry(const u8 *pack, size_t size, const char *entry, u64 &off, u64 &len)
{
    if (size < 0xc0 || memcmp(pack, "AZP3", 4)) return false;
    u32 n = rd32(pack + 4);
    for (u32 i = 0; i < n && i < 65536; i++) {
        size_t o = 0xc0 + (size_t)i * 0x80;
        if (o + 0x60 > size) return false;
        char name[0x21] = {};
        memcpy(name, pack + o + 0x20, 0x20);
        if (strcmp(name, entry)) continue;
        off = rd64(pack + o + 8);
        len = rd64(pack + o + 16);
        return true;
    }
    return false;
}

}  // namespace

bool decode_dxt5_alpha(const u8 *data, size_t size, int w, int h, std::vector<u32> &out)
{
    if (w <= 0 || h <= 0 || w % 4 || h % 4 || size < (size_t)w * h) return false;      // 16 bytes per 4x4 block
    out.assign((size_t)w * h, 0x00ffffff);
    const u8 *p = data;
    for (int by = 0; by < h / 4; by++)
        for (int bx = 0; bx < w / 4; bx++, p += 16) {
            int a0 = p[0], a1 = p[1], al[8] = { a0, a1 };
            if (a0 > a1) for (int i = 1; i < 7; i++) al[i + 1] = ((7 - i) * a0 + i * a1) / 7;
            else {
                for (int i = 1; i < 5; i++) al[i + 1] = ((5 - i) * a0 + i * a1) / 5;
                al[6] = 0;
                al[7] = 255;
            }
            u64 bits = 0;
            for (int i = 0; i < 6; i++) bits |= (u64)p[2 + i] << (8 * i);
            for (int i = 0; i < 16; i++) {
                u32 a = (u32)al[(bits >> (3 * i)) & 7];
                out[(size_t)(by * 4 + i / 4) * w + bx * 4 + i % 4] = a << 24 | 0xffffff;
            }
        }
    return true;
}

bool font_from_pack(const u8 *pack, size_t size, const char *entry, GameFont &out, std::string *why)
{
    u64 off = 0, len = 0;
    if (!find_entry(pack, size, entry, off, len)) return fail(why, std::string("no ") + entry + " in the pack");
    if (off > size || len > size - off || len < 0xa0) return fail(why, "the font lies outside the pack");
    const u8 *t = pack + off;
    if (memcmp(t, "ATF1DXT5", 8)) return fail(why, "the font is not an ATF1 DXT5 texture");
    u32 total = rd32(t + 8), levels = rd32(t + 0x80);
    if (total > len || levels == 0 || levels > 16 || 0x88 + levels * 8 > len) return fail(why, "the font's header is odd");
    // levels: u16 w, u16 h, u32 offset (from the data, which ends the texture)
    u64 sum = 0;
    int best = -1;
    for (u32 i = 0; i < levels; i++) {
        u32 w = rd16(t + 0x88 + i * 8), h = rd16(t + 0x8a + i * 8);
        sum += (u64)w * h;
        if (best < 0 || (u64)w * h > (u64)rd16(t + 0x88 + best * 8) * rd16(t + 0x8a + best * 8)) best = (int)i;
    }
    if (sum > total) return fail(why, "the font's levels are larger than it");
    u64 base = total - sum;
    int w = rd16(t + 0x88 + best * 8), h = rd16(t + 0x8a + best * 8);
    u64 at = base + rd32(t + 0x8c + best * 8);
    if (at > total || (u64)w * h > total - at) return fail(why, "the font's level lies outside it");
    if (w < 512 || h < GameFont::kRowH * 2) return fail(why, "the font is smaller than its two rows of letters");
    out.w = w;
    out.h = h;
    if (!decode_dxt5_alpha(t + at, (size_t)(total - at), w, h, out.pixels)) return fail(why, "the font could not be decoded");
    return out.measure(why);
}

bool GameFont::measure(std::string *why)
{
    const int expect[2] = { 0x40 - kFirst, kLast + 1 - 0x40 };
    int n = 0;
    for (int row = 0; row < 2; row++) {
        // columns with ink (alpha over 96) in the row; runs of them closer than 4 columns are one letter ('"', '%')
        std::vector<std::pair<int, int>> runs;
        for (int x = 0; x < w; x++) {
            bool ink = false;
            for (int y = row * kRowH; y < (row + 1) * kRowH && !ink; y++) ink = (pixels[(size_t)y * w + x] >> 24) > 96;
            if (!ink) continue;
            if (!runs.empty() && x - runs.back().second <= 4) runs.back().second = x;
            else runs.push_back({ x, x });
        }
        if ((int)runs.size() != expect[row]) {
            x1[0] = x0[0] = 0;
            return fail(why, "the font's row " + std::to_string(row) + " has " + std::to_string(runs.size()) +
                                 " letters, not " + std::to_string(expect[row]));
        }
        for (auto &r : runs) {
            x0[n] = (u16)(std::max)(0, r.first - 1);
            x1[n] = (u16)(std::min)(w - 1, r.second + 1);
            n++;
        }
    }
    return true;
}

bool GameFont::glyph(unsigned char c, int &sx, int &sy, int &sw) const
{
    if (c < kFirst || c > kLast || !ok()) return false;
    int i = c - kFirst;
    sx = x0[i];
    sy = c < 0x40 ? 0 : kRowH;
    sw = x1[i] - x0[i] + 1;
    return true;
}

bool GameFont::covers(const std::string &s) const
{
    if (!ok()) return false;
    for (unsigned char c : s)
        if (c != ' ' && (c < kFirst || c > kLast)) return false;
    return true;
}

std::string game_language(const std::string &root)
{
    FILE *f = nullptr;
    if (fopen_s(&f, (root + "\\root\\engine.txt").c_str(), "rb") || !f) return "loc_eng";
    char buf[4096] = {};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    std::string s(buf, n);
    size_t at = s.rfind("loc_");
    if (at == std::string::npos) return "loc_eng";
    size_t end = at + 4;
    while (end < s.size() && (isalnum((unsigned char)s[end]) || s[end] == '_')) end++;
    return end > at + 4 ? s.substr(at, end - at) : "loc_eng";
}

bool load_game_font(const std::string &root, GameFont &out, std::string *why)
{
    std::string lang = game_language(root);
    const std::string tries[2] = { lang, "loc_eng" };
    std::string last;
    for (int i = 0; i < 2; i++) {
        if (i == 1 && tries[1] == tries[0]) break;
        std::string path = root + "\\data\\common\\" + tries[i] + "\\packed_data\\data_loc.flatdata";
        HANDLE h = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) { last = "no " + path; continue; }
        // the entry table, then only the font's bytes (the pack is ~19 MB)
        std::vector<u8> head(0x10000);
        DWORD got = 0;
        ReadFile(h, head.data(), (DWORD)head.size(), &got, nullptr);
        head.resize(got);
        u64 off = 0, len = 0;
        bool found = find_entry(head.data(), head.size(), "font_typer_big_fnt", off, len);
        if (!found || len > (8u << 20)) { CloseHandle(h); last = "no typewriter font in " + path; continue; }
        // a pack of the header (rebased) and the entry
        std::vector<u8> pack(0xc0 + 0x80 + (size_t)len);
        memcpy(pack.data(), "AZP3", 4);
        u32 one = 1;
        memcpy(pack.data() + 4, &one, 4);
        u64 at = 0x140;
        memcpy(pack.data() + 0xc0 + 8, &at, 8);
        memcpy(pack.data() + 0xc0 + 16, &len, 8);
        memcpy(pack.data() + 0xc0 + 0x20, "font_typer_big_fnt", 18);
        LARGE_INTEGER pos;
        pos.QuadPart = (LONGLONG)off;
        bool read = SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) && ReadFile(h, pack.data() + 0x140, (DWORD)len, &got, nullptr) && got == len;
        CloseHandle(h);
        if (!read) { last = "could not read the font from " + path; continue; }
        if (font_from_pack(pack.data(), pack.size(), "font_typer_big_fnt", out, &last)) return true;
    }
    return fail(why, last);
}

std::string to_font_codepage(const std::string &utf8, bool *lossy)
{
    if (lossy) *lossy = false;
    if (utf8.empty()) return utf8;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    if (n <= 0) { if (lossy) *lossy = true; return std::string(utf8.size(), '?'); }
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &w[0], n);
    BOOL used = FALSE;
    int m = WideCharToMultiByte(1251, 0, w.data(), n, nullptr, 0, "?", &used);
    std::string out(m > 0 ? m : 0, 0);
    if (m > 0) WideCharToMultiByte(1251, 0, w.data(), n, &out[0], m, "?", &used);
    if (lossy) *lossy = used != FALSE;
    return out;
}

}  // namespace fl
