// Text is UTF-8 everywhere (chat, report notes, player names): what a player types in any alphabet. Up to 0.5.1 the overlay
// read keys as ASCII only, so a player on a Cyrillic (or any non-Latin) keyboard layout could not chat at all.
#pragma once
#include <string>

namespace fl {

// bytes in the UTF-8 sequence this byte starts (1 for a byte that does not start one)
inline size_t utf8_seq_len(unsigned char lead)
{
    if (lead >= 0xf0 && lead < 0xf8) return 4;
    if (lead >= 0xe0) return lead < 0xf0 ? 3 : 1;
    if (lead >= 0xc0) return 2;
    return 1;
}

// at most `max` bytes, never half a character
inline std::string utf8_cut(const std::string &s, size_t max)
{
    if (s.size() <= max) return s;
    size_t n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xc0) == 0x80) n--;       // s[n] is the first byte left out: back to a start
    return s.substr(0, n);
}

// the last character off (Backspace)
inline void utf8_pop(std::string &s)
{
    while (!s.empty() && ((unsigned char)s.back() & 0xc0) == 0x80) s.pop_back();
    if (!s.empty()) s.pop_back();
}

// one UTF-16 code unit sequence (a key's characters, the clipboard) as UTF-8; control characters left out
inline std::string utf8_from_wide(const wchar_t *w, size_t n)
{
    std::string out;
    for (size_t i = 0; i < n; i++) {
        unsigned c = w[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < n && w[i + 1] >= 0xdc00 && w[i + 1] < 0xe000)
            c = 0x10000 + ((c - 0xd800) << 10) + (w[++i] - 0xdc00);
        else if (c >= 0xd800 && c < 0xe000) continue;                   // half a pair
        if (c < 0x20 || c == 0x7f || (c >= 0x80 && c < 0xa0)) continue;
        if (c < 0x80) out += (char)c;
        else if (c < 0x800) { out += (char)(0xc0 | c >> 6); out += (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { out += (char)(0xe0 | c >> 12); out += (char)(0x80 | (c >> 6 & 0x3f)); out += (char)(0x80 | (c & 0x3f)); }
        else { out += (char)(0xf0 | c >> 18); out += (char)(0x80 | (c >> 12 & 0x3f)); out += (char)(0x80 | (c >> 6 & 0x3f)); out += (char)(0x80 | (c & 0x3f)); }
    }
    return out;
}

}  // namespace fl