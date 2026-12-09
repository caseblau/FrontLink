#include "gamedb.h"
#include "../core/log.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdlib>
#include <cstring>

namespace fl {

u32 module_stamp(const void *base)
{
    if (!base) return 0;
    auto *dos = (const IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto *nt = (const IMAGE_NT_HEADERS *)((const u8 *)base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt->FileHeader.TimeDateStamp : 0;
}

std::vector<int> parse_pattern(const std::string &text)
{
    std::vector<int> out;
    for (const std::string &tok : split(text, ' ')) {
        if (tok == "?" || tok == "??") out.push_back(-1);
        else out.push_back((int)strtoul(tok.c_str(), nullptr, 16) & 0xff);
    }
    return out;
}

bool bytes_match(const u8 *at, const std::vector<int> &pattern)
{
    for (size_t i = 0; i < pattern.size(); i++)
        if (pattern[i] >= 0 && at[i] != (u8)pattern[i]) return false;
    return true;
}

std::vector<u8 *> scan_module(void *module_base, const std::vector<int> &pattern, size_t max_hits)
{
    std::vector<u8 *> hits;
    if (!module_base || pattern.empty()) return hits;
    u8 *base = (u8 *)module_base;
    auto *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    // the first byte that is not a wildcard anchors a memchr scan
    size_t anchor = 0;
    while (anchor < pattern.size() && pattern[anchor] < 0) anchor++;
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        u8 *start = base + sec->VirtualAddress;
        size_t size = sec->Misc.VirtualSize;
        if (size < pattern.size()) continue;
        u8 *end = start + size - pattern.size();
        for (u8 *p = start; p <= end; p++) {
            if (anchor < pattern.size()) {
                p = (u8 *)memchr(p + anchor, pattern[anchor], (size_t)(end - p) + 1);
                if (!p) break;
                p -= anchor;
            }
            if (bytes_match(p, pattern)) {
                hits.push_back(p);
                if (hits.size() >= max_hits) return hits;
            }
        }
    }
    return hits;
}

bool GameDb::load(const char *path)
{
    if (!cfg_.load_file(path)) {
        FL_ERROR("gamedb: cannot read %s", path);
        return false;
    }
    return true;
}

bool GameDb::detect(bool allow_unknown)
{
    known_ = false;
    build_.clear();
    layout_.clear();
    for (const std::string &sec : cfg_.sections("build.")) {
        const auto *e = cfg_.entries(sec);
        if (!e || e->empty()) continue;
        bool all = true;
        for (const auto &kv : *e) {         // every module listed must be loaded with that stamp
            if (kv.first == "layout") continue;
            HMODULE m = GetModuleHandleA(kv.first.c_str());
            if (!m || module_stamp(m) != (u32)strtoul(kv.second.c_str(), nullptr, 16)) { all = false; break; }
        }
        if (!all) continue;
        build_ = sec.substr(6);
        layout_ = cfg_.get_str(sec, "layout");
        known_ = true;
        break;
    }
    if (known_) {
        FL_INFO("gamedb: game build %s, layout %s", build_.c_str(), layout_.c_str());
        return true;
    }
    FL_WARN("gamedb: unknown game build (base_shell %08x, base_main %08x)", module_stamp(GetModuleHandleA("base_shell.codelib")),
            module_stamp(GetModuleHandleA("base_main.codelib")));
    if (allow_unknown) {
        unknown_allowed_ = true;
        build_ = "unknown";
        layout_ = cfg_.get_str("database", "fallback_layout");
        FL_WARN("gamedb: allow_unknown_build is on - pattern-matched features only, layout '%s'", layout_.c_str());
        return true;
    }
    return false;
}

// A layout may say `base = <other layout>`: what it does not list, it takes from there (a build that moved a few fields
// is a short section of its own).
const std::string *GameDb::layout_value(const char *name) const
{
    std::string layout = layout_;
    for (int depth = 0; depth < 8 && !layout.empty(); depth++) {
        if (const std::string *v = cfg_.find("layout." + layout, name)) return v;
        layout = cfg_.get_str("layout." + layout, "base");
    }
    return nullptr;
}

// A code-site key, most specific first: key.<build>, key.<layout>, key.<the layouts it builds on>, key.
std::string GameDb::per_build(const std::string &section, const char *key) const
{
    std::string k(key);
    if (!build_.empty()) if (const std::string *v = cfg_.find(section, k + "." + build_)) return *v;
    std::string layout = layout_;
    for (int depth = 0; depth < 8 && !layout.empty(); depth++) {
        if (const std::string *v = cfg_.find(section, k + "." + layout)) return *v;
        layout = cfg_.get_str("layout." + layout, "base");
    }
    const std::string *v = cfg_.find(section, k);
    return v ? *v : std::string();
}

bool GameDb::has_field(const char *name) const { return layout_value(name) != nullptr; }

size_t GameDb::field(const char *name, size_t def) const
{
    if (layout_.empty()) return def;
    const std::string *v = layout_value(name);
    if (!v) {
        FL_WARN("gamedb: layout '%s' has no '%s'", layout_.c_str(), name);
        return def;
    }
    return (size_t)strtoull(v->c_str(), nullptr, 0);
}

u8 *GameDb::module(const char *file) const
{
    HMODULE m = GetModuleHandleA(file);
    if (!m) return nullptr;
    if (unknown_allowed_ || !known_) return unknown_allowed_ ? (u8 *)m : nullptr;
    // a module listed for this build must carry this build's stamp; one not listed is accepted (no stamp to check)
    const std::string *stamp = cfg_.find("build." + build_, file);
    if (stamp && module_stamp(m) != (u32)strtoul(stamp->c_str(), nullptr, 16)) return nullptr;
    return (u8 *)m;
}

CodeSite GameDb::code(const char *name) const
{
    CodeSite site;
    std::string sec = std::string("code.") + name;
    if (!cfg_.entries(sec)) { site.problem = "not in the database"; return site; }
    std::string mod = cfg_.get_str(sec, "module");
    u8 *base = module(mod.c_str());
    if (!base) { site.problem = mod + " is not loaded or not this build's"; return site; }
    site.length = (size_t)strtoull(per_build(sec, "length").c_str(), nullptr, 0);
    std::vector<int> expect = parse_pattern(per_build(sec, "expect"));
    std::vector<int> pattern = parse_pattern(per_build(sec, "pattern"));
    i64 pattern_offset = _strtoi64(per_build(sec, "pattern_offset").c_str(), nullptr, 0);
    auto *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    size_t image_size = nt->OptionalHeader.SizeOfImage;

    // 1. this build's own address, checked against the expected bytes
    if (known_) {
        i64 rva = cfg_.get_int(sec, "rva." + build_, 0);
        if (rva && (size_t)rva + 32 > image_size) site.problem = "the build's address is outside the module";
        else if (rva) {
            u8 *at = base + rva;
            const std::vector<int> &check = !expect.empty() ? expect : pattern;
            if (check.empty() || bytes_match(at, check)) { site.address = at; return site; }
            site.problem = "bytes at the build's address differ";
        }
    }
    // 2. the pattern, which must match exactly once
    if (!pattern.empty()) {
        std::vector<u8 *> hits = scan_module(base, pattern, 2);
        if (hits.size() == 1) {
            site.address = hits[0] + pattern_offset;
            site.from_pattern = true;
            site.problem.clear();
            FL_INFO("gamedb: %s found by pattern at %s+0x%llx", name, mod.c_str(), (unsigned long long)(site.address - base));
            return site;
        }
        site.problem = hits.empty() ? "pattern not found" : "pattern matches more than once";
    } else if (site.problem.empty()) {
        site.problem = "no address for this build and no pattern";
    }
    return site;
}

}  // namespace fl
