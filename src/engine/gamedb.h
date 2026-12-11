// The game database: which build is running, where things are in it. Read from offsets\gtmf.ini, not compiled in.
//
// MiusPlayer compiled every address, field offset and vtable slot into BV(a, b, c, d) macros, one value per known build;
// on any other build the whole mod switched itself off, and every Steam update meant a new release. Here:
//   * Builds are recognised by the link stamps listed in the database ([build.<label>] sections): base_shell and
//     base_main, and every other listed module that the program has loaded (match_build).
//   * Field offsets and slot numbers live in [layout.<name>] sections that list the builds they hold for, so a new build
//     with an unchanged layout is one line in a text file.
//   * A layout may inherit from another (`base = 2026`), so a build that moved three fields lists three fields.
//   * Code sites ([code.<name>]) give a per-build RVA *and/or* a byte pattern with wildcards. On a build without an RVA
//     the pattern is searched for in the module (it must match exactly once), so hooks whose code did not change keep
//     working after an update with no edit at all. An RVA is only trusted when the bytes there match `expect`.
//   * An unknown build runs by itself when every code site in its loaded modules matches its pattern exactly once, with
//     the expected bytes there (`fallback_layout` for the fields; auto_unknown_build = 0 in frontlink.ini: never).
//     Patterns come from tools/make_patterns. A site marked `optional = 1` is left out of that: its feature is just off.
//   * allow_unknown_build = 1 in frontlink.ini lets an unknown build run everything that pattern-scans successfully, with
//     the layout named by `fallback_layout` - for porting, not for players.
#pragma once
#include "../core/config.h"
#include <functional>
#include <string>
#include <vector>

namespace fl {

struct CodeSite {
    u8 *address = nullptr;
    size_t length = 0;          // bytes a detour may overwrite there (whole instructions)
    std::string problem;        // why address is null
    bool from_pattern = false;
};

// "48 8B ?? 24 ??" -> bytes, -1 for a wildcard
std::vector<int> parse_pattern(const std::string &text);
// every place in the module's executable sections where the pattern matches (stops after max_hits)
std::vector<u8 *> scan_module(void *module_base, const std::vector<int> &pattern, size_t max_hits = 2);
bool bytes_match(const u8 *at, const std::vector<int> &pattern);

class GameDb {
public:
    bool load(const char *path);
    void load_text(const char *text) { cfg_.load_string(text); }
    // Recognise the running build from the loaded modules' link stamps. allow_unknown: see above.
    bool detect(bool allow_unknown, bool by_patterns = true);
    // an unknown build, taken because every code site matched its pattern
    bool by_patterns() const { return by_patterns_; }
    const std::string &build() const { return build_; }
    bool known() const { return known_; }
    const std::string &layout_name() const { return layout_; }

    // A field offset / slot number of this build's layout ("unit.pos"); def when missing (logged once).
    size_t field(const char *name, size_t def = 0) const;
    bool has_field(const char *name) const;
    // A code site (section [code.<name>]).
    CodeSite code(const char *name) const;
    // the base of a loaded module when it belongs to this build (its stamp matches), else null
    u8 *module(const char *file) const;

    const Config &config() const { return cfg_; }

private:
    const std::string *layout_value(const char *name) const;
    std::string per_build(const std::string &section, const char *key) const;
    bool try_patterns();

    Config cfg_;
    std::string build_, layout_;
    bool known_ = false, unknown_allowed_ = false, by_patterns_ = false;
};

u32 module_stamp(const void *base);

// The [build.<label>] section that names the running game: base_shell and base_main (when it lists them) loaded with its
// stamps, and every other module it lists that is loaded now with its stamp too (a program loads only some of the game's modules: the menu
// program has no battle modules, and they come and go). stamp_of(module, stamp): false when the module is not loaded.
// "" when none; `skipped` gets the label's modules that were not loaded, `nearest` why the closest build did not match.
using StampOf = std::function<bool(const std::string &module, u32 &stamp)>;
std::string match_build(const Config &cfg, const StampOf &stamp_of, std::string *skipped = nullptr, std::string *nearest = nullptr);

}  // namespace fl
