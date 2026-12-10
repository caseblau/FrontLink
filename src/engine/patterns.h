// Byte patterns for code sites, so a game update that leaves a hooked function's code alone needs no new address.
//
// This is what UE4SS, Reloaded-II and FFXIVClientStructs do: each hook site is found by a byte pattern with wildcards
// that matches exactly once. make_pattern() writes one from a build where the site's address is known (tools/
// make_patterns does it for every [code.*] section of gtmf.ini); the game database searches for it on a build it does
// not know (gamedb.cpp).
//
// What is left out (wildcards): the bytes an update moves while the code stays the same -
//   * call / jmp targets (E8, E9 rel32) and conditional jumps (0F 8x rel32);
//   * RIP-relative addresses (ModRM mod 00, r/m 101: globals, vtables, constants).
// Struct field offsets ([reg+disp]) are kept on purpose: when a field moved, the code no longer matches and the site is
// not found - FrontLink then stays out instead of reading the wrong field.
#pragma once
#include "../core/types.h"
#include <string>
#include <vector>

namespace fl {

// A module as it is in memory: bytes by RVA, and the RVA ranges that hold code.
struct ModuleImage {
    struct Range { u32 rva = 0, size = 0; };
    std::vector<u8> bytes;
    std::vector<Range> code;
    u32 stamp = 0;              // the link stamp (TimeDateStamp)
};

// A PE file on disk, laid out by its sections (for tools and tests). false: not a PE file.
bool load_image_file(const std::string &path, ModuleImage &out, std::string *why = nullptr);
// A module already loaded in this process.
bool load_image_memory(const void *module_base, ModuleImage &out);

// "48 8B ?? 24 ??" -> bytes, -1 for a wildcard
std::vector<int> parse_pattern(const std::string &text);

// Every RVA where the pattern matches, inside code ranges (stops after max_hits).
std::vector<u32> scan_image(const ModuleImage &img, const std::vector<int> &pattern, size_t max_hits = 2);

// The bytes at [p, p + n) as a pattern, with the bytes an update moves turned into wildcards (see above).
std::vector<int> pattern_from(const u8 *p, size_t n);
std::string pattern_text(const std::vector<int> &pattern);

struct MadePattern {
    bool ok = false;
    std::string text;           // "48 89 5C 24 08 ..."
    i64 offset = 0;             // from the pattern's first byte to the site (> 0 when it starts before the site)
    std::string why;            // when not ok
};
// The shortest pattern from the site forward (16 bytes and up, by 8) that matches once in the module; failing that, one
// that starts before the site. At least 12 bytes of it must be fixed.
MadePattern make_pattern(const ModuleImage &img, u32 rva, size_t max_len = 128, size_t max_back = 64);

// A site found through code that points at it: for data (a vtable, a global, a constant) and for a function whose own
// code is not unique. The pattern matches the pointing instruction (a call / jmp rel32, or a [rip + disp32] operand)
// with what is around it; the site is   hit + end + (i32 at hit + at) + add   (add: when the code points a little off
// the site, as into an array).
struct MadeRef {
    bool ok = false;
    std::string text;
    i64 at = 0, end = 0, add = 0;
    std::string why;
};
MadeRef make_ref_pattern(const ModuleImage &img, u32 rva, int near_bytes = 64);
// Every place in the code that points within [lo, hi]: the rel32 / disp32 field, the instruction's end, the target.
struct CodeRef { u32 field, end, target; };
std::vector<CodeRef> find_refs(const ModuleImage &img, u32 lo, u32 hi, size_t max_refs = 4096);
// A pattern with the field offsets ([reg + disp8 / disp32]) and immediates of mov / cmp / add-style instructions also
// left out: for telling a site whose fields moved (it matches loosely) from one whose code changed (it does not).
struct LooseSpan { u32 pos, len; bool field; };      // field: a [reg + disp]; else an immediate
std::vector<int> loosen_pattern(const std::vector<int> &pattern, std::vector<LooseSpan> *spans = nullptr);
// "Field witnesses": where a loosened pattern matched, the offsets and constants that differ from the pattern's
// (e.g. a field read at +0x3B80 in the pattern's build, at +0x3E98 here) - what a layout section needs changed.
struct FieldMove { u32 pos, len; bool field; i64 was, now; };
std::vector<FieldMove> field_moves(const std::vector<int> &pattern, const std::vector<LooseSpan> &spans, const u8 *at, size_t room);
// Where a reference pattern hit points (false: outside the image).
bool ref_target(const u8 *bytes, size_t size, u32 hit, i64 at, i64 end, i64 add, u32 &out);

}  // namespace fl
