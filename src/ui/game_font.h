// The game's own typewriter letters (its main menu's), so FrontLink's MULTIPLAYER entry looks like the game's entries.
//
// They are a texture in the game's language pack (data\common\loc_<lang>\packed_data\data_loc.flatdata, an AZP3
// pack): entry font_typer_big_fnt, "ATF1" + DXT5, two levels, the larger 1024x512. The letters stand in rows 64 px
// high, packed at their own widths (about 31 px apart; the engine measures them at load: "Generating fonts..."), so
// they are found the same way here: by the blank columns between them. Row 0 holds '!'..'?' (31: the space has no
// ink), row 1 '@'..'_' (32) - capitals, digits and signs, all a menu entry needs. The lower rows (small letters, the
// rest) run into each other and are not used: text with them is drawn in the UI font. Read once, read only.
#pragma once
#include "../core/types.h"
#include <string>
#include <vector>

namespace fl {

struct GameFont {
    static const int kRowH = 64, kFirst = 0x21, kLast = 0x5f;
    // the pen moves this much per letter (of the line height): the game's menu, measured at 1600 lines
    static constexpr float kAdvance = 31.5f / 64;
    // and draws each letter this much larger than it stands in the texture (its 'M' 36 px wide at 1600 lines, the
    // texture's 28; capitals 34 px high, not 28), so the letters nearly touch
    static constexpr float kInk = 1.25f;
    int w = 0, h = 0;
    std::vector<u32> pixels;          // ARGB: white, alpha = the ink
    u16 x0[kLast - kFirst + 1] = {}, x1[kLast - kFirst + 1] = {};      // each letter's columns (inclusive)
    bool ok() const { return w > 0 && h > 0 && pixels.size() == (size_t)w * h && x1[0] > x0[0]; }
    // the letters of c in the texture (sx, sy: top left; sw wide, kRowH high); false: not one of its letters
    bool glyph(unsigned char c, int &sx, int &sy, int &sw) const;
    // every character of s (cp1251) is a letter of the font or a space
    bool covers(const std::string &s) const;
    // finds the letters (after the pixels are in); false: not the 31 + 32 expected
    bool measure(std::string *why = nullptr);
};

// root: the game's folder. why: what went wrong (for the log).
bool load_game_font(const std::string &root, GameFont &out, std::string *why = nullptr);
// The language folder the game runs in (root\engine.txt names it: "... loc_eng"), else "loc_eng".
std::string game_language(const std::string &root);
// DXT5 (BC3) blocks to ARGB with the colour white and the block's alpha. w, h: multiples of 4.
bool decode_dxt5_alpha(const u8 *data, size_t size, int w, int h, std::vector<u32> &out);
// From an AZP3 pack's bytes and an ATF1 texture in it: the largest level, decoded.
bool font_from_pack(const u8 *pack, size_t size, const char *entry, GameFont &out, std::string *why = nullptr);
// UTF-8 to the font's code page (cp1251); *lossy: a character it has not (shown as '?').
std::string to_font_codepage(const std::string &utf8, bool *lossy = nullptr);

}  // namespace fl
